/*
 * sensor_bench —— CC sensor 上报吞吐基准（原生 WinUSB）
 *
 * 目的：验证绕开 WebUSB 之后，CC 的 sensor 上报能不能真正跑到 8 kHz。
 *
 * 为什么是 WinUSB 而不是 HID：
 *   HAL_USB_CC_WINUSB_ENABLE = 1 时，CC 接口声明为 VENDOR_SPECIFIC，并通过
 *   MS OS 2.0 描述符把 DeviceInterfaceGUIDs 写成 HAL_USB_CC_GUID。Windows 据此
 *   加载 winusb.sys（设备管理器显示 "WinUsb Device"），HidD_* 枚举不到，必须走 WinUSB。
 *
 * 为什么必须按"接口 GUID"枚举：
 *   VID_7989&PID_0001 是复合设备，每个功能（MI_00..MI_04）都是独立 PDO。
 *   GUID_DEVINTERFACE_USB_DEVICE ({A5DCBF10-...}) 只给出复合设备的父节点
 *   \\?\USB#VID_7989&PID_0001#TRACE40-0002-GO#{a5dcbf10-...}，
 *   在父节点上 WinUsb_Initialize() 必然失败并返回 8 = ERROR_NOT_ENOUGH_MEMORY。
 *   正确入口是功能接口自己的 GUID：
 *     1) MS OS 2.0 声明的自定义 GUID：{1F3C7A21-...}（CC）/ {6B1D7C3E-...}（DT）
 *     2) GUID_DEVINTERFACE_WINUSB：{DEE824EF-...}（CC 和 DT 都在这个类下）
 *   两者拿到的路径都是 ...&MI_01#...#{guid} 形式，WinUsb_Initialize 才成立。
 *
 * 为什么 WinUSB 比 WebUSB 快：
 *   1. WebUSB 每次 transferIn 都要走 浏览器 <-> USB 服务进程 的 IPC
 *      （网页读循环自己注释里写着单次 100~500us）；WinUSB 直接和内核通信。
 *   2. WebUSB 同一端点只允许一个 pending transfer，读循环是"取一包 -> 再挂下一包"，
 *      主机侧永远有 1 个 RTT 的空窗；WinUSB 可以用不同的 OVERLAPPED 预提交多个
 *      ReadPipe，数据流不断。
 *   3. IOCP 批量收取完成包，一次唤醒处理多包，避免 8 kHz 下每包一次
 *      WaitForSingleObject + GetOverlappedResult 的调度开销。
 *
 * 为什么不用 libusb：
 *   libusb 在 Windows 上默认后端就是 WinUSB（winusb.sys），异步 API 最终映射到
 *   同一套 overlapped I/O，但多出一个用户态事件线程、自身的请求队列与锁，
 *   每笔传输多一次跨线程唤醒；8 kHz 下每包只有 125us 预算，这些开销只增不减。
 *   要的是"离内核最近"，所以直接用 WinUSB。详细对比见 README.md。
 *
 * 编译：build.bat（MinGW g++，链接 winusb / cfgmgr32）
 * 用法：sensor_bench.exe --help
 */
#include <windows.h>
#include <winusb.h>
#include <cfgmgr32.h>

#include <algorithm>
#include <cstddef>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <string>
#include <vector>

#ifdef _MSC_VER
#    pragma comment(lib, "winusb.lib")
#    pragma comment(lib, "cfgmgr32.lib")
#endif

namespace {

/* ======================= 设备与协议常量 ======================= */

constexpr USHORT kVID = 0x7989;
constexpr USHORT kPID = 0x0001;

/* CC 接口号，见 hid_descriptor.h 的 INTF_CC_NUM */
constexpr UCHAR kCcInterface = 1;

/* MS OS 2.0 DeviceInterfaceGUIDs（hid_descriptor.h 的 HAL_USB_CC_GUID / HAL_USB_DT_GUID） */
GUID kGuidCc = {0x1F3C7A21, 0x8B4E, 0x4D95, {0xA6, 0xC1, 0x2E, 0x7B, 0x9F, 0x4D, 0x5A, 0x38}};
GUID kGuidDt = {0x6B1D7C3E, 0x4A2F, 0x4E8B, {0x9C, 0x5D, 0x1F, 0x0A, 0x2B, 0x3C, 0x4D, 0x5E}};
/* GUID_DEVINTERFACE_WINUSB */
GUID kGuidWinUsb = {0xDEE824EF, 0x729B, 0x4A0E, {0x9C, 0x14, 0xB7, 0x11, 0x7D, 0x33, 0xA8, 0x17}};
/* GUID_DEVINTERFACE_USB_DEVICE：只能枚举到复合设备父节点，仅作参考 */
GUID kGuidUsbDev = {0xA5DCBF10, 0x6530, 0x11D2, {0x90, 0x1F, 0x00, 0xC0, 0x4F, 0xB9, 0x51, 0xED}};

/* Rot-Gen 帧头 12 字节 + Rot-CC 头 4 字节 + 每条 sensor 记录 6 字节 */
constexpr int kRgHeader = 12;
constexpr int kCcHeader = 4;
constexpr int kSensorEntry = 6;

constexpr uint8_t kRgSof = 0x52;
constexpr uint8_t kRgVersion = 1;
constexpr uint8_t kRgOptRequest = 0x08;

constexpr uint8_t kCmdSys = 0x00;
constexpr uint8_t kSysKeyCount = 0x05;
constexpr uint8_t kCmdCalib = 0x04;
constexpr uint8_t kCalibSensorRpt = 0x04;
constexpr uint8_t kCalibSensorFreq = 0x05;
constexpr uint8_t kCmdNotify = 0x05;
constexpr uint8_t kNotifySensor = 0x01;

/* 控制阶段的管道读超时：保证控制命令不会永久阻塞 */
constexpr ULONG kControlTimeoutMs = 500;

/* ======================= 小工具 ======================= */

std::string wideToUtf8(const wchar_t *w)
{
    if (w == nullptr) {
        return {};
    }
    int need = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (need <= 0) {
        return {};
    }
    std::string out(static_cast<size_t>(need - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, out.data(), need, nullptr, nullptr);
    return out;
}

std::wstring lowerOf(const std::wstring &s)
{
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t c : s) {
        out.push_back(static_cast<wchar_t>(std::towlower(c)));
    }
    return out;
}

/* 常见 Win32 错误补一句人话，避免只看到一个数字 */
const char *winErrHint(DWORD e)
{
    switch (e) {
    case ERROR_ACCESS_DENIED:
        return "接口被占用（浏览器 / 另一个上位机还开着），先关掉它们";
    case ERROR_SHARING_VIOLATION:
        return "接口被独占打开，先关闭占用该设备的程序";
    case ERROR_NOT_ENOUGH_MEMORY:
        return "这个 PDO 不归 WinUSB 管：多半打开到了复合设备父节点，或接口未绑定 WinUSB 驱动";
    case ERROR_INVALID_HANDLE:
        return "句柄无效：CreateFile 用的路径不是 WinUSB 接口路径";
    case ERROR_SEM_TIMEOUT:
        return "传输超时：设备没在预期时间内给出数据（sensor 上报可能没开）";
    case ERROR_OPERATION_ABORTED:
        return "传输被取消（设备拔出或主动 CancelIoEx）";
    case ERROR_DEVICE_NOT_CONNECTED:
    case ERROR_NO_SUCH_DEVICE:
        return "设备已断开";
    case ERROR_NOT_SUPPORTED:
        return "该端点不支持此操作（端点方向/类型不匹配）";
    case ERROR_GEN_FAILURE:
        return "设备返回失败：端点 STALL，通常是请求的传输长度不合规";
    default:
        return "";
    }
}

/* ======================= CRC（与固件/网页同一套多项式） ======================= */

uint16_t gCrc16Tab[256];
uint8_t gCrc8Tab[256];

void initCrcTables()
{
    for (int i = 0; i < 256; ++i) {
        uint16_t crc = static_cast<uint16_t>(i << 8);
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc & 0x8000u) ? static_cast<uint16_t>((crc << 1) ^ 0x1021u)
                                  : static_cast<uint16_t>(crc << 1);
        }
        gCrc16Tab[i] = crc;

        uint8_t c8 = static_cast<uint8_t>(i);
        for (int bit = 0; bit < 8; ++bit) {
            c8 = (c8 & 0x80u) ? static_cast<uint8_t>((c8 << 1) ^ 0x07u)
                              : static_cast<uint8_t>(c8 << 1);
        }
        gCrc8Tab[i] = c8;
    }
}

uint16_t crc16Update(uint16_t crc, const uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n; ++i) {
        crc = static_cast<uint16_t>((crc << 8) ^ gCrc16Tab[((crc >> 8) ^ p[i]) & 0xFFu]);
    }
    return crc;
}

uint8_t crc8Of(const uint8_t *p, size_t n)
{
    uint8_t crc = 0;
    for (size_t i = 0; i < n; ++i) {
        crc = gCrc8Tab[(crc ^ p[i]) & 0xFFu];
    }
    return crc;
}

uint16_t readLe16(const uint8_t *p)
{
    return static_cast<uint16_t>(p[0] | (p[1] << 8));
}

uint32_t readLe32(const uint8_t *p)
{
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

/* 组一条 Rot-Gen + Rot-CC 请求帧 */
std::vector<uint8_t> makeRequestFrame(uint8_t cmd, uint8_t subcmd, const std::vector<uint8_t> &payload,
                                      uint16_t reserve = 0)
{
    const size_t msgLen = static_cast<size_t>(kCcHeader) + payload.size();
    std::vector<uint8_t> f(static_cast<size_t>(kRgHeader) + msgLen, 0);

    f[0] = kRgSof;
    f[1] = kRgVersion;
    f[2] = kRgOptRequest;
    f[3] = 0; /* src = 控制中心 */
    f[4] = 1; /* dst = 键盘 */
    f[5] = static_cast<uint8_t>(msgLen & 0xFFu);
    f[6] = static_cast<uint8_t>((msgLen >> 8) & 0xFFu);
    f[7] = 0; /* secret_key */
    f[8] = 0;
    f[9] = crc8Of(f.data(), 9);

    f[kRgHeader + 0] = cmd;
    f[kRgHeader + 1] = subcmd;
    f[kRgHeader + 2] = static_cast<uint8_t>(reserve & 0xFFu);
    f[kRgHeader + 3] = static_cast<uint8_t>((reserve >> 8) & 0xFFu);
    for (size_t i = 0; i < payload.size(); ++i) {
        f[static_cast<size_t>(kRgHeader) + kCcHeader + i] = payload[i];
    }

    uint16_t crc = crc16Update(0, f.data(), 10);
    crc = crc16Update(crc, f.data() + kRgHeader, msgLen);
    f[10] = static_cast<uint8_t>(crc & 0xFFu);
    f[11] = static_cast<uint8_t>((crc >> 8) & 0xFFu);
    return f;
}

/* ======================= 接口枚举 ======================= */

struct InterfaceEntry {
    std::wstring path;
    int mi = -1; /* 从路径里解出的 &MI_xx，解不出为 -1 */
    const char *guidName = "";
    bool vidPidMatch = false;
};

/* 路径形如 \\?\usb#vid_7989&pid_0001&mi_01#...#{guid}，从 &mi_01 里取接口号 */
int interfaceFromPath(const std::wstring &path)
{
    std::wstring lower = lowerOf(path);
    size_t pos = lower.find(L"&mi_");
    if (pos == std::wstring::npos) {
        return -1;
    }
    size_t at = pos + 4;
    if (at + 2 > lower.size()) {
        return -1;
    }
    int value = 0;
    for (size_t i = at; i < at + 2; ++i) {
        wchar_t c = lower[i];
        int digit;
        if (c >= L'0' && c <= L'9') {
            digit = c - L'0';
        } else if (c >= L'a' && c <= L'f') {
            digit = c - L'a' + 10;
        } else {
            return -1;
        }
        value = value * 16 + digit;
    }
    return value;
}

bool pathMatchesVidPid(const std::wstring &path)
{
    std::wstring lower = lowerOf(path);
    wchar_t want[48];
    std::swprintf(want, 48, L"vid_%04x&pid_%04x", kVID, kPID);
    return lower.find(want) != std::wstring::npos;
}

/* 用 CM_Get_Device_Interface_List 枚举某个接口类下"当前存在"的所有接口路径 */
void collectInterfacePaths(GUID &guid, const char *name, std::vector<InterfaceEntry> &out,
                           std::vector<std::wstring> &seen)
{
    ULONG len = 0;
    CONFIGRET cr = CM_Get_Device_Interface_List_SizeW(&len, &guid, nullptr,
                                                      CM_GET_DEVICE_INTERFACE_LIST_PRESENT);
    if (cr != CR_SUCCESS || len == 0) {
        std::printf("  [枚举] %-18s : 无条目 (cr=%lu)\n", name, static_cast<unsigned long>(cr));
        return;
    }

    std::vector<WCHAR> buf(len);
    cr = CM_Get_Device_Interface_ListW(&guid, nullptr, buf.data(), len,
                                       CM_GET_DEVICE_INTERFACE_LIST_PRESENT);
    if (cr != CR_SUCCESS) {
        std::printf("  [枚举] %-18s : 读取失败 (cr=%lu)\n", name, static_cast<unsigned long>(cr));
        return;
    }

    int added = 0;
    for (const WCHAR *p = buf.data(); *p != L'\0'; p += std::wcslen(p) + 1) {
        std::wstring path = p;
        std::wstring key = lowerOf(path);
        if (std::find(seen.begin(), seen.end(), key) != seen.end()) {
            continue; /* 同一接口可能同时挂在自定义 GUID 和 WinUSB GUID 下 */
        }
        seen.push_back(key);

        InterfaceEntry e;
        e.path = path;
        e.mi = interfaceFromPath(path);
        e.guidName = name;
        e.vidPidMatch = pathMatchesVidPid(path);
        out.push_back(e);
        ++added;
    }
    std::printf("  [枚举] %-18s : %d 条\n", name, added);
}

std::vector<InterfaceEntry> enumerateInterfaces()
{
    std::vector<InterfaceEntry> list;
    std::vector<std::wstring> seen;

    std::printf("接口枚举:\n");
    collectInterfacePaths(kGuidCc, "CC 自定义GUID", list, seen);
    collectInterfacePaths(kGuidDt, "DT 自定义GUID", list, seen);
    collectInterfacePaths(kGuidWinUsb, "WinUSB 通用GUID", list, seen);
    collectInterfacePaths(kGuidUsbDev, "USB 设备GUID(父)", list, seen);

    std::printf("\n");
    for (size_t i = 0; i < list.size(); ++i) {
        const InterfaceEntry &e = list[i];
        std::printf("  [%zu] %-3s MI=%-2d %-14s %s\n", i, e.vidPidMatch ? "*" : "-", e.mi, e.guidName,
                    wideToUtf8(e.path.c_str()).c_str());
    }
    std::printf("      (* 表示 VID/PID = %04X:%04X；MI=-1 是复合设备父节点，不能 WinUsb_Initialize)\n",
                kVID, kPID);
    return list;
}

/* 优先级：MI 号匹配 + VID/PID 匹配 > MI 号匹配 > VID/PID 匹配 */
int pickInterface(const std::vector<InterfaceEntry> &list, int wantMi)
{
    int best = -1;
    int bestScore = 0;
    for (size_t i = 0; i < list.size(); ++i) {
        const InterfaceEntry &e = list[i];
        int score = 0;
        if (e.vidPidMatch && e.mi == wantMi) {
            score = 3;
        } else if (e.mi == wantMi) {
            score = 2;
        } else if (e.vidPidMatch && e.mi >= 0) {
            score = 1;
        }
        if (score > bestScore) {
            bestScore = score;
            best = static_cast<int>(i);
        }
    }
    return best;
}

/* ======================= 设备打开与描述符 ======================= */

struct CcDevice {
    HANDLE dev = INVALID_HANDLE_VALUE;
    WINUSB_INTERFACE_HANDLE winusb = nullptr;
    HANDLE iocp = nullptr;
    UCHAR epIn = 0;
    UCHAR epOut = 0;
    USHORT mpsIn = 0;
    USHORT mpsOut = 0;
    UCHAR typeIn = 0;
    UCHAR typeOut = 0;
    ULONG speed = 0;
    UCHAR interfaceNumber = 0xFF;
    std::wstring path;
};

const char *pipeTypeName(UCHAR t)
{
    switch (t) {
    case UsbdPipeTypeControl:
        return "控制";
    case UsbdPipeTypeIsochronous:
        return "等时";
    case UsbdPipeTypeBulk:
        return "批量";
    case UsbdPipeTypeInterrupt:
        return "中断";
    default:
        return "未知";
    }
}

/* WinUSB 的 USB_DEVICE_SPEED 枚举是 1=Low 2=Full 3=High（老 API，没有 SuperSpeed） */
const char *speedName(ULONG s)
{
    switch (s) {
    case 1:
        return "Low Speed";
    case 2:
        return "Full Speed (12Mbps)";
    case 3:
        return "High Speed (480Mbps)";
    case 4:
        return "Super Speed";
    default:
        return "未知";
    }
}

bool setPipePolicy(WINUSB_INTERFACE_HANDLE winusb, UCHAR pipeId, ULONG policy, const void *value,
                   ULONG valueLen, const char *what)
{
    if (!WinUsb_SetPipePolicy(winusb, pipeId, policy, valueLen, const_cast<void *>(value))) {
        std::printf("  警告: 设置管道策略 %s 失败: %lu\n", what,
                    static_cast<unsigned long>(GetLastError()));
        return false;
    }
    return true;
}

bool openDevice(const InterfaceEntry &entry, CcDevice &out)
{
    const std::string path = wideToUtf8(entry.path.c_str());

    HANDLE dev = CreateFileW(entry.path.c_str(), GENERIC_READ | GENERIC_WRITE,
                             FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                             FILE_FLAG_OVERLAPPED, nullptr);
    if (dev == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        std::printf("  CreateFile 失败: %lu (%s)\n    %s\n", static_cast<unsigned long>(e), winErrHint(e),
                    path.c_str());
        return false;
    }

    WINUSB_INTERFACE_HANDLE winusb = nullptr;
    if (!WinUsb_Initialize(dev, &winusb)) {
        DWORD e = GetLastError();
        std::printf("  WinUsb_Initialize 失败: %lu (%s)\n    %s\n", static_cast<unsigned long>(e),
                    winErrHint(e), path.c_str());
        CloseHandle(dev);
        return false;
    }

    USB_INTERFACE_DESCRIPTOR ifDesc{};
    if (!WinUsb_QueryInterfaceSettings(winusb, 0, &ifDesc)) {
        DWORD e = GetLastError();
        std::printf("  WinUsb_QueryInterfaceSettings 失败: %lu (%s)\n", static_cast<unsigned long>(e),
                    winErrHint(e));
        WinUsb_Free(winusb);
        CloseHandle(dev);
        return false;
    }

    std::printf("  接口号=%u  类=%02X/%02X/%02X  端点数=%u\n",
                static_cast<unsigned>(ifDesc.bInterfaceNumber),
                static_cast<unsigned>(ifDesc.bInterfaceClass),
                static_cast<unsigned>(ifDesc.bInterfaceSubClass),
                static_cast<unsigned>(ifDesc.bInterfaceProtocol),
                static_cast<unsigned>(ifDesc.bNumEndpoints));

    UCHAR inPipe = 0, outPipe = 0;
    USHORT mpsIn = 0, mpsOut = 0;
    UCHAR typeIn = 0, typeOut = 0;

    for (UCHAR i = 0; i < ifDesc.bNumEndpoints; ++i) {
        WINUSB_PIPE_INFORMATION pipe{};
        if (!WinUsb_QueryPipe(winusb, 0, i, &pipe)) {
            std::printf("    WinUsb_QueryPipe(%u) 失败: %lu\n", static_cast<unsigned>(i),
                        static_cast<unsigned long>(GetLastError()));
            continue;
        }
        const bool isIn = (pipe.PipeId & 0x80u) != 0;
        std::printf("    端点 0x%02X %-3s %-4s MPS=%u 间隔=%u\n", static_cast<unsigned>(pipe.PipeId),
                    isIn ? "IN" : "OUT", pipeTypeName(static_cast<UCHAR>(pipe.PipeType)),
                    static_cast<unsigned>(pipe.MaximumPacketSize), static_cast<unsigned>(pipe.Interval));
        if (isIn) {
            /* IN 端点优先取中断，没有中断才退回批量 */
            if (inPipe == 0 || pipe.PipeType == UsbdPipeTypeInterrupt) {
                inPipe = pipe.PipeId;
                mpsIn = pipe.MaximumPacketSize;
                typeIn = static_cast<UCHAR>(pipe.PipeType);
            }
        } else if (outPipe == 0) {
            outPipe = pipe.PipeId;
            mpsOut = pipe.MaximumPacketSize;
            typeOut = static_cast<UCHAR>(pipe.PipeType);
        }
    }

    if (inPipe == 0) {
        std::printf("  该接口没有 IN 端点\n");
        WinUsb_Free(winusb);
        CloseHandle(dev);
        return false;
    }

    ULONG speed = 0;
    ULONG speedLen = sizeof(speed);
    if (!WinUsb_QueryDeviceInformation(winusb, DEVICE_SPEED, &speedLen, &speed)) {
        speed = 0;
    }

    out.dev = dev;
    out.winusb = winusb;
    out.epIn = inPipe;
    out.epOut = outPipe;
    out.mpsIn = mpsIn;
    out.mpsOut = mpsOut;
    out.typeIn = typeIn;
    out.typeOut = typeOut;
    out.speed = speed;
    out.interfaceNumber = ifDesc.bInterfaceNumber;
    out.path = entry.path;

    std::printf("  设备速度: %s\n", speedName(speed));
    return true;
}

/* ======================= 异步 IO ======================= */

struct Slot {
    OVERLAPPED ov{};
    std::vector<uint8_t> buf;
};

/* OVERLAPPED 必须是首成员，才能用完成包里的地址反查 Slot */
static_assert(offsetof(Slot, ov) == 0, "OVERLAPPED must be the first member of Slot");

struct Completion {
    LPOVERLAPPED pov = nullptr;
    DWORD bytes = 0;
    DWORD err = ERROR_SUCCESS;
    LONGLONG qpc = 0;
};

/*
 * 提交一笔异步读。
 * 关联了完成端口且没有设置 FILE_SKIP_COMPLETION_PORT_ON_SUCCESS 时，
 * 同步完成（TRUE）与挂起（ERROR_IO_PENDING）都会产生且只产生一个完成包，
 * 所以这里两种都算提交成功。
 */
bool postRead(const CcDevice &d, Slot &s)
{
    std::memset(&s.ov, 0, sizeof(OVERLAPPED));
    DWORD transferred = 0;
    if (WinUsb_ReadPipe(d.winusb, d.epIn, s.buf.data(), static_cast<ULONG>(s.buf.size()), &transferred,
                        &s.ov)) {
        return true;
    }
    return GetLastError() == ERROR_IO_PENDING;
}

bool postWrite(const CcDevice &d, const uint8_t *data, ULONG len, OVERLAPPED &ov)
{
    std::memset(&ov, 0, sizeof(OVERLAPPED));
    DWORD transferred = 0;
    if (WinUsb_WritePipe(d.winusb, d.epOut, const_cast<uint8_t *>(data), len, &transferred, &ov)) {
        return true;
    }
    return GetLastError() == ERROR_IO_PENDING;
}

/* 调试开关：打印每一笔 IO 完成包的字节数/错误码 */
bool gDebugIo = false;

/* 等待任意一笔完成。返回 false 表示端口等待超时（此时没有完成包被取走） */
bool waitCompletion(HANDLE iocp, DWORD timeoutMs, Completion &c)
{
    DWORD bytes = 0;
    ULONG_PTR key = 0;
    LPOVERLAPPED pov = nullptr;
    BOOL ok = GetQueuedCompletionStatus(iocp, &bytes, &key, &pov, timeoutMs);

    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    c.qpc = now.QuadPart;

    if (pov == nullptr) {
        if (gDebugIo) {
            std::printf("    [io] 端口等待超时 %lu ms\n", static_cast<unsigned long>(timeoutMs));
        }
        return false;
    }
    c.pov = pov;
    c.bytes = bytes;
    c.err = ok ? ERROR_SUCCESS : GetLastError();
    if (gDebugIo) {
        std::printf("    [io] 完成: bytes=%lu err=%lu\n", static_cast<unsigned long>(bytes),
                    static_cast<unsigned long>(c.err));
    }
    return true;
}

/* ======================= 帧解析 ======================= */

struct FrameInfo {
    int result = 0; /* 0=不是 Rot-Gen 帧 1=有效 2=格式/CRC 错误 */
    uint8_t cmd = 0;
    uint8_t subcmd = 0;
    bool isNotify = false;
    const uint8_t *data = nullptr;
    size_t dataLen = 0;
    size_t payloadLen = 0;
};

FrameInfo parseFrame(const uint8_t *p, size_t n, bool checkCrc)
{
    FrameInfo f;
    if (n < static_cast<size_t>(kRgHeader + kCcHeader) || p[0] != kRgSof || p[1] != kRgVersion) {
        return f;
    }
    size_t payloadLen = readLe16(p + 5);
    if (payloadLen != n - static_cast<size_t>(kRgHeader) || payloadLen < static_cast<size_t>(kCcHeader)) {
        f.result = 2;
        return f;
    }
    if (checkCrc) {
        uint16_t crc = crc16Update(crc16Update(0, p, 10), p + kRgHeader, payloadLen);
        if (crc8Of(p, 9) != p[9] || crc != readLe16(p + 10)) {
            f.result = 2;
            return f;
        }
    }
    f.result = 1;
    f.cmd = p[kRgHeader + 0];
    f.subcmd = p[kRgHeader + 1];
    f.isNotify = (f.cmd == kCmdNotify);
    f.data = p + kRgHeader + kCcHeader;
    f.dataLen = payloadLen - kCcHeader;
    f.payloadLen = payloadLen;
    return f;
}

/* ======================= CC 控制通道 ======================= */

class CcLink {
public:
    explicit CcLink(CcDevice &dev) : d_(dev)
    {
        /*
         * 读缓冲必须至少是端点 MPS。
         * 0 长度或小于 MPS 的读请求会被 WinUSB 直接拒绝（ERROR_INVALID_FUNCTION），
         * 而且不会去取走设备已经挂在端点上的那笔数据 —— 设备侧会一直等完成中断，
         * 之后所有应答都只能堆在队列里（固件日志 "reply queue full"）。
         */
        readSlot_.buf.resize(d_.mpsIn != 0 ? d_.mpsIn : 512);
    }

    void setCheckCrc(bool on) { checkCrc_ = on; }

    /* 发一帧并等它的完成包 */
    bool writeFrame(const std::vector<uint8_t> &frame)
    {
        /*
         * OVERLAPPED 必须是长生命周期的成员，不能放栈上：
         * 完成包可能在 writeFrame 返回之后才被别的等待取到，那时栈已经失效，
         * 按 OVERLAPPED 地址反查对象就会野指针（表现为 0xC0000005）。
         */
        if (!postWrite(d_, frame.data(), static_cast<ULONG>(frame.size()), writeOv_)) {
            DWORD e = GetLastError();
            std::printf("  写请求提交失败: %lu (%s)\n", static_cast<unsigned long>(e), winErrHint(e));
            return false;
        }

        Completion c;
        for (;;) {
            if (!waitCompletion(d_.iocp, kControlTimeoutMs + 500, c)) {
                std::printf("  写请求超时\n");
                return false;
            }
            if (c.pov == &writeOv_) {
                break;
            }
            ++strayCompletions_; /* 别的传输的完成包，丢掉继续等自己那笔 */
        }
        if (c.err != ERROR_SUCCESS) {
            std::printf("  写完成错误: %lu (%s)\n", static_cast<unsigned long>(c.err), winErrHint(c.err));
            return false;
        }
        return true;
    }

    /*
     * 读一帧。返回 false 表示端口级失败（重发即可）；
     * gotData=false 表示 timeoutMs 内设备没给数据（正常空转）。
     * 超时会主动 CancelIoEx 撤销这一笔读，避免它一直挂在端点上抢走后面的应答。
     */
    bool readFrame(std::vector<uint8_t> &out, bool &gotData, uint32_t timeoutMs,
                   LONGLONG *qpcOut = nullptr)
    {
        gotData = false;
        if (qpcOut != nullptr) {
            *qpcOut = 0;
        }
        if (!readPosted_) {
            if (!postRead(d_, readSlot_)) {
                return false;
            }
            readPosted_ = true;
        }

        Completion c;
        const DWORD start = GetTickCount();
        bool gotMine = false;
        for (;;) {
            const DWORD elapsed = GetTickCount() - start;
            const DWORD left = elapsed >= timeoutMs ? 0 : (timeoutMs - elapsed);
            if (left == 0) {
                break;
            }
            if (!waitCompletion(d_.iocp, left, c)) {
                break;
            }
            if (c.pov == &readSlot_.ov) {
                gotMine = true;
                break;
            }
            ++strayCompletions_; /* 丢掉不属于这次读的完成包 */
        }

        if (!gotMine) {
            /* 端口等待超时：撤销这笔读，并把它作废的完成包收掉 */
            if (CancelIoEx(d_.dev, &readSlot_.ov)) {
                Completion aborted;
                waitCompletion(d_.iocp, 1000, aborted);
                readPosted_ = false;
            }
            return true;
        }

        readPosted_ = false;
        if (qpcOut != nullptr) {
            *qpcOut = c.qpc;
        }
        if (c.err == ERROR_SEM_TIMEOUT || c.err == ERROR_OPERATION_ABORTED) {
            out.clear();
            return true;
        }
        if (c.err != ERROR_SUCCESS) {
            return false;
        }
        out.assign(readSlot_.buf.begin(), readSlot_.buf.begin() + c.bytes);
        gotData = c.bytes > 0;
        return true;
    }

    /* 请求-应答：cmd/subcmd 匹配的应答写进 resp（含 4 字节状态） */
    bool request(uint8_t cmd, uint8_t subcmd, const std::vector<uint8_t> &payload,
                 std::vector<uint8_t> &resp, uint32_t timeoutMs, int retries, uint32_t &statusOut)
    {
        std::vector<uint8_t> frame = makeRequestFrame(cmd, subcmd, payload);

        for (int attempt = 1; attempt <= retries; ++attempt) {
            if (!writeFrame(frame)) {
                continue;
            }
            DWORD start = GetTickCount();
            while (GetTickCount() - start < timeoutMs) {
                std::vector<uint8_t> in;
                bool got = false;
                if (!readFrame(in, got, 1000)) {
                    break;
                }
                if (!got) {
                    continue;
                }
                FrameInfo f = parseFrame(in.data(), in.size(), checkCrc_);
                if (f.result != 1 || f.isNotify) {
                    continue;
                }
                if (f.cmd != cmd || f.subcmd != subcmd) {
                    continue;
                }
                resp.assign(f.data, f.data + f.dataLen);
                statusOut = f.dataLen >= 4 ? readLe32(f.data) : 0xFFFFFFFFu;
                return true;
            }
            if (attempt < retries) {
                std::printf("    请求 cmd=0x%02X/0x%02X 超时，重试 %d/%d\n", static_cast<unsigned>(cmd),
                            static_cast<unsigned>(subcmd), attempt + 1, retries);
            }
        }
        return false;
    }

    /* 0x00/0x05 的应答 payload 就是按键数本身（u32），不是状态码 */
    uint32_t queryKeyCount()
    {
        std::vector<uint8_t> resp;
        uint32_t ignored = 0;
        if (!request(kCmdSys, kSysKeyCount, {}, resp, 800, 5, ignored)) {
            return 0;
        }
        if (resp.size() < 4) {
            return 0;
        }
        return readLe32(resp.data());
    }

    bool setSensorFreq(uint16_t hz)
    {
        std::vector<uint8_t> payload(4, 0);
        payload[0] = static_cast<uint8_t>(hz & 0xFFu);
        payload[1] = static_cast<uint8_t>((hz >> 8) & 0xFFu);

        std::vector<uint8_t> resp;
        uint32_t status = 0xFFFFFFFFu;
        if (!request(kCmdCalib, kCalibSensorFreq, payload, resp, 1500, 5, status)) {
            std::printf("  设置频率无应答\n");
            return false;
        }
        if (status != 0) {
            std::printf("  设置频率失败: 状态 0x%08lX\n", static_cast<unsigned long>(status));
            return false;
        }
        return true;
    }

    bool setSensorReport(bool en, uint8_t dataTy)
    {
        std::vector<uint8_t> payload(2, 0);
        payload[0] = en ? 1 : 0;
        payload[1] = dataTy;

        std::vector<uint8_t> resp;
        uint32_t status = 0xFFFFFFFFu;
        if (!request(kCmdCalib, kCalibSensorRpt, payload, resp, 2000, 5, status)) {
            std::printf("  %s sensor 上报无应答\n", en ? "开启" : "关闭");
            return false;
        }
        if (status != 0) {
            std::printf("  %s sensor 上报失败: 状态 0x%08lX\n", en ? "开启" : "关闭",
                        static_cast<unsigned long>(status));
            return false;
        }
        return true;
    }

    /* 把设备里堆积的旧数据读掉，最多 maxFrames 帧 */
    void drain(size_t maxFrames)
    {
        for (size_t i = 0; i < maxFrames; ++i) {
            std::vector<uint8_t> junk;
            bool got = false;
            if (!readFrame(junk, got, 1000) || !got) {
                break;
            }
        }
    }

private:
    CcDevice &d_;
    Slot readSlot_;
    bool readPosted_ = false;
    bool checkCrc_ = false;
    OVERLAPPED writeOv_{};     /* 必须是成员：完成包可能晚于调用返回 */
    int strayCompletions_ = 0; /* 丢弃的陌生完成包计数 */
};

/* ======================= 统计 ======================= */

struct Bucket {
    uint64_t packets = 0;
    uint64_t bytes = 0;
    uint64_t sensor = 0;
};

struct Stats {
    uint64_t packets = 0;
    uint64_t bytes = 0;
    uint64_t sensorFrames = 0;
    uint64_t otherFrames = 0;
    uint64_t badFrames = 0;
    uint64_t crcErrors = 0;
    uint64_t zeroLen = 0;
    uint64_t entriesTotal = 0;
    uint64_t entriesBad = 0;  /* 条目数与按键数不符的帧数 */
    uint64_t kiGapFrames = 0; /* 帧内 ki 不连续/重复的帧数 */
    uint64_t ioTimeouts = 0;
    uint64_t shortGaps = 0; /* < 20us：主机在成批取包 */
    uint64_t longGaps = 0;  /* > 300us：有空洞 */
    double gapMin = 1e18;
    double gapMax = 0.0;
    double gapSum = 0.0;
    uint64_t gapCount = 0;
    std::vector<double> gapsUs;
    std::vector<Bucket> perSecond;
    double handleSec = 0.0;
};

void recordGap(Stats &st, double gapUs)
{
    st.gapMin = std::min(st.gapMin, gapUs);
    st.gapMax = std::max(st.gapMax, gapUs);
    st.gapSum += gapUs;
    ++st.gapCount;

    if (gapUs < 20.0) {
        ++st.shortGaps;
    }
    if (gapUs > 300.0) {
        ++st.longGaps;
    }

    constexpr size_t kMaxGapSamples = 4u * 1024u * 1024u;
    if (st.gapsUs.size() < kMaxGapSamples) {
        st.gapsUs.push_back(gapUs);
    }
}

double percentile(std::vector<double> &sorted, double q)
{
    if (sorted.empty()) {
        return 0.0;
    }
    size_t idx = static_cast<size_t>(q * static_cast<double>(sorted.size() - 1) + 0.5);
    if (idx >= sorted.size()) {
        idx = sorted.size() - 1;
    }
    return sorted[idx];
}

/* ======================= 参数 ======================= */

struct Options {
    int seconds = 10;
    int pending = 16;
    int interfaceNum = kCcInterface;
    int freq = 8000;
    int dataTy = 1; /* 0=val 1=dist 2=cmp_val 3=cmp_dist */
    int warmupMs = 200;
    bool noCtrl = false;
    bool listOnly = false;
    bool probeOnly = false;
    bool keepOn = false;
    bool checkCrc = false;
    bool boost = true;
    bool dumpFrames = false;
    int dtLogSec = 0;
    int inTimeoutMs = static_cast<int>(kControlTimeoutMs);
    bool rawIo = true;
    int debugIo = 0;
    int burst = 0;
    bool resetPipe = false;
    bool reboot = false;
    bool readTest = false;
    int burstKind = 0;
    bool reconfig = false;
    std::string csvPath;
};

void printUsage()
{
    std::printf(
        "用法: sensor_bench.exe [选项]\n"
        "  -t, --time <秒>      采集时长，默认 10\n"
        "  -p, --pending <n>    预提交的读请求数，默认 16（越大越抗调度抖动）\n"
        "  -i, --iface <n>      CC 接口号，默认 1\n"
        "  -f, --freq <Hz>      上报频率，默认 8000（1~8000）\n"
        "      --ty <0..3>      sensor 数据格式：0=val 1=dist 2=cmp_val 3=cmp_dist，默认 1\n"
        "      --warmup <ms>    开始统计前的预热，默认 200\n"
        "      --no-ctrl        不发 开启/设置频率/关闭 命令（设备已被别的上位机开启时用）\n"
        "      --keep           结束后不关闭 sensor 上报\n"
        "      --crc            校验每帧 CRC8/CRC16（多花约 3us/帧，默认关）\n"
        "      --csv <文件>     把每包到达时刻写进 CSV\n"
        "      --dt <秒>        只看设备 DT 日志（诊断口），不采集\n"
        "      --frames         打印几条请求帧的十六进制，便于和网页实现对比\n"
        "      --list           只列接口\n"
        "      --probe          只枚举 + 打开 + 打印描述符，不采集\n"
        "      --read-test      对 IN 管道做几种读法自检（排错用）\n"
        "      --burst <n>      连发 n 条请求不读应答，测单帧往返节奏\n"
        "      --burst-kind <k> 0=KEYCOUNT(20B) 1=SYS_INFO(77B) 2=KC_GET(336B) 3=TICK_GET(496B)\n"
        "      --reconfig       给设备重发 SET_CONFIGURATION(1)，恢复卡住的 CC 应答\n"
        "      --reboot         发 0x00/0x03 软重启设备并等它重新枚举\n"
        "      --reset-pipe     打开后先 AbortPipe+ResetPipe 复位 IN 管道\n"
        "      --in-timeout <ms> 控制阶段管道读超时，0=不限时，默认 500\n"
        "      --no-raw         关闭 RAW_IO 策略\n"
        "      --debug-io       打印每笔 IO 完成包的字节数/错误码\n"
        "      --no-boost       不把采集线程提到 TIME_CRITICAL\n"
        "  -h, --help           显示本帮助\n");
}

std::string argValue(int argc, char **argv, int &i)
{
    if (i + 1 < argc) {
        return argv[++i];
    }
    return {};
}

bool parseArgs(int argc, char **argv, Options &opt)
{
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "-h" || a == "--help") {
            printUsage();
            return false;
        } else if (a == "-t" || a == "--time") {
            opt.seconds = std::atoi(argValue(argc, argv, i).c_str());
        } else if (a == "-p" || a == "--pending") {
            opt.pending = std::atoi(argValue(argc, argv, i).c_str());
        } else if (a == "-i" || a == "--iface") {
            opt.interfaceNum = std::atoi(argValue(argc, argv, i).c_str());
        } else if (a == "-f" || a == "--freq") {
            opt.freq = std::atoi(argValue(argc, argv, i).c_str());
        } else if (a == "--ty") {
            opt.dataTy = std::atoi(argValue(argc, argv, i).c_str());
        } else if (a == "--warmup") {
            opt.warmupMs = std::atoi(argValue(argc, argv, i).c_str());
        } else if (a == "--no-ctrl") {
            opt.noCtrl = true;
        } else if (a == "--list") {
            opt.listOnly = true;
        } else if (a == "--probe") {
            opt.probeOnly = true;
        } else if (a == "--keep") {
            opt.keepOn = true;
        } else if (a == "--crc") {
            opt.checkCrc = true;
        } else if (a == "--no-boost") {
            opt.boost = false;
        } else if (a == "--csv") {
            opt.csvPath = argValue(argc, argv, i);
        } else if (a == "--frames") {
            opt.dumpFrames = true;
        } else if (a == "--dt") {
            opt.dtLogSec = std::atoi(argValue(argc, argv, i).c_str());
        } else if (a == "--in-timeout") {
            opt.inTimeoutMs = std::atoi(argValue(argc, argv, i).c_str());
        } else if (a == "--no-raw") {
            opt.rawIo = false;
        } else if (a == "--debug-io") {
            opt.debugIo = 1;
        } else if (a == "--burst") {
            opt.burst = std::atoi(argValue(argc, argv, i).c_str());
        } else if (a == "--reset-pipe") {
            opt.resetPipe = true;
        } else if (a == "--reboot") {
            opt.reboot = true;
        } else if (a == "--read-test") {
            opt.readTest = true;
        } else if (a == "--burst-kind") {
            opt.burstKind = std::atoi(argValue(argc, argv, i).c_str());
        } else if (a == "--reconfig") {
            opt.reconfig = true;
        } else {
            /* 兼容旧用法：第一个裸参数当秒数 */
            int v = std::atoi(a.c_str());
            if (v > 0) {
                opt.seconds = v;
            } else {
                std::printf("未知参数: %s\n", a.c_str());
                printUsage();
                return false;
            }
        }
    }

    opt.seconds = std::max(1, opt.seconds);
    opt.pending = std::max(1, std::min(256, opt.pending));
    opt.freq = std::max(1, std::min(8000, opt.freq));
    if (opt.dataTy < 0 || opt.dataTy > 3) {
        opt.dataTy = 1;
    }
    if (opt.warmupMs < 0) {
        opt.warmupMs = 0;
    }
    return true;
}

/* ======================= 打开 / 关闭 ======================= */

bool openCc(const InterfaceEntry &entry, CcDevice &cc, const Options &opt)
{
    if (!openDevice(entry, cc)) {
        return false;
    }

    cc.iocp = CreateIoCompletionPort(cc.dev, nullptr, 0, 1);
    if (cc.iocp == nullptr) {
        std::printf("  CreateIoCompletionPort 失败: %lu\n", static_cast<unsigned long>(GetLastError()));
        WinUsb_Free(cc.winusb);
        CloseHandle(cc.dev);
        cc.winusb = nullptr;
        cc.dev = INVALID_HANDLE_VALUE;
        return false;
    }

    /* 控制阶段的管道超时；0 表示不设超时，靠 readFrame 自己 CancelIoEx */
    ULONG timeout = static_cast<ULONG>(std::max(0, opt.inTimeoutMs));
    setPipePolicy(cc.winusb, cc.epIn, PIPE_TRANSFER_TIMEOUT, &timeout, sizeof(timeout), "IN 超时");
    setPipePolicy(cc.winusb, cc.epOut, PIPE_TRANSFER_TIMEOUT, &timeout, sizeof(timeout), "OUT 超时");

    /* RAW_IO：短包立即返回实际字节数，不按 MPS 补齐 */
    UCHAR rawIo = opt.rawIo ? 1 : 0;
    setPipePolicy(cc.winusb, cc.epIn, RAW_IO, &rawIo, sizeof(rawIo), "RAW_IO");

    /* 短包即终止传输，避免 OUT 端点等满 MPS */
    UCHAR shortPacket = 1;
    setPipePolicy(cc.winusb, cc.epOut, SHORT_PACKET_TERMINATE, &shortPacket, sizeof(shortPacket),
                  "SHORT_PACKET_TERMINATE");

    /*
     * 复位 IN 管道（清数据翻转 + 清 STALL）。
     *
     * 上一次上位机断开时，如果设备恰好有一笔 IN 传输还挂在端点上没被取走，
     * 设备的完成中断就永远不会来；固件里 tx_in_flight 会一直是 true，之后
     * 所有 reply 都只能堆在队列里（DT 日志会打印 "reply queue full"）。
     * 主机侧先 AbortPipe + ResetPipe，把端点拉回干净状态，设备那笔旧传输
     * 就能被重新取走，固件的 tx_in_flight 也才有机会被清掉。
     */
    if (opt.resetPipe) {
        (void)WinUsb_AbortPipe(cc.winusb, cc.epIn);
        if (WinUsb_ResetPipe(cc.winusb, cc.epIn)) {
            std::printf("  已复位 IN 管道 0x%02X\n", static_cast<unsigned>(cc.epIn));
        } else {
            std::printf("  IN 管道复位失败: %lu\n", static_cast<unsigned long>(GetLastError()));
        }
    }
    return true;
}

void closeCc(CcDevice &cc)
{
    if (cc.winusb != nullptr) {
        WinUsb_Free(cc.winusb);
        cc.winusb = nullptr;
    }
    if (cc.dev != INVALID_HANDLE_VALUE) {
        CancelIoEx(cc.dev, nullptr);
        CloseHandle(cc.dev);
        cc.dev = INVALID_HANDLE_VALUE;
    }
    if (cc.iocp != nullptr) {
        CloseHandle(cc.iocp);
        cc.iocp = nullptr;
    }
}

/* ======================= 读管道自检 ======================= */

/*
 * 不经过 IOCP，直接对 CC 的 IN 管道做几次 event 方式的读，把每次的
 * 返回值/错误码/字节数打出来。用来区分"设备没发数据"和"WinUSB 直接拒绝这笔读"。
 */
int runReadTest(const InterfaceEntry &entry)
{
    HANDLE dev = CreateFileW(entry.path.c_str(), GENERIC_READ | GENERIC_WRITE,
                             FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                             FILE_FLAG_OVERLAPPED, nullptr);
    if (dev == INVALID_HANDLE_VALUE) {
        std::printf("CreateFile 失败: %lu\n", static_cast<unsigned long>(GetLastError()));
        return 1;
    }
    WINUSB_INTERFACE_HANDLE winusb = nullptr;
    if (!WinUsb_Initialize(dev, &winusb)) {
        std::printf("WinUsb_Initialize 失败: %lu\n", static_cast<unsigned long>(GetLastError()));
        CloseHandle(dev);
        return 1;
    }

    USB_INTERFACE_DESCRIPTOR ifDesc{};
    WinUsb_QueryInterfaceSettings(winusb, 0, &ifDesc);

    UCHAR inPipe = 0;
    USHORT mps = 0;
    for (UCHAR i = 0; i < ifDesc.bNumEndpoints; ++i) {
        WINUSB_PIPE_INFORMATION p{};
        if (WinUsb_QueryPipe(winusb, 0, i, &p) && (p.PipeId & 0x80u) != 0) {
            inPipe = p.PipeId;
            mps = p.MaximumPacketSize;
            break;
        }
    }
    if (inPipe == 0) {
        std::printf("没有 IN 端点\n");
        WinUsb_Free(winusb);
        CloseHandle(dev);
        return 1;
    }
    std::printf("IN 端点 0x%02X MPS=%u\n\n", static_cast<unsigned>(inPipe), static_cast<unsigned>(mps));

    struct Variant {
        ULONG len;
        UCHAR rawIo;
        ULONG timeoutMs;
        const char *label;
    };
    const Variant variants[] = {
        {512, 1, 0, "512B RAW_IO=1 无超时"},
        {512, 0, 0, "512B RAW_IO=0 无超时"},
        {64, 1, 0, "64B  RAW_IO=1 无超时"},
        {1024, 1, 0, "1024B RAW_IO=1 无超时"},
        {512, 1, 500, "512B RAW_IO=1 超时500"},
    };

    for (const Variant &v : variants) {
        UCHAR raw = v.rawIo;
        WinUsb_SetPipePolicy(winusb, inPipe, RAW_IO, sizeof(raw), &raw);
        ULONG to = v.timeoutMs;
        WinUsb_SetPipePolicy(winusb, inPipe, PIPE_TRANSFER_TIMEOUT, sizeof(to), &to);

        OVERLAPPED ov{};
        HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        ov.hEvent = ev;

        std::vector<uint8_t> buf(v.len);
        DWORD tr = 0;
        BOOL ok = WinUsb_ReadPipe(winusb, inPipe, buf.data(), v.len, &tr, &ov);
        DWORD e = ok ? 0 : GetLastError();
        std::printf("  %-22s 提交: ret=%d err=%lu", v.label, ok ? 1 : 0, static_cast<unsigned long>(e));

        if (!ok && e == ERROR_IO_PENDING) {
            DWORD w = WaitForSingleObject(ev, 400);
            if (w == WAIT_OBJECT_0) {
                DWORD got = 0;
                BOOL gr = WinUsb_GetOverlappedResult(winusb, &ov, &got, FALSE);
                DWORD gre = gr ? 0 : GetLastError();
                std::printf("  -> 完成 got=%lu gr=%d err=%lu", static_cast<unsigned long>(got), gr ? 1 : 0,
                            static_cast<unsigned long>(gre));
            } else {
                std::printf("  -> 400ms 内无完成");
                (void)CancelIoEx(dev, &ov);
                WaitForSingleObject(ev, 1000);
            }
        } else if (ok) {
            std::printf("  -> 同步完成 bytes=%lu", static_cast<unsigned long>(tr));
        }
        std::printf("\n");
        CloseHandle(ev);
    }

    WinUsb_Free(winusb);
    CloseHandle(dev);
    return 0;
}

/* ======================= 重新配置（不动硬件线的恢复手段） ======================= */

/*
 * 给设备重发一次 SET_CONFIGURATION(1)。
 *
 * 设备端在 SET_CONFIGURATION 时会重新初始化端点并触发 configured 回调；
 * 固件 rotcc 的 _configured_callback 会递增 usb_gen，CC 线程随后执行 _tx_reset()，
 * 把卡住的 tx_in_flight 清掉、丢掉积压的 reply。也就是不插拔、不重启地把
 * "reply queue full / 收不到应答" 的状态救回来。
 *
 * 注意：控制传输也可能进完成端口，所以这条路径单独开一个不带 IOCP 的句柄。
 */
int runReconfig(const InterfaceEntry &entry)
{
    HANDLE dev = CreateFileW(entry.path.c_str(), GENERIC_READ | GENERIC_WRITE,
                             FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                             FILE_FLAG_OVERLAPPED, nullptr);
    if (dev == INVALID_HANDLE_VALUE) {
        std::printf("CreateFile 失败: %lu (%s)\n", static_cast<unsigned long>(GetLastError()),
                    winErrHint(GetLastError()));
        return 1;
    }
    WINUSB_INTERFACE_HANDLE winusb = nullptr;
    if (!WinUsb_Initialize(dev, &winusb)) {
        std::printf("WinUsb_Initialize 失败: %lu (%s)\n", static_cast<unsigned long>(GetLastError()),
                    winErrHint(GetLastError()));
        CloseHandle(dev);
        return 1;
    }

    WINUSB_SETUP_PACKET sp{};
    sp.RequestType = 0x00; /* host -> device, standard, recipient=device */
    sp.Request = 0x09;     /* SET_CONFIGURATION */
    sp.Value = 1;
    sp.Index = 0;
    sp.Length = 0;

    OVERLAPPED ov{};
    HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    ov.hEvent = ev;

    ULONG transferred = 0;
    BOOL ok = WinUsb_ControlTransfer(winusb, sp, nullptr, 0, &transferred, &ov);
    if (!ok && GetLastError() == ERROR_IO_PENDING) {
        DWORD w = WaitForSingleObject(ev, 2000);
        DWORD got = 0;
        ok = (w == WAIT_OBJECT_0) && WinUsb_GetOverlappedResult(winusb, &ov, &got, FALSE);
    }
    const DWORD err = ok ? 0 : GetLastError();
    std::printf("SET_CONFIGURATION(1): %s (err=%lu)\n", ok ? "成功" : "失败",
                static_cast<unsigned long>(err));

    CloseHandle(ev);
    WinUsb_Free(winusb);
    CloseHandle(dev);

    if (!ok) {
        return 1;
    }
    Sleep(100);
    std::printf("已让设备重新配置，之后可用 --probe 验证应答是否恢复\n");
    return 0;
}

/* ======================= DT 日志通道 ======================= */

/*
 * DT（Diagnostic Tracking）是设备 printf 的输出管道：bulk IN，内容是裸文本。
 * 调试"CC 命令有没有被固件收到"时，一边跑它、一边在另一个进程发命令最直观。
 */
int runDtLog(const std::vector<InterfaceEntry> &list, int seconds)
{
    int idx = pickInterface(list, 3);
    if (idx < 0) {
        std::printf("没有找到 DT 接口（接口号 3）\n");
        return 1;
    }

    CcDevice dt;
    if (!openDevice(list[static_cast<size_t>(idx)], dt)) {
        return 1;
    }
    dt.iocp = CreateIoCompletionPort(dt.dev, nullptr, 0, 1);
    if (dt.iocp == nullptr) {
        std::printf("CreateIoCompletionPort 失败: %lu\n", static_cast<unsigned long>(GetLastError()));
        closeCc(dt);
        return 1;
    }

    const size_t readLen = dt.mpsIn != 0 ? dt.mpsIn : 512;
    constexpr int kDtPending = 4;
    std::vector<Slot> slots(kDtPending);
    size_t pending = 0;
    for (auto &s : slots) {
        s.buf.resize(readLen);
        if (postRead(dt, s)) {
            ++pending;
        }
    }

    std::printf("\n开始读 DT 日志 %d 秒（Ctrl+C 退出）...\n\n", seconds);

    LARGE_INTEGER qpf{}, t0{};
    QueryPerformanceFrequency(&qpf);
    QueryPerformanceCounter(&t0);
    std::fflush(stdout);

    while (true) {
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        if (static_cast<double>(now.QuadPart - t0.QuadPart) / static_cast<double>(qpf.QuadPart) >=
            static_cast<double>(seconds)) {
            break;
        }

        Completion c;
        if (!waitCompletion(dt.iocp, 200, c) || c.pov == nullptr) {
            continue;
        }
        if (pending > 0) {
            --pending;
        }
        if (c.err == ERROR_SUCCESS && c.bytes > 0) {
            Slot &s = *reinterpret_cast<Slot *>(c.pov);
            std::fwrite(s.buf.data(), 1, c.bytes, stdout);
            std::fflush(stdout);
        }
        if (!postRead(dt, *reinterpret_cast<Slot *>(c.pov))) {
            break;
        }
        ++pending;
    }

    CancelIoEx(dt.dev, nullptr);
    closeCc(dt);
    std::printf("\n\n[DT 读取结束]\n");
    return 0;
}

/* ======================= 连发诊断 ======================= */

/*
 * 只发不收地灌 N 条请求，然后看有没有数据回来。
 *
 * 用途：判断 CC 的 IN 方向是不是卡死了。固件里 repy 队列被 tx_in_flight 堵住时，
 * 灌满队列后 DT 日志会打印 "reply queue full" —— 看到它基本就说明
 * 设备侧有一笔 IN 传输永远没完成（典型原因：上一个上位机把接口关掉时，
 * 设备上那笔 IN 传输的数据没人取走，完成中断不会再来）。
 */
int runBurst(const Options &opt, CcDevice &cc)
{
    CcLink link(cc);

    /* 选不同的应答长度，用来看"单帧往返节奏"跟包长的关系 */
    std::vector<uint8_t> frame;
    const char *label = "";
    switch (opt.burstKind) {
    case 1: /* SYS_INFO -> 61B payload */
        frame = makeRequestFrame(kCmdSys, 0x02, {});
        label = "SYS_INFO(77B 帧)";
        break;
    case 2: { /* KC_GET 0..79 -> 320B payload */
        std::vector<uint8_t> range{0, 79, 0, 0};
        frame = makeRequestFrame(0x02, 0x00, range);
        label = "KC_GET(336B 帧)";
        break;
    }
    case 3: { /* TICK_GET 0..59 -> 480B payload，和 sensor 帧一样大 */
        std::vector<uint8_t> range{0, 59, 0, 0};
        frame = makeRequestFrame(0x02, 0x05, range);
        label = "TICK_GET(496B 帧)";
        break;
    }
    default:
        frame = makeRequestFrame(kCmdSys, kSysKeyCount, {});
        label = "KEYCOUNT(20B 帧)";
        break;
    }

    /*
     * reply 环只有 1548 字节，大帧一次最多排 3 条。所以大帧按 3 条一轮
     * 发/收，小帧一次性全发。只统计同一轮内连续读取的间隔，避免把
     * "下一轮重新发请求"的时间算进节奏里。
     */
    const int roundSize = (opt.burstKind >= 2) ? 3 : std::max(1, opt.burst);

    int sent = 0;
    int gotFrames = 0;
    LARGE_INTEGER qpf{};
    QueryPerformanceFrequency(&qpf);
    double sumGapUs = 0.0;
    int gapCount = 0;
    double minGapUs = 1e9;
    double maxGapUs = 0.0;

    while (sent < opt.burst && gotFrames < opt.burst) {
        int wroteThisRound = 0;
        for (int i = 0; i < roundSize && sent < opt.burst; ++i) {
            if (!link.writeFrame(frame)) {
                break;
            }
            ++sent;
            ++wroteThisRound;
        }
        if (wroteThisRound == 0) {
            break;
        }

        LONGLONG prev = 0;
        for (int i = 0; i < wroteThisRound; ++i) {
            std::vector<uint8_t> in;
            bool got = false;
            LONGLONG qpc = 0;
            if (!link.readFrame(in, got, 300, &qpc)) {
                break;
            }
            if (!got) {
                break;
            }
            ++gotFrames;
            if (gotFrames <= 3) {
                std::printf("  收到 %zu 字节:", in.size());
                for (size_t k = 0; k < in.size() && k < 24; ++k) {
                    std::printf(" %02X", in[k]);
                }
                std::printf("\n");
            }
            if (prev != 0) {
                const double gap =
                    static_cast<double>(qpc - prev) * 1e6 / static_cast<double>(qpf.QuadPart);
                sumGapUs += gap;
                minGapUs = std::min(minGapUs, gap);
                maxGapUs = std::max(maxGapUs, gap);
                ++gapCount;
            }
            prev = qpc;
        }
    }

    std::printf("共收到 %d 帧（本轮发出 %d 条 %s 请求）\n", gotFrames, sent, label);
    if (gapCount > 0) {
        std::printf("  小包间隔: min %.1f / avg %.1f / max %.1f us（目标 125.0）\n", minGapUs,
                    sumGapUs / static_cast<double>(gapCount), maxGapUs);
        std::printf("  => 单帧节奏约 %.0f us，%.1f 帧/秒\n", sumGapUs / static_cast<double>(gapCount),
                    1e6 / (sumGapUs / static_cast<double>(gapCount)));
    }
    return 0;
}

/* ======================= 重启恢复 ======================= */

/*
 * 让设备软重启一次（CC 0x00/0x03），等它重新枚举。
 *
 * 为什么需要：CC 的 IN 端点在设备侧有一笔"提交了但完成中断永远不会来"的
 * 传输时，固件的 tx_in_flight 会一直是 true，之后所有 reply 只能堆在队列里，
 * 上位机就再也收不到应答（DT 日志会打印 "reply queue full"）。
 * 这种状态下只有重新枚举（重启/插拔）才能恢复。
 */
int runReboot(const InterfaceEntry &entry, const Options &opt)
{
    CcDevice cc;
    if (!openCc(entry, cc, opt)) {
        std::printf("打开 CC 失败，无法发送重启命令\n");
        return 1;
    }

    {
        CcLink link(cc);
        std::vector<uint8_t> frame = makeRequestFrame(kCmdSys, 0x03, {}); /* SYS_REBOOT */
        for (int i = 0; i < 3; ++i) {
            (void)link.writeFrame(frame);
            Sleep(150);
        }
    }

    std::printf("已发送重启命令，等待设备重新枚举 ...\n");
    closeCc(cc);

    /* 先等它消失（固件在应答刷超时后才会真正重启，约 2s） */
    bool sawGone = false;
    for (int i = 0; i < 80; ++i) {
        Sleep(100);
        CcDevice probe;
        if (!openDevice(entry, probe)) {
            sawGone = true;
            break;
        }
        WinUsb_Free(probe.winusb);
        CloseHandle(probe.dev);
    }
    std::printf(sawGone ? "设备已断开，等待重新枚举 ...\n" : "没观察到断开，直接尝试重连 ...\n");

    /* 再等它回来 */
    for (int i = 0; i < 60; ++i) {
        Sleep(200);
        CcDevice fresh;
        if (!openDevice(entry, fresh)) {
            continue;
        }
        WinUsb_Free(fresh.winusb);
        CloseHandle(fresh.dev);
        std::printf("设备已恢复（%.1f 秒）\n", 0.2 * (i + 1));
        return 0;
    }

    std::printf("等待超时：请手动重新插拔设备\n");
    return 1;
}

/* ======================= 采集 ======================= */

int runBench(const Options &opt, CcDevice &cc, uint32_t keyCount)
{
    CcLink link(cc);
    link.setCheckCrc(opt.checkCrc);

    const size_t readLen = cc.mpsIn != 0 ? cc.mpsIn : 512;
    const size_t overhead = static_cast<size_t>(kRgHeader + kCcHeader);
    const size_t capPerFrame =
        (readLen > overhead + kSensorEntry) ? (readLen - overhead) / kSensorEntry : 0;
    const uint32_t framesPerSample =
        (keyCount == 0 || capPerFrame == 0)
            ? 1
            : static_cast<uint32_t>((keyCount + capPerFrame - 1) / capPerFrame);

    std::printf("\n按键数 %u，单帧最多 %zu 条记录，每样本 %u 帧\n", keyCount, capPerFrame,
                framesPerSample);
    if (keyCount == 0) {
        std::printf("  ※ 读不到按键数，按每样本 1 帧计算（速率结论仅供参考）\n");
    } else if (keyCount > capPerFrame) {
        std::printf("  ※ 键数超过单帧容量：一个样本拆成 %u 帧连续发送\n", framesPerSample);
    }

    /* 配置上报：先把频率设好再开，避免用旧频率刷一帧 */
    if (!opt.noCtrl) {
        std::printf("\n配置 sensor 上报: %d Hz, 格式 ty=%d\n", opt.freq, opt.dataTy);
        if (!link.setSensorFreq(static_cast<uint16_t>(opt.freq))) {
            std::printf("  设置频率失败，改用设备当前频率采集\n");
        }
        if (!link.setSensorReport(true, static_cast<uint8_t>(opt.dataTy))) {
            std::printf("  开启 sensor 上报失败\n");
            return 1;
        }
    }

    /* 采集阶段不设管道超时：等不到数据就等，退出靠最后的 CancelIoEx */
    ULONG noTimeout = 0;
    setPipePolicy(cc.winusb, cc.epIn, PIPE_TRANSFER_TIMEOUT, &noTimeout, sizeof(noTimeout), "IN 无超时");

    /* 预提交全部读请求 */
    std::vector<Slot> slots(static_cast<size_t>(opt.pending));
    size_t pendingCount = 0;
    for (size_t i = 0; i < slots.size(); ++i) {
        slots[i].buf.resize(readLen);
        if (postRead(cc, slots[i])) {
            ++pendingCount;
        }
    }
    if (pendingCount == 0) {
        std::printf("没有成功提交任何读请求\n");
        return 1;
    }
    std::printf("已预提交 %zu 个读请求（每个 %zu B）\n", pendingCount, readLen);

    FILE *csv = nullptr;
    if (!opt.csvPath.empty()) {
        csv = std::fopen(opt.csvPath.c_str(), "wb");
        if (csv != nullptr) {
            std::fprintf(csv, "idx,time_us,len,sensor,entries\n");
        } else {
            std::printf("无法写 CSV: %s\n", opt.csvPath.c_str());
        }
    }

    Stats st;
    st.perSecond.reserve(static_cast<size_t>(opt.seconds) + 2);
    st.gapsUs.reserve(1u << 20);

    LARGE_INTEGER qpf{};
    QueryPerformanceFrequency(&qpf);
    const double qpfD = static_cast<double>(qpf.QuadPart);
    auto secOf = [qpfD](LONGLONG ticks) { return static_cast<double>(ticks) / qpfD; };

    /* 进程 CPU 时间，用来判断主机侧有没有吃满一个核 */
    FILETIME csCreate{}, csExit{}, csKernel{}, csUser{};
    GetProcessTimes(GetCurrentProcess(), &csCreate, &csExit, &csKernel, &csUser);
    auto filetimeSec = [](const FILETIME &ft) {
        ULARGE_INTEGER u;
        u.LowPart = ft.dwLowDateTime;
        u.HighPart = ft.dwHighDateTime;
        return static_cast<double>(u.QuadPart) / 1e7;
    };
    const double cpuStart = filetimeSec(csKernel) + filetimeSec(csUser);

    if (opt.boost) {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    }

    std::printf("\n开始采集 %d 秒（前 %d ms 为预热，不计入统计）...\n\n", opt.seconds, opt.warmupMs);

    LARGE_INTEGER t0{};
    QueryPerformanceCounter(&t0);

    LONGLONG lastPacketQpc = 0;
    uint64_t packetIndex = 0;
    double warmupSec = static_cast<double>(opt.warmupMs) / 1000.0;
    int lastShownSecond = -1;
    bool stop = false;
    double firstStatSec = -1.0;

    /* 按 OVERLAPPED 地址反查采集用的 Slot；不是自己的完成包一律丢弃 */
    auto slotOf = [&slots](const OVERLAPPED *pov) -> Slot * {
        for (auto &s : slots) {
            if (&s.ov == pov) {
                return &s;
            }
        }
        return nullptr;
    };
    int strayCompletions = 0;

    while (!stop) {
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        double elapsed = secOf(now.QuadPart - t0.QuadPart);
        if (elapsed >= static_cast<double>(opt.seconds)) {
            break;
        }

        const double remainMs = (static_cast<double>(opt.seconds) - elapsed) * 1000.0;
        const DWORD waitMs = static_cast<DWORD>(std::max(1.0, std::min(remainMs, 1000.0)));

        Completion c;
        if (!waitCompletion(cc.iocp, waitMs, c)) {
            continue; /* 端口等待超时：回循环顶判断总时长 */
        }
        if (c.pov == nullptr) {
            continue;
        }

        Slot *slotPtr = slotOf(c.pov);
        if (slotPtr == nullptr) {
            ++strayCompletions;
            continue;
        }
        Slot &slot = *slotPtr;
        if (pendingCount > 0) {
            --pendingCount;
        }

        const double tSec = secOf(c.qpc - t0.QuadPart);

        if (c.err != ERROR_SUCCESS) {
            if (c.err == ERROR_SEM_TIMEOUT) {
                ++st.ioTimeouts;
            } else if (c.err == ERROR_OPERATION_ABORTED || c.err == ERROR_DEVICE_NOT_CONNECTED ||
                       c.err == ERROR_NO_SUCH_DEVICE) {
                stop = true;
            } else {
                std::printf("\n读完成错误: %lu (%s)\n", static_cast<unsigned long>(c.err),
                            winErrHint(c.err));
                stop = true;
            }
        } else if (c.bytes > 0) {
            const bool counting = tSec >= warmupSec;
            if (counting && firstStatSec < 0.0) {
                firstStatSec = tSec;
            }

            if (counting) {
                ++st.packets;
                st.bytes += c.bytes;

                if (lastPacketQpc != 0) {
                    recordGap(st, secOf(c.qpc - lastPacketQpc) * 1e6);
                }
                lastPacketQpc = c.qpc;

                /*
                 * 每秒桶按"统计窗口起点"对齐，而不是绝对时间：
                 * 否则开了预热（默认 200ms）之后，第一个桶只覆盖 0.2~1.0s，
                 * 打印出来会像"第一秒掉速"，实际只是这桶短了 200ms。
                 */
                const double statT = tSec - (firstStatSec > 0 ? firstStatSec : 0.0);
                const int secIdx = static_cast<int>(statT);
                if (secIdx >= 0) {
                    if (st.perSecond.size() <= static_cast<size_t>(secIdx)) {
                        st.perSecond.resize(static_cast<size_t>(secIdx) + 1);
                    }
                    Bucket &b = st.perSecond[static_cast<size_t>(secIdx)];
                    ++b.packets;
                    b.bytes += c.bytes;
                }

                FrameInfo f = parseFrame(slot.buf.data(), c.bytes, opt.checkCrc);
                size_t entries = 0;
                if (f.result == 0) {
                    ++st.badFrames;
                } else if (f.result == 2) {
                    ++st.badFrames;
                    ++st.crcErrors;
                } else if (f.isNotify && f.subcmd == kNotifySensor) {
                    ++st.sensorFrames;
                    entries = f.dataLen / kSensorEntry;
                    st.entriesTotal += entries;

                    /* ki 严格递增；否则说明条目撕裂或顺序错乱 */
                    bool okKi = true;
                    int prev = -1;
                    for (size_t i = 0; i < entries; ++i) {
                        int ki = f.data[i * kSensorEntry];
                        if (ki <= prev) {
                            okKi = false;
                            break;
                        }
                        prev = ki;
                    }
                    if (!okKi) {
                        ++st.kiGapFrames;
                    }
                    /* 单帧样本应正好等于按键数 */
                    if (framesPerSample == 1 && keyCount != 0 && entries != keyCount) {
                        ++st.entriesBad;
                    }
                } else {
                    ++st.otherFrames;
                }

                if (secIdx >= 0 && f.result == 1 && f.isNotify && f.subcmd == kNotifySensor) {
                    ++st.perSecond[static_cast<size_t>(secIdx)].sensor;
                }

                if (csv != nullptr) {
                    std::fprintf(csv, "%llu,%.3f,%lu,%d,%zu\n",
                                 static_cast<unsigned long long>(packetIndex),
                                 (tSec - (firstStatSec > 0 ? firstStatSec : 0.0)) * 1e6,
                                 static_cast<unsigned long>(c.bytes),
                                 (f.result == 1 && f.isNotify && f.subcmd == kNotifySensor) ? 1 : 0,
                                 entries);
                }
                ++packetIndex;

                /* 每秒打印一次上一整秒的完成量（桶已按统计窗口对齐） */
                if (secIdx != lastShownSecond) {
                    if (lastShownSecond >= 0 &&
                        st.perSecond.size() > static_cast<size_t>(lastShownSecond)) {
                        const Bucket &pb = st.perSecond[static_cast<size_t>(lastShownSecond)];
                        std::printf("  [%2ds] 包 %6llu  帧 %6llu  %7.1f 包/s\n", lastShownSecond + 1,
                                    static_cast<unsigned long long>(st.packets),
                                    static_cast<unsigned long long>(st.sensorFrames),
                                    static_cast<double>(pb.packets));
                    }
                    lastShownSecond = secIdx;
                }
            }
        } else {
            ++st.zeroLen;
        }

        /* 立刻补提交，保证端点始终有请求在排队；出错退出时不再补，交给末尾的排空 */
        if (!stop) {
            if (postRead(cc, slot)) {
                ++pendingCount;
            } else {
                std::printf("\n补提交失败: %lu (%s)\n", static_cast<unsigned long>(GetLastError()),
                            winErrHint(GetLastError()));
                stop = true;
            }
        }

        LARGE_INTEGER tAfter;
        QueryPerformanceCounter(&tAfter);
        st.handleSec += secOf(tAfter.QuadPart - c.qpc);
    }

    LARGE_INTEGER t1{};
    QueryPerformanceCounter(&t1);
    const double totalSec = secOf(t1.QuadPart - t0.QuadPart);

    if (csv != nullptr) {
        std::fclose(csv);
    }

    /*
     * 收尾顺序很关键，反了会把设备"挂死"：
     *
     * 设备把一帧挂到 IN 端点上等主机来取时，如果主机直接 CancelIoEx 取消读请求，
     * 那笔传输的完成中断就永远不会来，固件里 tx_in_flight 会一直是 true ——
     * 之后所有 reply / notify 都只能堆在队列里，上位机再也收不到任何东西，
     * 只能重启或插拔恢复（DT 日志表现为反复打印 "reply queue full"）。
     *
     * 所以：先关上报（设备不再产生新帧），继续把已挂在端点上的帧收完，
     * 直到连续 100ms 没有数据，确认设备侧没有在途传输了，再 CancelIoEx。
     */
    bool disableAcked = false;
    bool disableSent = false;
    if (!opt.noCtrl && !opt.keepOn) {
        std::vector<uint8_t> off = makeRequestFrame(
            kCmdCalib, kCalibSensorRpt, {0, static_cast<uint8_t>(opt.dataTy)});
        disableSent = link.writeFrame(off); /* 只发不单独等应答，应答会在下面的排空里出现 */
        std::printf("\n关闭 sensor 上报%s\n", disableSent ? "" : "（写失败）");
    }

    int quietMs = 0;
    const DWORD graceStart = GetTickCount();
    while (quietMs < 100 && GetTickCount() - graceStart < 3000) {
        Completion c;
        if (!waitCompletion(cc.iocp, 20, c)) {
            quietMs += 20;
            continue;
        }
        if (c.pov == nullptr) {
            quietMs += 20;
            continue;
        }

        quietMs = 0;
        Slot *slotPtr = slotOf(c.pov);
        if (slotPtr == nullptr) {
            ++strayCompletions;
            continue;
        }
        if (pendingCount > 0) {
            --pendingCount;
        }
        Slot &slot = *slotPtr;
        if (c.err == ERROR_SUCCESS && c.bytes > 0 && !disableAcked) {
            FrameInfo f = parseFrame(slot.buf.data(), c.bytes, false);
            if (f.result == 1 && f.cmd == kCmdCalib && f.subcmd == kCalibSensorRpt && f.dataLen >= 4) {
                disableAcked = (readLe32(f.data) == 0);
            }
        }
        if (!postRead(cc, slot)) {
            break;
        }
        ++pendingCount;
    }
    if (!opt.noCtrl && !opt.keepOn) {
        std::printf("上报已停止%s，端点已静默 %d ms\n", disableAcked ? "（状态 0）" : "", quietMs);
    }

    /* 设备侧此时没有在途传输，取消挂起的读不会再弄丢设备的数据 */
    CancelIoEx(cc.dev, nullptr);
    const DWORD drainStart = GetTickCount();
    while (pendingCount > 0 && GetTickCount() - drainStart < 2000) {
        Completion c;
        if (!waitCompletion(cc.iocp, 200, c)) {
            continue;
        }
        if (c.pov != nullptr && pendingCount > 0) {
            --pendingCount;
        }
    }

    /* 恢复控制用的管道超时，方便调用方继续发命令 */
    ULONG restore = kControlTimeoutMs;
    setPipePolicy(cc.winusb, cc.epIn, PIPE_TRANSFER_TIMEOUT, &restore, sizeof(restore), "IN 控制超时");

    /* ---------- 报告 ---------- */
    FILETIME ceCreate{}, ceExit{}, ceKernel{}, ceUser{};
    GetProcessTimes(GetCurrentProcess(), &ceCreate, &ceExit, &ceKernel, &ceUser);
    const double cpuEnd = filetimeSec(ceKernel) + filetimeSec(ceUser);
    const double cpuPct = totalSec > 0 ? (cpuEnd - cpuStart) / totalSec * 100.0 : 0.0;

    const double statSec = firstStatSec >= 0 ? (totalSec - firstStatSec) : 0.0;
    const double pps = statSec > 0 ? static_cast<double>(st.packets) / statSec : 0.0;
    const double sampleHz = statSec > 0 ? static_cast<double>(st.sensorFrames) / framesPerSample / statSec : 0.0;
    const double mbps = statSec > 0 ? static_cast<double>(st.bytes) / 1048576.0 / statSec : 0.0;
    const double avgGap = st.gapCount > 0 ? st.gapSum / static_cast<double>(st.gapCount) : 0.0;

    std::printf("\n==== 结果 ====\n");
    std::printf("  设备接口    : MI_%02u  IN=0x%02X(%s,MPS %u)  OUT=0x%02X\n",
                static_cast<unsigned>(cc.interfaceNumber), static_cast<unsigned>(cc.epIn),
                pipeTypeName(cc.typeIn), static_cast<unsigned>(cc.mpsIn),
                static_cast<unsigned>(cc.epOut));
    std::printf("  按键数      : %u（单帧容量 %zu 条 → 每样本 %u 帧）\n", keyCount, capPerFrame,
                framesPerSample);
    std::printf("  请求频率    : %d Hz\n", opt.freq);
    std::printf("  采集时长    : %.2f s（统计窗口 %.2f s）\n", totalSec, statSec);
    std::printf("  总取包      : %llu  (%.1f 包/s)\n", static_cast<unsigned long long>(st.packets), pps);
    std::printf("  sensor 帧   : %llu\n", static_cast<unsigned long long>(st.sensorFrames));
    std::printf("  其它帧      : %llu\n", static_cast<unsigned long long>(st.otherFrames));
    std::printf("  无效帧      : %llu（其中 CRC/长度错 %llu，空包 %llu，IO 超时 %llu）\n",
                static_cast<unsigned long long>(st.badFrames),
                static_cast<unsigned long long>(st.crcErrors),
                static_cast<unsigned long long>(st.zeroLen),
                static_cast<unsigned long long>(st.ioTimeouts));
    std::printf("  条目异常    : %llu 帧 ki 不连续，%llu 帧条数不符\n",
                static_cast<unsigned long long>(st.kiGapFrames),
                static_cast<unsigned long long>(st.entriesBad));
    std::printf("  总计条目    : %llu（平均 %.1f 条/帧）\n",
                static_cast<unsigned long long>(st.entriesTotal),
                st.sensorFrames > 0 ? static_cast<double>(st.entriesTotal) / static_cast<double>(st.sensorFrames) : 0.0);
    std::printf("  带宽        : %.2f MB/s（%.2f MB 总计）\n", mbps,
                static_cast<double>(st.bytes) / 1048576.0);
    std::printf("  样本速率    : %.1f Hz（目标 %d Hz，达成 %.1f%%）\n", sampleHz, opt.freq,
                opt.freq > 0 ? sampleHz / static_cast<double>(opt.freq) * 100.0 : 0.0);
    std::printf("  包间隔      : min %.1f / avg %.1f / max %.1f us（目标 125.0）\n",
                st.gapCount > 0 ? st.gapMin : 0.0, avgGap, st.gapMax);

    if (!st.gapsUs.empty()) {
        std::vector<double> sorted = st.gapsUs;
        std::sort(sorted.begin(), sorted.end());
        std::printf("  间隔分位    : p50 %.1f / p90 %.1f / p99 %.1f us\n", percentile(sorted, 0.50),
                    percentile(sorted, 0.90), percentile(sorted, 0.99));

        const double edges[] = {20.0, 60.0, 100.0, 140.0, 180.0, 300.0, 1000.0, 1e9};
        const char *labels[] = {"<20", "20-60", "60-100", "100-140", "140-180", "180-300", "300-1000", ">1000"};
        std::printf("  间隔分布    :");
        size_t idx = 0;
        for (size_t b = 0; b < sizeof(edges) / sizeof(edges[0]); ++b) {
            uint64_t n = 0;
            while (idx < sorted.size() && sorted[idx] <= edges[b]) {
                ++n;
                ++idx;
            }
            if (n > 0) {
                std::printf(" %s=%.1f%%", labels[b],
                            static_cast<double>(n) * 100.0 / static_cast<double>(sorted.size()));
            }
        }
        std::printf("\n");
    }
    std::printf("  突发性      : %.2f%% 的间隔 <20us，%.2f%% 的间隔 >300us\n",
                st.gapCount > 0 ? static_cast<double>(st.shortGaps) * 100.0 / static_cast<double>(st.gapCount) : 0.0,
                st.gapCount > 0 ? static_cast<double>(st.longGaps) * 100.0 / static_cast<double>(st.gapCount) : 0.0);
    std::printf("  主机开销    : %.2f us/包（用户态处理），进程 CPU %.1f%%\n",
                st.packets > 0 ? st.handleSec * 1e6 / static_cast<double>(st.packets) : 0.0, cpuPct);
    if (strayCompletions > 0) {
        std::printf("  陌生完成包  : %d 个（已丢弃，不参与统计）\n", strayCompletions);
    }

    if (!st.perSecond.empty() && statSec > 0) {
        std::printf("  每秒包装数  :");
        /*
         * 桶已按统计窗口对齐，第 i 个桶覆盖 [i, i+1) 秒；最后一个桶可能不满 1 秒，
         * 这里按各自实际时长折算成"包/s"，并跳过不满 0.3 秒的尾巴，
         * 避免把"桶短了"误读成"掉速"。
         */
        for (size_t i = 0; i < st.perSecond.size(); ++i) {
            const double dur = std::min(1.0, statSec - static_cast<double>(i));
            if (dur < 0.3) {
                break;
            }
            const double rate = static_cast<double>(st.perSecond[i].packets) / dur;
            std::printf(" %zu:%.0f", i + 1, rate);
        }
        std::printf("\n");
    }

    /* 理论带宽上限：HS 中断端点 bInterval=1 → 每 125us 一个包，每包最多 MPS 字节 */
    const double intervalUs = opt.freq > 0 ? 1e6 / static_cast<double>(opt.freq) : 0.0;
    if (cc.typeIn == UsbdPipeTypeInterrupt) {
        const double capBytes = static_cast<double>(readLen) * 8000.0 / 1048576.0;
        std::printf("  端点理论上限: %.2f MB/s（MPS %zu × 8000 包/s），当前用量 %.1f%%\n", capBytes, readLen,
                    capBytes > 0 ? mbps / capBytes * 100.0 : 0.0);
        const double frameB = static_cast<double>(readLen - 16);
        std::printf("  单帧占用    : %.0f/%zu B = %.0f%% 的包容量，8 kHz 需要 %.2f MB/s\n",
                    frameB, readLen, frameB * 100.0 / static_cast<double>(readLen),
                    frameB * 8000.0 / 1048576.0);
    }

    std::printf("\n结论: ");
    const double ratio = opt.freq > 0 ? sampleHz / static_cast<double>(opt.freq) : 0.0;
    const bool halfRate = (ratio > 0.42 && ratio < 0.60) && avgGap > intervalUs * 1.6;
    if (ratio >= 0.98) {
        std::printf("达到 %d Hz 目标（%.1f Hz），主机侧不是瓶颈。\n", opt.freq, sampleHz);
    } else if (halfRate) {
        std::printf("刚好一半（%.1f / %d Hz，间隔 %.0f us ≈ 2×%.0f us）：实际是每 2 个 ADC 帧才发出一帧。\n"
                    "  主机和端点都已排除：--pending 从 1 加到 64 结果不变；同一个 CC 端点上传\n"
                    "  496 B 的应答能稳定跑 8091 帧/s（--burst 30 --burst-kind 3 可复现）。\n"
                    "  也就是说 div=1 时上报链路（core 循环里的组包 + 编码 + 提交）每帧多出来的\n"
                    "  开销让单次迭代超过 125 us，每次错过下一帧 ADC，于是掉成 2 分频；\n"
                    "  div=2 时正好 4000 Hz（100%%）可以当对照。\n"
                    "  定位方法和优化选项见 README 第 5、6 节。\n",
                    sampleHz, opt.freq, avgGap, intervalUs);
    } else if (ratio >= 0.90) {
        std::printf("接近目标（%.1f / %d Hz），缺口约 %.1f%%，可试着关闭 --crc。\n", sampleHz, opt.freq,
                    (1.0 - ratio) * 100.0);
    } else if (ratio >= 0.20) {
        std::printf("明显不足（%.1f / %d Hz）。先看“间隔分布”：若 p50 正好是目标间隔的整数倍，\n"
                    "  说明设备按固定节拍降频发送（查固件 rpt_div / 上报节拍），而不是丢包。\n",
                    sampleHz, opt.freq);
    } else {
        std::printf("严重不足（%.1f / %d Hz）。先确认上报确实已开启（--probe 能看到按键数），\n"
                    "  且端点参数为中断 + MPS 512 + 间隔 1。\n",
                    sampleHz, opt.freq);
    }

    return 0;
}

}  // namespace

int main(int argc, char **argv)
{
    SetConsoleOutputCP(CP_UTF8);
    initCrcTables();

    Options opt;
    if (!parseArgs(argc, argv, opt)) {
        return 0;
    }
    gDebugIo = opt.debugIo != 0;

    if (opt.dumpFrames) {
        auto hex = [](const std::vector<uint8_t> &v) {
            std::string s;
            for (uint8_t b : v) {
                s += std::string(1, "0123456789abcdef"[b >> 4]) + "0123456789abcdef"[b & 0xF] + " ";
            }
            return s;
        };
        std::printf("keycount  : %s\n", hex(makeRequestFrame(kCmdSys, kSysKeyCount, {})).c_str());
        std::vector<uint8_t> freqPayload{0x40, 0x1F, 0, 0};
        std::printf("freq 8000 : %s\n", hex(makeRequestFrame(kCmdCalib, kCalibSensorFreq, freqPayload)).c_str());
        std::vector<uint8_t> onPayload{1, 1};
        std::printf("rpt on    : %s\n", hex(makeRequestFrame(kCmdCalib, kCalibSensorRpt, onPayload)).c_str());
        return 0;
    }

    std::vector<InterfaceEntry> list = enumerateInterfaces();
    if (opt.listOnly) {
        return 0;
    }
    if (opt.dtLogSec > 0) {
        return runDtLog(list, opt.dtLogSec);
    }

    const int idx = pickInterface(list, opt.interfaceNum);
    if (idx < 0) {
        std::printf("\n没有找到 CC 接口（接口号 %d）。可能原因：\n", opt.interfaceNum);
        std::printf("  1. 设备未连接或未枚举完成\n");
        std::printf("  2. CC 接口没有绑定 WinUSB 驱动（设备管理器里会是未知设备）\n");
        std::printf("  3. 固件里 HAL_USB_CC_WINUSB_ENABLE 为 0（此时是 HID 接口）\n");
        return 1;
    }

    std::printf("\n选中 [%d] MI=%d\n  %s\n", idx, list[static_cast<size_t>(idx)].mi,
                wideToUtf8(list[static_cast<size_t>(idx)].path.c_str()).c_str());

    if (opt.reboot) {
        return runReboot(list[static_cast<size_t>(idx)], opt);
    }
    if (opt.readTest) {
        return runReadTest(list[static_cast<size_t>(idx)]);
    }
    if (opt.reconfig) {
        return runReconfig(list[static_cast<size_t>(idx)]);
    }

    CcDevice cc;
    if (!openCc(list[static_cast<size_t>(idx)], cc, opt)) {
        std::printf("\n打开 CC 接口失败。\n");
        return 1;
    }

    uint32_t keyCount = 0;
    {
        CcLink probe(cc);
        probe.setCheckCrc(opt.checkCrc);
        keyCount = probe.queryKeyCount();
    }

    if (keyCount == 0) {
        /*
         * 读不到按键数最常见的原因不是"设备坏了"，而是上一次上位机在设备
         * 还挂着一笔 IN 传输时关闭/取消了读请求，固件的 tx_in_flight 卡在
         * true，之后所有应答都发不出来。重发一次 SET_CONFIGURATION 让设备
         * 重新初始化端点（固件会走 _tx_reset）即可恢复，不用插拔。
         */
        std::printf("  读不到按键数：尝试重发 SET_CONFIGURATION 恢复 CC 应答 ...\n");
        closeCc(cc);
        if (runReconfig(list[static_cast<size_t>(idx)]) == 0 &&
            openCc(list[static_cast<size_t>(idx)], cc, opt)) {
            CcLink retry(cc);
            retry.setCheckCrc(opt.checkCrc);
            keyCount = retry.queryKeyCount();
        }
    }

    if (keyCount != 0) {
        std::printf("  按键数: %u\n", keyCount);
    } else {
        std::printf("  按键数: 读取失败（设备可能需要插拔一次，或上报正忙）\n");
    }

    if (opt.probeOnly) {
        std::printf("\n--probe 结束，不采集。\n");
        closeCc(cc);
        return 0;
    }

    if (opt.burst > 0) {
        const int rc = runBurst(opt, cc);
        closeCc(cc);
        return rc;
    }

    const int rc = runBench(opt, cc, keyCount);
    closeCc(cc);
    return rc;
}
