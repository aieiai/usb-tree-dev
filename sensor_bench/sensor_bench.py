#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
sensor_bench.py —— CC sensor 上报吞吐基准（原生 WinUSB，纯标准库，免编译）

等价于同目录的 C++ 版 sensor_bench.exe，只用 ctypes 直接调 winusb.dll：

  * 按功能接口 GUID 枚举（不是复合设备父节点），所以 WinUsb_Initialize 不会报 8
  * IOCP + 预提交多个 ReadPipe，8 kHz 下不掉包
  * 自带 CC 命令：读按键数、设频率、开/关 sensor 上报
  * 收尾先关上报、等端点静默，最后才 CancelIoEx（顺序反了会把设备 tx_in_flight 挂死）
  * 速率 / 间隔分位 / 每秒桶 / 主机开销 统计

用法：
    python sensor_bench.py                     # 默认 8000 Hz 采集 10 秒
    python sensor_bench.py 20                  # 采集 20 秒（裸数字 = 秒数）
    python sensor_bench.py -f 4000 -t 10       # 请求 4000 Hz
    python sensor_bench.py --probe             # 只看枚举/描述符/按键数
    python sensor_bench.py --list              # 只列接口
    python sensor_bench.py --reconfig          # 发 SET_CONFIGURATION 恢复卡住的 CC 应答
    python sensor_bench.py --dt 10             # 只看设备 DT 日志

要求：Windows + 64 位 Python 3.8+；设备已按 MS OS 2.0 绑定 winusb.sys。
"""

import argparse
import ctypes
import gc
import struct
import sys
import time
from ctypes import wintypes as w

# ======================= Win32 / WinUSB 常量 =======================

GENERIC_READ = 0x80000000
GENERIC_WRITE = 0x40000000
FILE_SHARE_READ = 0x00000001
FILE_SHARE_WRITE = 0x00000002
OPEN_EXISTING = 3
FILE_FLAG_OVERLAPPED = 0x40000000
INVALID_HANDLE_VALUE = ctypes.c_void_p(-1).value

ERROR_INVALID_FUNCTION = 1
ERROR_ACCESS_DENIED = 5
ERROR_NOT_ENOUGH_MEMORY = 8
ERROR_SHARING_VIOLATION = 32
ERROR_IO_PENDING = 997
ERROR_SEM_TIMEOUT = 121
ERROR_OPERATION_ABORTED = 995
ERROR_DEVICE_NOT_CONNECTED = 1167
ERROR_NO_SUCH_DEVICE = 433

CM_GET_DEVICE_INTERFACE_LIST_PRESENT = 0
CR_SUCCESS = 0

# winusbio.h：WinUsb_Get/SetPipePolicy 的策略号
SHORT_PACKET_TERMINATE = 0x01
AUTO_CLEAR_STALL = 0x02
PIPE_TRANSFER_TIMEOUT = 0x03
RAW_IO = 0x07

DEVICE_SPEED = 0x01

USBD_PIPE_CONTROL = 0
USBD_PIPE_ISOCHRONOUS = 1
USBD_PIPE_BULK = 2
USBD_PIPE_INTERRUPT = 3

THREAD_PRIORITY_TIME_CRITICAL = 15

# Rot-Gen / Rot-CC 协议
RG_SOF = 0x52
RG_VER = 1
RG_OPT_REQUEST = 0x08
RG_HDR = 12
CC_HDR = 4
SENSOR_ENTRY = 6

CMD_SYS = 0x00
SYS_KEY_COUNT = 0x05
CMD_CALIB = 0x04
CALIB_RPT_SET = 0x04
CALIB_FREQ_SET = 0x05
CMD_NOTIFY = 0x05
NOTIFY_SENSOR = 0x01

CONTROL_TIMEOUT_MS = 500

# ======================= 接口 GUID =======================


class GUID(ctypes.Structure):
    _fields_ = [
        ("Data1", ctypes.c_uint32),
        ("Data2", ctypes.c_uint16),
        ("Data3", ctypes.c_uint16),
        ("Data4", ctypes.c_ubyte * 8),
    ]


def _guid(d1, d2, d3, b8):
    return GUID(d1, d2, d3, (ctypes.c_ubyte * 8)(*b8))


# 固件 hid_descriptor.h 的 HAL_USB_CC_GUID / HAL_USB_DT_GUID（MS OS 2.0 DeviceInterfaceGUIDs）
GUID_CC = _guid(0x1F3C7A21, 0x8B4E, 0x4D95,
                (0xA6, 0xC1, 0x2E, 0x7B, 0x9F, 0x4D, 0x5A, 0x38))
GUID_DT = _guid(0x6B1D7C3E, 0x4A2F, 0x4E8B,
                (0x9C, 0x5D, 0x1F, 0x0A, 0x2B, 0x3C, 0x4D, 0x5E))
# GUID_DEVINTERFACE_WINUSB
GUID_WINUSB = _guid(0xDEE824EF, 0x729B, 0x4A0E,
                    (0x9C, 0x14, 0xB7, 0x11, 0x7D, 0x33, 0xA8, 0x17))
# GUID_DEVINTERFACE_USB_DEVICE：只会拿到复合设备父节点，仅作参考
GUID_USB_DEV = _guid(0xA5DCBF10, 0x6530, 0x11D2,
                     (0x90, 0x1F, 0x00, 0xC0, 0x4F, 0xB9, 0x51, 0xED))

VID, PID = 0x7989, 0x0001

# ======================= 结构体 =======================


class USB_INTERFACE_DESCRIPTOR(ctypes.Structure):
    _fields_ = [
        ("bLength", ctypes.c_ubyte),
        ("bDescriptorType", ctypes.c_ubyte),
        ("bInterfaceNumber", ctypes.c_ubyte),
        ("bAlternateSetting", ctypes.c_ubyte),
        ("bNumEndpoints", ctypes.c_ubyte),
        ("bInterfaceClass", ctypes.c_ubyte),
        ("bInterfaceSubClass", ctypes.c_ubyte),
        ("bInterfaceProtocol", ctypes.c_ubyte),
        ("iInterface", ctypes.c_ubyte),
    ]


class WINUSB_PIPE_INFORMATION(ctypes.Structure):
    _fields_ = [
        ("PipeType", ctypes.c_int),
        ("PipeId", ctypes.c_ubyte),
        ("MaximumPacketSize", ctypes.c_ushort),
        ("Interval", ctypes.c_ubyte),
    ]


class OVERLAPPED(ctypes.Structure):
    _fields_ = [
        ("Internal", ctypes.c_size_t),
        ("InternalHigh", ctypes.c_size_t),
        ("Offset", w.DWORD),
        ("OffsetHigh", w.DWORD),
        ("hEvent", ctypes.c_void_p),
    ]


class WINUSB_SETUP_PACKET(ctypes.Structure):
    _pack_ = 1
    _fields_ = [
        ("RequestType", ctypes.c_ubyte),
        ("Request", ctypes.c_ubyte),
        ("Value", ctypes.c_ushort),
        ("Index", ctypes.c_ushort),
        ("Length", ctypes.c_ushort),
    ]


# ======================= DLL 绑定 =======================

kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
winusb = ctypes.WinDLL("winusb", use_last_error=True)
cfgmgr32 = ctypes.WinDLL("cfgmgr32", use_last_error=True)

cfgmgr32.CM_Get_Device_Interface_List_SizeW.argtypes = [
    ctypes.POINTER(ctypes.c_ulong), ctypes.POINTER(GUID), ctypes.c_wchar_p, ctypes.c_ulong]
cfgmgr32.CM_Get_Device_Interface_List_SizeW.restype = ctypes.c_ulong

cfgmgr32.CM_Get_Device_Interface_ListW.argtypes = [
    ctypes.POINTER(GUID), ctypes.c_wchar_p, ctypes.c_wchar_p, ctypes.c_ulong, ctypes.c_ulong]
cfgmgr32.CM_Get_Device_Interface_ListW.restype = ctypes.c_ulong

kernel32.CreateFileW.argtypes = [
    w.LPCWSTR, w.DWORD, w.DWORD, ctypes.c_void_p, w.DWORD, w.DWORD, ctypes.c_void_p]
kernel32.CreateFileW.restype = ctypes.c_void_p

kernel32.CreateIoCompletionPort.argtypes = [
    ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, w.DWORD]
kernel32.CreateIoCompletionPort.restype = ctypes.c_void_p

kernel32.GetQueuedCompletionStatus.argtypes = [
    ctypes.c_void_p, ctypes.POINTER(w.DWORD), ctypes.POINTER(ctypes.c_size_t),
    ctypes.POINTER(ctypes.POINTER(OVERLAPPED)), w.DWORD]
kernel32.GetQueuedCompletionStatus.restype = w.BOOL

kernel32.CancelIoEx.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
kernel32.CancelIoEx.restype = w.BOOL
kernel32.CloseHandle.argtypes = [ctypes.c_void_p]
kernel32.CloseHandle.restype = w.BOOL
kernel32.GetCurrentThread.argtypes = []
kernel32.GetCurrentThread.restype = ctypes.c_void_p
kernel32.SetThreadPriority.argtypes = [ctypes.c_void_p, ctypes.c_int]
kernel32.SetThreadPriority.restype = w.BOOL

winusb.WinUsb_Initialize.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_void_p)]
winusb.WinUsb_Initialize.restype = w.BOOL
winusb.WinUsb_Free.argtypes = [ctypes.c_void_p]
winusb.WinUsb_Free.restype = w.BOOL
winusb.WinUsb_QueryInterfaceSettings.argtypes = [
    ctypes.c_void_p, ctypes.c_ubyte, ctypes.POINTER(USB_INTERFACE_DESCRIPTOR)]
winusb.WinUsb_QueryInterfaceSettings.restype = w.BOOL
winusb.WinUsb_QueryPipe.argtypes = [
    ctypes.c_void_p, ctypes.c_ubyte, ctypes.c_ubyte, ctypes.POINTER(WINUSB_PIPE_INFORMATION)]
winusb.WinUsb_QueryPipe.restype = w.BOOL
winusb.WinUsb_QueryDeviceInformation.argtypes = [
    ctypes.c_void_p, w.DWORD, ctypes.POINTER(w.DWORD), ctypes.c_void_p]
winusb.WinUsb_QueryDeviceInformation.restype = w.BOOL
winusb.WinUsb_SetPipePolicy.argtypes = [
    ctypes.c_void_p, ctypes.c_ubyte, w.DWORD, w.DWORD, ctypes.c_void_p]
winusb.WinUsb_SetPipePolicy.restype = w.BOOL
winusb.WinUsb_ReadPipe.argtypes = [
    ctypes.c_void_p, ctypes.c_ubyte, ctypes.c_void_p, w.DWORD,
    ctypes.POINTER(w.DWORD), ctypes.POINTER(OVERLAPPED)]
winusb.WinUsb_ReadPipe.restype = w.BOOL
winusb.WinUsb_WritePipe.argtypes = [
    ctypes.c_void_p, ctypes.c_ubyte, ctypes.c_void_p, w.DWORD,
    ctypes.POINTER(w.DWORD), ctypes.POINTER(OVERLAPPED)]
winusb.WinUsb_WritePipe.restype = w.BOOL
winusb.WinUsb_ControlTransfer.argtypes = [
    ctypes.c_void_p, WINUSB_SETUP_PACKET, ctypes.c_void_p, w.DWORD,
    ctypes.POINTER(w.DWORD), ctypes.POINTER(OVERLAPPED)]
winusb.WinUsb_ControlTransfer.restype = w.BOOL
winusb.WinUsb_AbortPipe.argtypes = [ctypes.c_void_p, ctypes.c_ubyte]
winusb.WinUsb_AbortPipe.restype = w.BOOL
winusb.WinUsb_ResetPipe.argtypes = [ctypes.c_void_p, ctypes.c_ubyte]
winusb.WinUsb_ResetPipe.restype = w.BOOL


# ======================= CRC / 组帧 =======================

def _make_crc16_table():
    tab = []
    for i in range(256):
        crc = i << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) if (crc & 0x8000) else (crc << 1)
            crc &= 0xFFFF
        tab.append(crc)
    return tab


def _make_crc8_table():
    tab = []
    for i in range(256):
        crc = i
        for _ in range(8):
            crc = ((crc << 1) ^ 0x07) if (crc & 0x80) else (crc << 1)
            crc &= 0xFF
        tab.append(crc)
    return tab


CRC16_TAB = _make_crc16_table()
CRC8_TAB = _make_crc8_table()


def crc16(data, crc=0):
    tab = CRC16_TAB
    for b in data:
        crc = ((crc << 8) ^ tab[((crc >> 8) ^ b) & 0xFF]) & 0xFFFF
    return crc


def crc8(data):
    tab = CRC8_TAB
    crc = 0
    for b in data:
        crc = tab[(crc ^ b) & 0xFF]
    return crc


def make_request(cmd, subcmd, payload=b"", reserve=0):
    """组一条 Rot-Gen + Rot-CC 请求帧（与固件/网页实现一致）

    帧头：sof(1) ver(1) options(1) src(1) dst(1) payload_len(2) secret_key(2) crc8(1) crc16(2)
    """
    msg = struct.pack("<BBH", cmd, subcmd, reserve) + payload
    hdr = bytearray(struct.pack("<BBBBBHH", RG_SOF, RG_VER, RG_OPT_REQUEST, 0, 1,
                                len(msg), 0))          # 9 字节
    hdr.append(crc8(hdr[:9]))                          # -> 10 字节
    frame = hdr + bytearray(struct.pack("<H", 0)) + bytearray(msg)
    # CRC16 覆盖 0..9 与 payload
    crc = crc16(msg, crc16(bytes(frame[:10])))
    frame[10:12] = struct.pack("<H", crc)
    return bytes(frame)


def parse_frame(data, check_crc=False):
    """返回 (cmd, subcmd, is_notify, body)；格式/CRC 不对返回 None"""
    n = len(data)
    if n < RG_HDR + CC_HDR or data[0] != RG_SOF or data[1] != RG_VER:
        return None
    plen = data[5] | (data[6] << 8)
    if plen != n - RG_HDR or plen < CC_HDR:
        return None
    if check_crc:
        if crc8(data[:9]) != data[9]:
            return None
        crc = crc16(data[RG_HDR:RG_HDR + plen], crc16(data[:10]))
        if crc != (data[10] | (data[11] << 8)):
            return None
    cmd = data[RG_HDR]
    sub = data[RG_HDR + 1]
    return cmd, sub, (cmd == CMD_NOTIFY), data[RG_HDR + CC_HDR:RG_HDR + plen]


# ======================= 接口枚举 =======================

class Interface:
    __slots__ = ("path", "mi", "guid_name", "vid_pid")

    def __init__(self, path, mi, guid_name, vid_pid):
        self.path = path
        self.mi = mi
        self.guid_name = guid_name
        self.vid_pid = vid_pid


def _mi_of(path):
    low = path.lower()
    pos = low.find("&mi_")
    if pos < 0:
        return -1
    try:
        return int(low[pos + 4:pos + 6], 16)
    except ValueError:
        return -1


def enum_interfaces(verbose=True):
    out = []
    seen = set()
    if verbose:
        print("接口枚举:")
    for guid, name in ((GUID_CC, "CC 自定义GUID"), (GUID_DT, "DT 自定义GUID"),
                       (GUID_WINUSB, "WinUSB 通用GUID"), (GUID_USB_DEV, "USB 设备GUID(父)")):
        size = ctypes.c_ulong(0)
        cr = cfgmgr32.CM_Get_Device_Interface_List_SizeW(
            ctypes.byref(size), ctypes.byref(guid), None, CM_GET_DEVICE_INTERFACE_LIST_PRESENT)
        if cr != CR_SUCCESS or size.value == 0:
            if verbose:
                print("  [枚举] %-18s : 无条目 (cr=%d)" % (name, cr))
            continue

        buf = ctypes.create_unicode_buffer(size.value)
        cr = cfgmgr32.CM_Get_Device_Interface_ListW(
            ctypes.byref(guid), None, buf, size.value, CM_GET_DEVICE_INTERFACE_LIST_PRESENT)
        if cr != CR_SUCCESS:
            if verbose:
                print("  [枚举] %-18s : 读取失败 (cr=%d)" % (name, cr))
            continue

        added = 0
        raw = ctypes.wstring_at(ctypes.addressof(buf), size.value)
        for part in raw.split("\0"):
            if not part:
                continue
            key = part.lower()
            if key in seen:
                continue
            seen.add(key)
            vid_pid = ("vid_%04x&pid_%04x" % (VID, PID)) in key
            out.append(Interface(part, _mi_of(part), name, vid_pid))
            added += 1
        if verbose:
            print("  [枚举] %-18s : %d 条" % (name, added))

    if verbose:
        print()
        for i, e in enumerate(out):
            print("  [%d] %-3s MI=%-2d %-14s %s" % (
                i, "*" if e.vid_pid else "-", e.mi, e.guid_name, e.path))
        print("      (* 表示 VID/PID = %04X:%04X；MI=-1 是复合设备父节点，不能 WinUsb_Initialize)"
              % (VID, PID))
    return out


def pick_interface(items, want_mi):
    best, best_score = None, 0
    for e in items:
        if e.vid_pid and e.mi == want_mi:
            score = 3
        elif e.mi == want_mi:
            score = 2
        elif e.vid_pid and e.mi >= 0:
            score = 1
        else:
            score = 0
        if score > best_score:
            best, best_score = e, score
    return best


# ======================= 错误提示 =======================

_ERR_HINT = {
    ERROR_INVALID_FUNCTION: "读请求长度不合法（必须 ≥ 端点 MPS）",
    ERROR_ACCESS_DENIED: "接口被占用（浏览器/另一个上位机还开着）",
    ERROR_NOT_ENOUGH_MEMORY: "这个 PDO 不归 WinUSB 管：多半打开到了复合设备父节点",
    ERROR_SHARING_VIOLATION: "接口被独占打开",
    ERROR_SEM_TIMEOUT: "传输超时（sensor 上报可能没开）",
    ERROR_OPERATION_ABORTED: "传输被取消",
    ERROR_DEVICE_NOT_CONNECTED: "设备已断开",
    ERROR_NO_SUCH_DEVICE: "设备已断开",
}


def _hint(err):
    return _ERR_HINT.get(err, "")


# ======================= 设备 =======================

SPEED_NAME = {1: "Low Speed", 2: "Full Speed (12Mbps)", 3: "High Speed (480Mbps)",
              4: "Super Speed"}
PIPE_NAME = {USBD_PIPE_CONTROL: "控制", USBD_PIPE_ISOCHRONOUS: "等时",
             USBD_PIPE_BULK: "批量", USBD_PIPE_INTERRUPT: "中断"}


class CcDevice:
    """CC 接口的 WinUSB 句柄 + IOCP + 端点信息"""

    def __init__(self, path):
        self.path = path
        self.h = None
        self.iface = None
        self.port = None
        self.ep_in = 0
        self.ep_out = 0
        self.mps_in = 0
        self.mps_out = 0
        self.type_in = 0
        self.type_out = 0
        self.speed = 0
        self.number = 0xFF
        # 控制阶段的 OVERLAPPED 必须是长生命周期成员：完成包可能晚到，
        # 若放在临时对象里，后面按地址反查就会野指针
        self._wov = OVERLAPPED()
        self._rov = OVERLAPPED()
        self._wov_addr = ctypes.addressof(self._wov)
        self._rov_addr = ctypes.addressof(self._rov)
        self._rov_buf = None
        self.stray = 0

    # ---------- 打开 / 关闭 ----------

    def open(self):
        h = kernel32.CreateFileW(self.path, GENERIC_READ | GENERIC_WRITE,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE, None,
                                 OPEN_EXISTING, FILE_FLAG_OVERLAPPED, None)
        if not h or h == INVALID_HANDLE_VALUE:
            err = ctypes.get_last_error()
            print("  CreateFile 失败: %d (%s)" % (err, _hint(err)))
            return False
        self.h = h

        iface = ctypes.c_void_p()
        if not winusb.WinUsb_Initialize(h, ctypes.byref(iface)):
            err = ctypes.get_last_error()
            print("  WinUsb_Initialize 失败: %d (%s)" % (err, _hint(err)))
            kernel32.CloseHandle(h)
            self.h = None
            return False
        self.iface = iface

        desc = USB_INTERFACE_DESCRIPTOR()
        if not winusb.WinUsb_QueryInterfaceSettings(self.iface, 0, ctypes.byref(desc)):
            print("  WinUsb_QueryInterfaceSettings 失败: %d" % ctypes.get_last_error())
            self.close()
            return False

        self.number = desc.bInterfaceNumber
        print("  接口号=%d  类=%02X/%02X/%02X  端点数=%d" % (
            desc.bInterfaceNumber, desc.bInterfaceClass, desc.bInterfaceSubClass,
            desc.bInterfaceProtocol, desc.bNumEndpoints))

        for i in range(desc.bNumEndpoints):
            pi = WINUSB_PIPE_INFORMATION()
            if not winusb.WinUsb_QueryPipe(self.iface, 0, i, ctypes.byref(pi)):
                continue
            is_in = (pi.PipeId & 0x80) != 0
            print("    端点 0x%02X %-3s %-4s MPS=%d 间隔=%d" % (
                pi.PipeId, "IN" if is_in else "OUT", PIPE_NAME.get(pi.PipeType, "?"),
                pi.MaximumPacketSize, pi.Interval))
            if is_in:
                if self.ep_in == 0 or pi.PipeType == USBD_PIPE_INTERRUPT:
                    self.ep_in = pi.PipeId
                    self.mps_in = pi.MaximumPacketSize
                    self.type_in = pi.PipeType
            elif self.ep_out == 0:
                self.ep_out = pi.PipeId
                self.mps_out = pi.MaximumPacketSize
                self.type_out = pi.PipeType

        if self.ep_in == 0:
            print("  该接口没有 IN 端点")
            self.close()
            return False

        speed = w.DWORD(0)
        length = w.DWORD(4)
        if winusb.WinUsb_QueryDeviceInformation(self.iface, DEVICE_SPEED,
                                                ctypes.byref(length),
                                                ctypes.addressof(speed)):
            self.speed = speed.value
        print("  设备速度: %s" % SPEED_NAME.get(self.speed, "未知"))

        self.port = kernel32.CreateIoCompletionPort(h, None, 0, 1)
        if not self.port:
            print("  CreateIoCompletionPort 失败: %d" % ctypes.get_last_error())
            self.close()
            return False

        # 控制阶段：管道超时 500ms；短包即结束传输
        self._set_policy(self.ep_in, PIPE_TRANSFER_TIMEOUT, w.DWORD(CONTROL_TIMEOUT_MS))
        self._set_policy(self.ep_out, PIPE_TRANSFER_TIMEOUT, w.DWORD(CONTROL_TIMEOUT_MS))
        self._set_policy(self.ep_in, RAW_IO, ctypes.c_ubyte(1))
        self._set_policy(self.ep_out, SHORT_PACKET_TERMINATE, ctypes.c_ubyte(1))
        return True

    def close(self):
        if self.iface:
            winusb.WinUsb_Free(self.iface)
            self.iface = None
        if self.h:
            kernel32.CancelIoEx(self.h, None)
            kernel32.CloseHandle(self.h)
            self.h = None
        if self.port:
            kernel32.CloseHandle(self.port)
            self.port = None

    def _set_policy(self, pipe, policy, value):
        if not winusb.WinUsb_SetPipePolicy(self.iface, pipe, policy,
                                           ctypes.sizeof(value),
                                           ctypes.addressof(value)):
            print("  警告: 设置管道策略 0x%02X 失败: %d" % (policy, ctypes.get_last_error()))
            return False
        return True

    def set_in_timeout(self, ms):
        self._set_policy(self.ep_in, PIPE_TRANSFER_TIMEOUT, w.DWORD(ms))

    def reset_in_pipe(self):
        winusb.WinUsb_AbortPipe(self.iface, self.ep_in)
        if winusb.WinUsb_ResetPipe(self.iface, self.ep_in):
            print("  已复位 IN 管道 0x%02X" % self.ep_in)
        else:
            print("  IN 管道复位失败: %d" % ctypes.get_last_error())

    # ---------- 单笔 IO（控制阶段用） ----------

    def _wait_own(self, ov_addr, timeout_ms):
        """等指定 OVERLAPPED 的完成包；顺手丢掉别人的完成包"""
        got_b = w.DWORD(0)
        got_key = ctypes.c_size_t(0)
        pov = ctypes.POINTER(OVERLAPPED)()
        deadline = time.monotonic() + timeout_ms / 1000.0
        while True:
            left = int((deadline - time.monotonic()) * 1000)
            if left <= 0:
                return None
            ok = kernel32.GetQueuedCompletionStatus(
                self.port, ctypes.byref(got_b), ctypes.byref(got_key),
                ctypes.byref(pov), left)
            if not pov:
                return None
            addr = ctypes.addressof(pov.contents)
            if addr == ov_addr:
                err = 0 if ok else ctypes.get_last_error()
                return got_b.value, err
            self.stray += 1

    def write_frame(self, frame, timeout_ms=CONTROL_TIMEOUT_MS + 500):
        ctypes.memset(ctypes.byref(self._wov), 0, ctypes.sizeof(OVERLAPPED))
        payload = ctypes.create_string_buffer(frame, len(frame))
        tr = w.DWORD(0)
        ok = winusb.WinUsb_WritePipe(self.iface, self.ep_out,
                                     ctypes.addressof(payload), len(frame),
                                     ctypes.byref(tr), ctypes.byref(self._wov))
        if not ok and ctypes.get_last_error() != ERROR_IO_PENDING:
            print("  写请求提交失败: %d" % ctypes.get_last_error())
            return False
        res = self._wait_own(self._wov_addr, timeout_ms)
        if res is None:
            print("  写请求超时")
            return False
        if res[1] != 0:
            print("  写完成错误: %d (%s)" % (res[1], _hint(res[1])))
            return False
        return True

    def read_frame(self, timeout_ms=CONTROL_TIMEOUT_MS + 1000):
        """读一帧；None 表示这次没有数据。缓冲区必须留存到完成之后。"""
        ctypes.memset(ctypes.byref(self._rov), 0, ctypes.sizeof(OVERLAPPED))
        size = self.mps_in or 512
        if self._rov_buf is None or ctypes.sizeof(self._rov_buf) != size:
            self._rov_buf = ctypes.create_string_buffer(size)
        tr = w.DWORD(0)
        ok = winusb.WinUsb_ReadPipe(self.iface, self.ep_in,
                                    ctypes.addressof(self._rov_buf), size,
                                    ctypes.byref(tr), ctypes.byref(self._rov))
        if not ok and ctypes.get_last_error() != ERROR_IO_PENDING:
            return None
        res = self._wait_own(self._rov_addr, timeout_ms)
        if res is None:
            # 超时：撤销这笔读，免得它抢走下一次请求的应答
            kernel32.CancelIoEx(self.h, ctypes.byref(self._rov))
            self._wait_own(self._rov_addr, 1000)
            return None
        n, err = res
        if err in (ERROR_SEM_TIMEOUT, ERROR_OPERATION_ABORTED):
            return None
        if err != 0:
            return None
        if n == 0:
            return None
        return ctypes.string_at(ctypes.addressof(self._rov_buf), n)

    # ---------- CC 请求 ----------

    def request(self, cmd, subcmd, payload=b"", timeout=1.0, retries=5, check_crc=False):
        frame = make_request(cmd, subcmd, payload)
        for attempt in range(1, retries + 1):
            if not self.write_frame(frame):
                continue
            deadline = time.monotonic() + timeout
            while time.monotonic() < deadline:
                data = self.read_frame()
                if not data:
                    continue
                info = parse_frame(data, check_crc)
                if info is None:
                    continue
                rcmd, rsub, is_notify, body = info
                if is_notify or rcmd != cmd or rsub != subcmd:
                    continue
                return body
            if attempt < retries:
                print("    请求 cmd=0x%02X/0x%02X 超时，重试 %d/%d"
                      % (cmd, subcmd, attempt + 1, retries))
        return None

    def query_key_count(self):
        body = self.request(CMD_SYS, SYS_KEY_COUNT, b"", timeout=0.8)
        if body is None or len(body) < 4:
            return 0
        return struct.unpack_from("<I", body)[0]

    def set_freq(self, hz):
        body = self.request(CMD_CALIB, CALIB_FREQ_SET, struct.pack("<HH", hz, 0), timeout=1.5)
        if body is None:
            print("  设置频率无应答")
            return False
        if len(body) < 4:
            return False
        status = struct.unpack_from("<I", body)[0]
        if status != 0:
            print("  设置频率失败: 状态 0x%08X" % status)
            return False
        return True

    def set_report(self, enable, ty):
        body = self.request(CMD_CALIB, CALIB_RPT_SET,
                            struct.pack("<BB", 1 if enable else 0, ty), timeout=2.0)
        if body is None:
            print("  %s sensor 上报无应答" % ("开启" if enable else "关闭"))
            return False
        if len(body) < 4:
            return False
        status = struct.unpack_from("<I", body)[0]
        if status != 0:
            print("  %s sensor 上报失败: 状态 0x%08X" % (
                "开启" if enable else "关闭", status))
            return False
        return True


# ======================= 采集 =======================


def run_bench(dev, args, key_count):
    read_len = dev.mps_in or 512
    overhead = RG_HDR + CC_HDR
    cap = (read_len - overhead) // SENSOR_ENTRY if read_len > overhead + SENSOR_ENTRY else 0
    per_sample = 1 if (key_count == 0 or cap == 0) else (key_count + cap - 1) // cap

    print("\n按键数 %d，单帧最多 %d 条记录，每样本 %d 帧" % (key_count, cap, per_sample))
    if key_count == 0:
        print("  ※ 读不到按键数，按每样本 1 帧计算（速率结论仅供参考）")
    elif key_count > cap:
        print("  ※ 键数超过单帧容量：一个样本拆成 %d 帧连续发送" % per_sample)

    if not args.no_ctrl:
        print("\n配置 sensor 上报: %d Hz, 格式 ty=%d" % (args.freq, args.ty))
        if not dev.set_freq(args.freq):
            print("  设置频率失败，改用设备当前频率采集")
        if not dev.set_report(True, args.ty):
            print("  开启 sensor 上报失败")
            return 1

    # 采集阶段不设管道超时：等不到就等，退出靠最后的 CancelIoEx
    dev.set_in_timeout(0)

    slots = []
    addr_map = {}
    for i in range(args.pending):
        buf = ctypes.create_string_buffer(read_len)
        ov = OVERLAPPED()
        addr_map[ctypes.addressof(ov)] = i
        slots.append({
            "buf": buf,                                # 必须留引用：内核会写到这块内存
            "ptr": ctypes.addressof(buf),
            "ov": ov,                                  # 同理，OVERLAPPED 也不能被 GC 收走
            "ovref": ctypes.byref(ov),
            "tr": w.DWORD(0),
        })

    def post(i):
        s = slots[i]
        ctypes.memset(s["ovref"], 0, ctypes.sizeof(OVERLAPPED))
        ok = winusb.WinUsb_ReadPipe(dev.iface, dev.ep_in, s["ptr"], read_len,
                                    ctypes.byref(s["tr"]), s["ovref"])
        if ok:
            return True
        return ctypes.get_last_error() == ERROR_IO_PENDING

    pending = 0
    for i in range(len(slots)):
        if post(i):
            pending += 1
    if pending == 0:
        print("没有成功提交任何读请求")
        return 1
    print("已预提交 %d 个读请求（每个 %d B）" % (pending, read_len))

    csv = None
    if args.csv:
        try:
            csv = open(args.csv, "w", encoding="utf-8")
            csv.write("idx,time_us,len,sensor,entries\n")
        except OSError as exc:
            print("无法写 CSV: %s" % exc)
            csv = None

    # ---- 统计量（全用局部变量，循环里别碰属性） ----
    packets = 0
    nbytes = 0
    sensor_frames = 0
    other_frames = 0
    bad_frames = 0
    crc_errors = 0
    zero_len = 0
    io_timeouts = 0
    entries_total = 0
    entries_bad = 0
    ki_bad = 0
    gaps = []
    gap_min = 1e18
    gap_max = 0.0
    gap_sum = 0.0
    short_gaps = 0
    long_gaps = 0
    per_second = []
    handle_sec = 0.0
    packet_index = 0

    expected_ki = bytes(range(256))
    interval_us = 1e6 / args.freq if args.freq else 0.0
    check_ki = (per_sample == 1) and key_count > 0

    got_b = w.DWORD(0)
    got_key = ctypes.c_size_t(0)
    pov = ctypes.POINTER(OVERLAPPED)()
    byref_b = ctypes.byref(got_b)
    byref_key = ctypes.byref(got_key)
    byref_pov = ctypes.byref(pov)
    gqcs = kernel32.GetQueuedCompletionStatus
    addressof = ctypes.addressof
    perf = time.perf_counter
    string_at = ctypes.string_at

    if args.boost:
        try:
            kernel32.SetThreadPriority(kernel32.GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL)
        except Exception:
            pass

    print("\n开始采集 %d 秒（前 %d ms 为预热，不计入统计）...\n"
          % (args.time, args.warmup))

    t0 = perf()
    # 采集期间关掉循环垃圾回收：8 kHz 下每包只有 125 us，
    # 一次 gen-2 GC 就是几毫秒，会把这段时间里的包全丢掉。
    gc.disable()
    warmup = args.warmup / 1000.0
    last_packet_t = 0.0
    first_stat = -1.0
    last_shown = -1
    total = float(args.time)

    while True:
        elapsed = perf() - t0
        if elapsed >= total:
            break
        wait_ms = int((total - elapsed) * 1000)
        if wait_ms < 1:
            wait_ms = 1
        elif wait_ms > 1000:
            wait_ms = 1000

        ok = gqcs(dev.port, byref_b, byref_key, byref_pov, wait_ms)
        t_got = perf()
        if not pov:
            continue
        idx = addr_map.get(addressof(pov.contents))
        if idx is None:
            dev.stray += 1
            continue
        if pending:
            pending -= 1

        n = got_b.value
        err = 0 if ok else ctypes.get_last_error()

        if err != 0:
            if err == ERROR_SEM_TIMEOUT:
                io_timeouts += 1
                data = b""
            elif err in (ERROR_OPERATION_ABORTED, ERROR_DEVICE_NOT_CONNECTED,
                         ERROR_NO_SUCH_DEVICE):
                break
            else:
                print("\n读完成错误: %d (%s)" % (err, _hint(err)))
                break
        else:
            data = string_at(slots[idx]["ptr"], n) if n else b""

        # 先补提交再做解析：解析期间端点不会空着
        if not post(idx):
            print("\n补提交失败: %d" % ctypes.get_last_error())
            break
        pending += 1

        if n == 0:
            zero_len += 1
            continue

        if t_got - t0 >= warmup:
            stat_abs = t_got - t0
            if first_stat < 0.0:
                first_stat = stat_abs
            packets += 1
            nbytes += n

            if last_packet_t:
                gap = (t_got - last_packet_t) * 1e6
                gap_sum += gap
                if gap < gap_min:
                    gap_min = gap
                if gap > gap_max:
                    gap_max = gap
                gaps.append(gap)
                if gap < 20.0:
                    short_gaps += 1
                if gap > 300.0:
                    long_gaps += 1
            last_packet_t = t_got

            stat_t = stat_abs - first_stat
            sec = int(stat_t)
            if sec >= len(per_second):
                per_second.extend([0] * (sec + 1 - len(per_second)))
            per_second[sec] += 1

            info = parse_frame(data, args.crc)
            entries = 0
            is_sensor = False
            if info is None:
                bad_frames += 1
                if args.crc:
                    crc_errors += 1
            else:
                _rcmd, rsub, is_notify, body = info
                if is_notify and rsub == NOTIFY_SENSOR:
                    is_sensor = True
                    sensor_frames += 1
                    entries = len(body) // SENSOR_ENTRY
                    entries_total += entries
                    if check_ki and data[overhead:overhead + entries * SENSOR_ENTRY:SENSOR_ENTRY] \
                            != expected_ki[:entries]:
                        ki_bad += 1
                    if per_sample == 1 and key_count and entries != key_count:
                        entries_bad += 1
                else:
                    other_frames += 1

            if csv is not None:
                csv.write("%d,%.3f,%d,%d,%d\n"
                          % (packet_index, stat_t * 1e6, n, 1 if is_sensor else 0, entries))
            packet_index += 1

            if sec != last_shown:
                if 0 <= last_shown < len(per_second):
                    print("  [%2ds] 包 %6d  帧 %6d  %7.1f 包/s"
                          % (last_shown + 1, packets, sensor_frames, per_second[last_shown]))
                last_shown = sec

        handle_sec += perf() - t_got

    total_sec = perf() - t0
    gc.enable()

    if csv is not None:
        csv.close()

    # ---- 收尾：先关上报 → 收到端点静默 → 最后才 CancelIoEx ----
    # 顺序反了会把设备挂死：设备还挂着一笔 IN 传输时取消读，那笔的完成中断
    # 永远不会来，固件 tx_in_flight 一直是 true，之后所有应答都发不出去。
    if not args.no_ctrl and not args.keep:
        if dev.write_frame(make_request(CMD_CALIB, CALIB_RPT_SET,
                                        struct.pack("<BB", 0, args.ty))):
            print("\n关闭 sensor 上报")
        else:
            print("\n关闭 sensor 上报（写失败）")

    quiet_ms = 0
    grace = perf()
    while quiet_ms < 100 and perf() - grace < 3.0:
        gqcs(dev.port, byref_b, byref_key, byref_pov, 20)
        if not pov:
            quiet_ms += 20
            continue
        quiet_ms = 0
        idx = addr_map.get(addressof(pov.contents))
        if idx is None:
            continue
        if pending:
            pending -= 1
        if not post(idx):
            break
        pending += 1
    if not args.no_ctrl and not args.keep:
        print("上报已停止，端点已静默 %d ms" % quiet_ms)

    kernel32.CancelIoEx(dev.h, None)
    drain_end = perf() + 2.0
    while pending > 0 and perf() < drain_end:
        gqcs(dev.port, byref_b, byref_key, byref_pov, 200)
        if pov and pending:
            pending -= 1

    dev.set_in_timeout(CONTROL_TIMEOUT_MS)

    # ---- 报告 ----
    stat_sec = total_sec - first_stat if first_stat >= 0 else 0.0
    sample_hz = sensor_frames / per_sample / stat_sec if stat_sec > 0 else 0.0
    mbps = nbytes / 1048576.0 / stat_sec if stat_sec > 0 else 0.0
    avg_gap = gap_sum / len(gaps) if gaps else 0.0
    busy_pct = (handle_sec / total_sec * 100.0) if total_sec > 0 else 0.0
    frame_b = read_len - overhead

    print("\n==== 结果 ====")
    print("  设备接口    : MI_%02d  IN=0x%02X(%s,MPS %d)  OUT=0x%02X" % (
        dev.number, dev.ep_in, PIPE_NAME.get(dev.type_in, "?"), dev.mps_in, dev.ep_out))
    print("  按键数      : %d（单帧容量 %d 条 → 每样本 %d 帧）" % (key_count, cap, per_sample))
    print("  请求频率    : %d Hz" % args.freq)
    print("  采集时长    : %.2f s（统计窗口 %.2f s）" % (total_sec, stat_sec))
    print("  总取包      : %d  (%.1f 包/s)" % (packets, packets / stat_sec if stat_sec else 0.0))
    print("  sensor 帧   : %d" % sensor_frames)
    print("  其它帧      : %d" % other_frames)
    print("  无效帧      : %d（CRC/长度错 %d，空包 %d，IO 超时 %d）"
          % (bad_frames, crc_errors, zero_len, io_timeouts))
    print("  条目异常    : %d 帧 ki 不连续，%d 帧条数不符" % (ki_bad, entries_bad))
    print("  总计条目    : %d（平均 %.1f 条/帧）"
          % (entries_total, entries_total / sensor_frames if sensor_frames else 0.0))
    print("  带宽        : %.2f MB/s（%.2f MB 总计）" % (mbps, nbytes / 1048576.0))
    print("  样本速率    : %.1f Hz（目标 %d Hz，达成 %.1f%%）"
          % (sample_hz, args.freq, sample_hz / args.freq * 100.0 if args.freq else 0.0))
    print("  包间隔      : min %.1f / avg %.1f / max %.1f us（目标 %.1f）"
          % (gap_min if gaps else 0.0, avg_gap, gap_max, interval_us))

    if gaps:
        s = sorted(gaps)

        def pct(q):
            i = int(q * (len(s) - 1) + 0.5)
            return s[min(i, len(s) - 1)]

        print("  间隔分位    : p50 %.1f / p90 %.1f / p99 %.1f us"
              % (pct(0.50), pct(0.90), pct(0.99)))

        edges = (20.0, 60.0, 100.0, 140.0, 180.0, 300.0, 1000.0, 1e18)
        labels = ("<20", "20-60", "60-100", "100-140", "140-180", "180-300",
                  "300-1000", ">1000")
        line = "  间隔分布    :"
        k = 0
        for edge, label in zip(edges, labels):
            cnt = 0
            while k < len(s) and s[k] <= edge:
                cnt += 1
                k += 1
            if cnt:
                line += " %s=%.1f%%" % (label, cnt * 100.0 / len(s))
        print(line)
        print("  突发性      : %.2f%% 的间隔 <20us，%.2f%% 的间隔 >300us"
              % (short_gaps * 100.0 / len(s), long_gaps * 100.0 / len(s)))

    busy_pct = (handle_sec / total_sec * 100.0) if total_sec > 0 else 0.0
    print("  主机开销    : %.2f us/包（取包+解析+补提交），线程约占用单核 %.1f%%"
          % (handle_sec * 1e6 / packets if packets else 0.0, busy_pct))
    if dev.stray:
        print("  陌生完成包  : %d 个（已丢弃，不参与统计）" % dev.stray)
    if per_second and stat_sec > 0:
        line = "  每秒包装数  :"
        for i, cnt in enumerate(per_second):
            dur = min(1.0, stat_sec - i)
            if dur < 0.3:
                break
            line += " %d:%.0f" % (i + 1, cnt / dur)
        print(line)

    if dev.type_in == USBD_PIPE_INTERRUPT:
        cap_mbps = dev.mps_in * 8000.0 / 1048576.0
        print("  端点理论上限: %.2f MB/s（MPS %d × 8000 包/s），当前用量 %.1f%%"
              % (cap_mbps, dev.mps_in, mbps / cap_mbps * 100.0 if cap_mbps else 0.0))
        print("  单帧占用    : %d/%d B = %.0f%% 的包容量，8 kHz 需要 %.2f MB/s"
              % (frame_b, read_len, frame_b * 100.0 / read_len,
                 frame_b * 8000.0 / 1048576.0))

    ratio = sample_hz / args.freq if args.freq else 0.0
    print("\n结论: ", end="")
    if ratio >= 0.98:
        print("达到 %d Hz 目标（%.1f Hz），主机侧不是瓶颈。" % (args.freq, sample_hz))
    elif 0.42 < ratio < 0.60 and avg_gap > interval_us * 1.6:
        print("刚好一半（%.1f / %d Hz，间隔 %.0f us ≈ 2×%.0f us）：实际是每 2 个 ADC 帧才发出一帧。"
              % (sample_hz, args.freq, avg_gap, interval_us))
        print("  主机和端点都已排除：--pending 从 1 加到 64 结果不变；同一个 CC 端点上传\n"
              "  496 B 的应答能稳定跑 8091 帧/s。也就是 div=1 时上报链路单次迭代超过\n"
              "  125 us，每次错过下一帧 ADC，掉成 2 分频；div=2 时正好 4000 Hz 可作对照。")
    elif ratio >= 0.90:
        print("接近目标（%.1f / %d Hz），缺口约 %.1f%%，可试着关闭 --crc。"
              % (sample_hz, args.freq, (1.0 - ratio) * 100.0))
    elif ratio >= 0.20:
        print("明显不足（%.1f / %d Hz）。看“间隔分布”：若 p50 是目标间隔的整数倍，\n"
              "  说明设备按固定节拍降频发送（查固件 rpt_div / 上报节拍），而不是丢包。"
              % (sample_hz, args.freq))
    else:
        print("严重不足（%.1f / %d Hz）。先确认上报确实已开启（--probe 能看到按键数），\n"
              "  且端点参数为中断 + MPS 512 + 间隔 1。" % (sample_hz, args.freq))
    return 0


# ======================= 恢复 / DT 日志 =======================


def run_reconfig(item):
    """重发 SET_CONFIGURATION(1)：让固件重新初始化端点、清掉卡住的 tx_in_flight"""
    dev = CcDevice(item.path)
    if not dev.open():
        return 1
    setup = WINUSB_SETUP_PACKET(0x00, 0x09, 1, 0, 0)
    ctypes.memset(ctypes.byref(dev._wov), 0, ctypes.sizeof(OVERLAPPED))
    tr = w.DWORD(0)
    ok = winusb.WinUsb_ControlTransfer(dev.iface, setup, None, 0,
                                       ctypes.byref(tr), ctypes.byref(dev._wov))
    if not ok and ctypes.get_last_error() != ERROR_IO_PENDING:
        print("SET_CONFIGURATION(1) 提交失败: %d" % ctypes.get_last_error())
        dev.close()
        return 1
    res = dev._wait_own(dev._wov_addr, 2000)
    dev.close()
    if res is None:
        print("SET_CONFIGURATION(1): 超时")
        return 1
    if res[1] != 0:
        print("SET_CONFIGURATION(1): 失败 err=%d" % res[1])
        return 1
    print("SET_CONFIGURATION(1): 成功，之后可用 --probe 验证应答")
    return 0


def run_dt_log(args):
    items = enum_interfaces()
    item = pick_interface(items, 3)
    if item is None:
        print("没有找到 DT 接口（接口号 3）")
        return 1
    dev = CcDevice(item.path)
    if not dev.open():
        return 1
    dev.set_in_timeout(0)

    size = dev.mps_in or 512
    buf = ctypes.create_string_buffer(size)
    ov = OVERLAPPED()
    ovref = ctypes.byref(ov)
    tr = w.DWORD(0)
    got_b = w.DWORD(0)
    got_key = ctypes.c_size_t(0)
    pov = ctypes.POINTER(OVERLAPPED)()
    my_addr = ctypes.addressof(ov)

    def post():
        ctypes.memset(ovref, 0, ctypes.sizeof(OVERLAPPED))
        ok = winusb.WinUsb_ReadPipe(dev.iface, dev.ep_in, ctypes.addressof(buf), size,
                                    ctypes.byref(tr), ovref)
        return ok or ctypes.get_last_error() == ERROR_IO_PENDING

    print("\n开始读 DT 日志 %d 秒 ...\n" % args.dt)
    post()
    out = sys.stdout
    out.flush()
    end = time.monotonic() + args.dt
    while time.monotonic() < end:
        ok = kernel32.GetQueuedCompletionStatus(dev.port, ctypes.byref(got_b),
                                                ctypes.byref(got_key),
                                                ctypes.byref(pov), 200)
        if not pov:
            continue
        if ctypes.addressof(pov.contents) != my_addr:
            continue
        err = 0 if ok else ctypes.get_last_error()
        if err == 0 and got_b.value:
            out.write(buf.raw[:got_b.value].decode("utf-8", "replace"))
            out.flush()
        post()
    kernel32.CancelIoEx(dev.h, None)
    dev.close()
    print("\n\n[DT 读取结束]")
    return 0


# ======================= main =======================


def main(argv=None):
    ap = argparse.ArgumentParser(
        description="CC sensor 上报吞吐基准（原生 WinUSB / ctypes，免编译）",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog="示例:\n"
               "  python sensor_bench.py                默认 8000 Hz 采 10 秒\n"
               "  python sensor_bench.py 20             采 20 秒\n"
               "  python sensor_bench.py -f 4000 -t 10  请求 4000 Hz\n"
               "  python sensor_bench.py --probe        只看枚举/描述符/按键数\n")
    ap.add_argument("seconds_pos", nargs="?", type=int, default=None, help="采多少秒（同 -t）")
    ap.add_argument("-t", "--time", type=int, default=10, help="采集时长，默认 10")
    ap.add_argument("-f", "--freq", type=int, default=8000, help="上报频率 1~8000，默认 8000")
    ap.add_argument("--ty", type=int, default=1, choices=(0, 1, 2, 3),
                    help="0=val 1=dist 2=cmp_val 3=cmp_dist，默认 1")
    ap.add_argument("-p", "--pending", type=int, default=64,
                    help="预提交读请求数，默认 64（每个约 125us 缓冲，64 个≈8ms 抗调度抖动）")
    ap.add_argument("-i", "--iface", type=int, default=1, help="CC 接口号，默认 1")
    ap.add_argument("--warmup", type=int, default=200, help="预热毫秒，默认 200（不计入统计）")
    ap.add_argument("--no-ctrl", action="store_true", help="不发开启/设频/关闭命令")
    ap.add_argument("--keep", action="store_true", help="结束后不关上报")
    ap.add_argument("--crc", action="store_true", help="校验每帧 CRC8/CRC16（较慢）")
    ap.add_argument("--csv", default=None, help="把每包到达时刻写进 CSV")
    ap.add_argument("--list", action="store_true", help="只列接口")
    ap.add_argument("--probe", action="store_true", help="只枚举+打开+打印描述符")
    ap.add_argument("--reconfig", action="store_true", help="重发 SET_CONFIGURATION(1) 恢复应答")
    ap.add_argument("--dt", type=int, default=0, help="只看设备 DT 日志 N 秒")
    ap.add_argument("--reset-pipe", action="store_true", help="打开后先复位 IN 管道")
    ap.add_argument("--no-boost", action="store_true", help="不把当前线程提到 TIME_CRITICAL")
    args = ap.parse_args(argv)

    if ctypes.sizeof(ctypes.c_void_p) != 8:
        print("需要 64 位 Python（HANDLE 是 8 字节）")
        return 2

    if args.seconds_pos is not None:
        args.time = args.seconds_pos
    args.time = max(1, args.time)
    args.freq = max(1, min(8000, args.freq))
    args.pending = max(1, min(256, args.pending))
    args.boost = not args.no_boost

    items = enum_interfaces()
    if args.list:
        return 0
    if args.dt > 0:
        return run_dt_log(args)

    item = pick_interface(items, args.iface)
    if item is None:
        print("\n没有找到 CC 接口（接口号 %d）。可能原因：" % args.iface)
        print("  1. 设备未连接或未枚举完成")
        print("  2. CC 接口没有绑定 WinUSB 驱动（设备管理器里会是未知设备）")
        print("  3. 固件里 HAL_USB_CC_WINUSB_ENABLE 为 0（此时是 HID 接口）")
        return 1

    print("\n选中 MI=%d\n  %s" % (item.mi, item.path))

    if args.reconfig:
        return run_reconfig(item)

    dev = CcDevice(item.path)
    if not dev.open():
        print("\n打开 CC 接口失败。")
        return 1
    if args.reset_pipe:
        dev.reset_in_pipe()

    key_count = dev.query_key_count()
    if key_count == 0:
        print("  读不到按键数：重发 SET_CONFIGURATION 恢复 CC 应答 ...")
        dev.close()
        if run_reconfig(item) != 0:
            return 1
        dev = CcDevice(item.path)
        if not dev.open():
            return 1
        key_count = dev.query_key_count()
    print("  按键数: %d%s" % (key_count, "" if key_count else "（读取失败）"))

    if args.probe:
        print("\n--probe 结束，不采集。")
        dev.close()
        return 0

    rc = run_bench(dev, args, key_count)
    dev.close()
    return rc


if __name__ == "__main__":
    sys.exit(main())
