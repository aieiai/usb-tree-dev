# sensor_bench —— CC sensor 上报吞吐基准

原生 WinUSB 上位机，用来回答一个问题：**CC 的 sensor 上报到底能不能跑到 8 kHz，卡在哪一侧。**

结论先说（细节在下面）：

1. **主机侧不是瓶颈。** WebUSB 换成原生 WinUSB、预提交读请求从 1 加到 64，测出来的速率完全一样。
2. **CC 中断端点也不是瓶颈。** 同一个端点上，496 字节的应答能以 124 us 的间隔稳定跑满 8 kHz。
3. **瓶颈在固件：`div=1` 时核心扫描循环超过 125 us，掉到"每隔一帧才发一次"的 2 分频节拍。**
   80 键、496 字节/帧的组包 + 编码 + 提交压在同一个循环里，把它从 ~120 us 顶过 125 us 的线，
   于是每帧都恰好错过下一帧 → 4.19 kHz（≈ 8 kHz 的一半）。

用 `--burst` 系列参数可以把第 2 点独立验证一遍，不需要改固件。

---

## 1. 为什么是 WinUSB，不是 libusb

`HAL_USB_CC_WINUSB_ENABLE = 1` 时 CC 接口是 vendor-specific，靠 MS OS 2.0 描述符
绑定 `winusb.sys`。**在 Windows 上 libusb 的默认后端就是 WinUSB**，所以两者的内核路径
完全一样，区别只在用户态：

| | 原生 WinUSB（本工具） | libusb-1.0（Windows） | WebUSB |
| --- | --- | --- | --- |
| 内核驱动 | `winusb.sys` | `winusb.sys`（默认后端，也可换 libusbK） | `winusb.sys` |
| 用户态路径 | 应用 → IOCP | 应用 → libusb 事件线程 → 自身请求队列 → IOCP | 页面 → 浏览器 USB 服务进程 → IPC → `winusb.sys` |
| 每包额外开销 | 一次 IOCP 出队 | 多一次跨线程唤醒 + 请求队列管理 | IPC 往返，WebUSB 单端点只允许 1 个在途传输 |
| 多请求预提交 | 任意个 OVERLAPPED | 支持，但排在自己的队列里 | **不支持**（同端点只能挂 1 笔） |
| 8 kHz（125 us/包） | 实测 8.0 kHz | 理论上限相同，多一层用户态延迟 | 读循环注释里自认单次 100~500 us |

本项目实测的数据（见第 4 节）已经证明**主机侧留了很大余量**：单包用户态处理 8.3 us、
进程 CPU 2.6%、`--pending` 从 1 到 64 速率不变。也就是说主机侧根本不是限制项，
换成 libusb 只会多一层事件线程，不会更快。

**结论：继续用原生 WinUSB。** libusb 唯一的价值是跨平台，本工具不需要。

---

## 2. 之前 `WinUsb_Initialize failed: 8` 的根因

原来用 `GUID_DEVINTERFACE_USB_DEVICE`（`{A5DCBF10-...}`）枚举，拿到的路径是
**复合设备的父节点**：

```
\\?\USB#VID_7989&PID_0001#TRACE40-0002-GO#{a5dcbf10-...}      <- 父节点，不归 WinUSB 管
```

在父节点上 `WinUsb_Initialize()` 必然失败，返回 `8 = ERROR_NOT_ENOUGH_MEMORY`
（WinUSB 对"这个 PDO 不是我的"给出的典型错误码）。CC 功能是它的子节点：

```
\\?\USB#VID_7989&PID_0001&MI_01#6&3756f7ff&0&0001#{1f3c7a21-8b4e-4d95-a6c1-2e7b9f4d5a38}
```

正确入口有两个，本工具两个都枚举、去重后按 MI 号挑选：

| GUID | 来源 | 值 |
| --- | --- | --- |
| CC 自定义 | 固件 `HAL_USB_CC_GUID`（MS OS 2.0 `DeviceInterfaceGUIDs`） | `{1F3C7A21-8B4E-4D95-A6C1-2E7B9F4D5A38}` |
| DT 自定义 | 固件 `HAL_USB_DT_GUID` | `{6B1D7C3E-4A2F-4E8B-9C5D-1F0A2B3C4D5E}` |
| WinUSB 通用 | `GUID_DEVINTERFACE_WINUSB` | `{DEE824EF-729B-4A0E-9C14-B7117D33A817}` |

`CM_Get_Device_Interface_List` 才是按接口枚举的正确 API；`SetupDiEnumDeviceInterfaces`
在复合设备上只看得到父节点。

---

## 3. 另一类"收不到应答"：固件 tx_in_flight 卡死

调试中反复遇到的现象：设备能收命令（DT 日志里有 `sensor report set ...`），但一条应答
都收不到，DT 日志刷 `rotcc: reply queue full`。

原因：主机在设备**已经挂了一笔 IN 传输**的时候关掉/取消了读请求（关标签页、Ctrl+C、
`CancelIoEx`），那笔传输的完成中断永远不会来，固件 `tx_in_flight` 一直是 `true`，
之后所有 reply / notify 只能堆进队列直到溢出。只能重新枚举才能恢复。

本工具做了三件事应对：

1. **正常收尾**：先发"关闭上报"，继续把已经挂在端点上的帧收完，等到端点连续 100 ms
   没有数据（设备侧确实没有在途传输了），最后才 `CancelIoEx`。这样正常退出不会把设备弄挂。
2. **读请求长度**：必须 ≥ 端点 MPS。0 长度/过短的读会被 WinUSB 直接拒绝
   （`ERROR_INVALID_FUNCTION`），而且不会取走设备已挂上的数据 —— 同样会把设备挂死。
3. **自动恢复**：开机握手（`0x00/0x05` 读按键数）失败时，自动给设备重发一次
   `SET_CONFIGURATION(1)`（`--reconfig` 单独可用）。设备会重新初始化端点并触发
   `_configured_callback` → 固件 `_tx_reset()` 清掉 `tx_in_flight`，不用插拔。

> 建议固件也加一道看门狗：`tx_in_flight` 超过 ~100 ms 没等到完成就重装端点，
> 这样即使上位机崩了也不会把设备留死。

---

## 4. 实测数据

设备：`VID_7989&PID_0001`，`TRACE40-0002-GO`，固件按键数 **80**（rot80 配置），
USB **High Speed**，CC 接口 `MI_01`：

```
端点 0x82 IN  中断 MPS=512 间隔=1      (间隔 1 = 125 us @ HS)
端点 0x02 OUT 中断 MPS=512 间隔=1
```

### 4.1 主机侧余量

8 kHz 请求下，`--pending` 从 1 扫到 64（5 秒窗口）：

| `--pending` | 1 | 2 | 4 | 8 | 16 | 64 |
| --- | --- | --- | --- | --- | --- | --- |
| 样本速率 (Hz) | 4142 | 4127 | 4191 | 4102 | 4059 | 4023 |

**完全一致**。主机侧的每包开销 8.3 us、进程 CPU 2.6% —— 即使只挂 1 个读请求也不是瓶颈。

### 4.2 端点能力（`--burst`，只发不收，量单帧节奏）

同样走 CC 端点和同一条 `_tx_pump` 发送路径，只改应答长度：

| 命令 | 帧长 | 节奏 | 折算 |
| --- | --- | --- | --- |
| `0x00/0x05` KEYCOUNT | 20 B | 125.1 us | 7991 帧/s |
| `0x02/0x00` KC_GET ×80 | 336 B | 125.3 us | 7984 帧/s |
| `0x02/0x05` TICK_GET ×60 | **496 B** | 123.6 us | **8091 帧/s** |

即：**496 字节/帧、8 kHz 这个组合，端点和主机都做得到。**

### 4.3 sensor 上报

| 请求频率 | 固件 div | 实测样本速率 | 间隔 p50 |
| --- | --- | --- | --- |
| 8000 Hz | 1 | **4190 Hz（52%）** | 249.5 us |
| 6000 Hz | 2 | 4001 Hz（100%） | 250 us |
| 4500 Hz | 2 | 4000 Hz | 250 us |
| 4000 Hz | 2 | 4000 Hz | 250 us |
| 3500 Hz | 3 | 2667 Hz | 375 us |
| 3000 Hz | 3 | 2667 Hz | 375 us |
| 2000 Hz | 4 | 2000 Hz | 500 us |
| 1000 Hz | 8 | 1000 Hz | 1000 us |

`div` 由 `_sensor_div()` 算出（`max_freq = 1000000/KBD_DT = 8000`）：
3000→3、3500→3、4500→2、6000→2，与实测完全吻合，说明**ADC 帧率确实是 8 kHz**。

而 `div=1` 时只有 4.19 kHz、间隔卡在 249.5 us —— 正好是 2 个 ADC 帧。

---

## 5. 分析：为什么会精确地掉一半

关键事实：

- 端点能做到 496 B / 125 us（4.2 节）；
- 主机能做到 8 kHz（4.1 节）；
- 固件的上报节拍是"每 `rpt_div` 个 ADC 帧发一次"（`keycal_sensor_tick`，由 **core 线程**每帧调用）；
- `div=2` 时实测**精确** 4000 Hz —— 说明 core 循环在 `div=2` 时能跑满 8 kHz；
- `div=1` 时实测 4190 Hz，间隔 p50 249.5 us、p90 269 us，分布非常集中。

结论：`div=1` 时 core 循环的**单次迭代超过 125 us**，于是每次都会错过下一帧 ADC，
变成"处理一帧、丢一帧"的 2 分频；而 `div=2` 时一半的迭代不需要组包编码，
单次迭代落回 125 us 以内，节拍恢复正常。

`div=1` 每帧额外要做的活（`keyboards/core/keycore.c` 442-446 行，`keyboards/magnet/keycalib.c` 264-376 行）：

1. `keycal_sensor_pack_all()`：80 键 × 6 B = 480 B 组包（`ty=1` 还要每键一次 `int16` 距离换算）；
2. `keycal_sensor_commit()`：切双缓冲；
3. `keycal_sensor_tick()` → `_sensor_report()` → `rotgen_encode()`：
   **CRC16 查表算 500 B** + `rotpkg_put` 拷 500 B + `_cc_wake()` 唤醒 CC 线程。

4.3 的另一个佐证：换数据格式能小幅改善 —— `ty=0`（只报 val）4260 Hz、`ty=1`（dist）4124 Hz，
说明这确实是"循环耗时刚好压在 125 us 上"的临界现象，而不是丢包。

### 怎么确认

在固件里把下面几个数打到 DT 上，跑 8 kHz 和 4 kHz 各一次对比：

- `g_keycore.run_time` / `g_keycore.ntf_time_max`（core 循环单次耗时 / 两次迭代间隔）；
- `g_keycal_sta.rpt_time`（`_sensor_report()` 的耗时）；
- `g_rotcc_tx_wait_max_us`（提交 → 主机取走，`ROTCC_TX_DIAG_EN` 已经在采）。

判据：

- `ntf_time_max ≈ 250 us` 且 `run_time > 125 us` → 就是本文结论（core 循环超时）；
- `ntf_time_max ≈ 125 us` 但 `tx_wait_max ≈ 250 us` → 变成端点重装问题，看下面第 2 条。

---

## 6. 要真正跑到 8 kHz 的几条路（按性价比）

1. **把上报提交移出 core 循环 / 在完成中断里接续**
   （根治 2 分频）。让 `_tx_complete_callback` 直接提交下一帧，或者把
   `_sensor_report()` 的编码+提交放回独立的高优先级线程，core 循环只做组包发布。
   这样 core 循环的迭代时间会明显低于 125 us。

2. **减小单帧字节数**（留出余量）。80 键 × 6 B = 480 B 已经是 MPS 512 的 94%，
   8 kHz 要吃满端点 97% 的容量，任何一个微帧没准备好就掉一半。可选：
   - `dist` 打包成 12 bit（80 键 ≈ 120 B）；
   - 只上报变化的键（增量编码）；
   - 拆分：`val` 和 `dist` 交替帧。
   单帧 336 B 时端点余量充足（4.2 节已验证 8 kHz 稳定）。

3. **把 CC 端点 MPS 提到 1024**（HS 中断端点上限）。`config/usb_config.h` 的
   `ROT_CC_SIZE` 512 → 1024，帧上限、协议缓冲会自动跟随；单帧 496 B 只占包容量 48%，
   一个微帧传完还有余量。改动小，但要重新枚举一次、并确认上位机按新 MPS 读
   （本工具自动按端点 MPS 分配缓冲，无需改）。

4. **把 sensor 流换到 DT 的批量端点**（架构上最彻底）。批量端点由主机持续轮询，
   没有"一个微帧一包"的硬节拍，8 kHz 甚至更高都轻松。代价是协议要分家，
   浏览器端也要跟着改。

---

## 7. Python 版（免编译）

`sensor_bench.py` 是同一套逻辑的纯标准库实现（ctypes 直接调 `winusb.dll`），
不用编译、不用装 pyusb。要求 Windows + 64 位 Python 3.8+。

```bat
python sensor_bench.py                rem 默认 8000 Hz 采 10 秒
python sensor_bench.py 20             rem 采 20 秒
python sensor_bench.py -f 4000 -t 10  rem 请求 4000 Hz
python sensor_bench.py --probe        rem 只看枚举/描述符/按键数
python sensor_bench.py --list         rem 只列接口
python sensor_bench.py --reconfig     rem 发 SET_CONFIGURATION 恢复卡住的 CC 应答
python sensor_bench.py --dt 10        rem 只看设备 DT 日志
```

和 C++ 版的差别：

| | C++ `sensor_bench.exe` | `sensor_bench.py` |
| --- | --- | --- |
| 每包主机开销 | ~7 us | ~20 us |
| 默认预提交 | 16 | **64**（每包 125 us，64 个≈8 ms，用来扛调度抖动） |
| 采集期 GC | — | 关闭（一次 gen-2 GC 就是几毫秒，会丢一批包） |
| 独有能力 | `--burst` 端点自检、`--reboot` | 无需编译 |

实测（同一台机、同一设备）：Python 版稳态 99.3%~100%，与 C++ 版一致；
瓶颈不在语言，因为 8 kHz 下每包有 125 us 预算而 Python 只用掉约 20 us。

两个实现层面的坑（改脚本时注意）：

1. `OVERLAPPED` 和读缓冲**必须保持引用**。放临时对象里被 GC 收走，内核仍会往那块
   内存写 → 直接 `0xC0000005`。
2. 收尾顺序：先关上报 → 收到端点静默 → 最后才 `CancelIoEx`。反过来会把设备
   `tx_in_flight` 卡死（见第 3 节）。

输出重定向到文件时是本地编码（中文系统是 GBK）；想要 UTF-8 就先
`set PYTHONIOENCODING=utf-8`。

## 8. 用法

```
sensor_bench.exe --help
```

常用：

```bat
rem 1) 只看枚举/描述符/按键数，不采集
sensor_bench.exe --probe

rem 2) 默认：8000 Hz、10 秒、16 个预提交读请求
sensor_bench.exe -t 10

rem 3) 指定频率/格式/预提交深度，并导出每包到达时刻
sensor_bench.exe -f 4000 --ty 1 -p 16 -t 20 --csv gap.csv

rem 4) 端点能力自检（不受固件节拍影响）：20/336/496 字节应答的节奏
sensor_bench.exe --burst 30 --burst-kind 0
sensor_bench.exe --burst 30 --burst-kind 2
sensor_bench.exe --burst 30 --burst-kind 3

rem 5) 只看设备 DT 日志（固件 printf）
sensor_bench.exe --dt 10

rem 6) CC 收不到应答时的一键恢复（不用插拔）
sensor_bench.exe --reconfig
```

主要参数：

| 参数 | 说明 |
| --- | --- |
| `-t, --time <秒>` | 采集时长，默认 10 |
| `-f, --freq <Hz>` | 上报频率 1~8000，默认 8000 |
| `--ty <0..3>` | 0=val 1=dist 2=cmp_val 3=cmp_dist，默认 1 |
| `-p, --pending <n>` | 预提交读请求数，默认 16（1~64 实测无差别） |
| `-i, --iface <n>` | CC 接口号，默认 1 |
| `--no-ctrl` | 不发开启/设频/关闭命令（设备已被别的上位机开着时用） |
| `--keep` | 结束后不关上报 |
| `--crc` | 校验每帧 CRC8/CRC16 |
| `--csv <文件>` | 每包一行：`idx,time_us,len,sensor,entries` |
| `--list` / `--probe` | 只列接口 / 只打开看描述符 |
| `--dt <秒>` | 只读 DT 日志 |
| `--burst <n>` `--burst-kind <k>` | 连发不读，量端点单帧节奏 |
| `--reconfig` | 重发 SET_CONFIGURATION 恢复 CC 应答 |
| `--reboot` | 发 0x00/0x03 软重启并等重新枚举 |
| `--read-test` `--debug-io` `--reset-pipe` `--in-timeout` `--no-raw` | 排错用 |

输出里重点看：

- `样本速率` —— 实际 Hz 与达成百分比；
- `间隔分位` —— p50 是否正好是目标间隔的整数倍（整数倍 = 固件节拍降频，不是丢包）；
- `主机开销` / `进程 CPU` —— 主机侧还有多少余量；
- `结论` —— 会自动区分"刚好一半"、"接近"、"明显不足"。

---

## 9. 编译

```bat
build.bat
```

MinGW g++，链接 `winusb` / `cfgmgr32`。`__USE_MINGW_ANSI_STDIO=1` 是为了让
`%zu` / `%llu` 在 msvcrt 下也能正确输出。

`--reboot` 用到的软重启命令依赖固件里的 `0x00/0x03` 处理；如果固件那版没有真正
复位芯片，用 `--reconfig` 或插拔一次即可。
