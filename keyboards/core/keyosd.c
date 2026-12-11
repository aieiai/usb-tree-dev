/*
 * 原理与 QMK 一致：主机枚举时会发一串标准 GET_DESCRIPTOR 请求，各系统的
 * wLength 序列不同，统计 0x02 / 0x04 / 0xFF 的出现次数即可猜主机系统：
 *
 *   Windows : cnt_ff >= 2 且 cnt_04 >= 1
 *   Linux   : count == cnt_ff            （Linux 的 GET_DESCRIPTOR 一律要 0xFF）
 *   macOS   : count >= 5，最后一包 0xFF，cnt_02 >= 2
 *   iOS     : count == 4，没有 0xFF，cnt_02 == 2
 *
 * 判定后按 KEYOSD_DEBOUNCE_MS 去抖再对外报告；结果只作 best guess，
 * 不要用于升级/安全等关键逻辑。
 *
 * 与 QMK 的差异（只针对本仓库的复合设备）：
 *   1. 只统计 device 接收者的 GET_DESCRIPTOR（bmRequestType == 0x80）。
 *      QMK 的记录点只覆盖设备级描述符；本设备还有 5 个接口的 HID Report
 *      Descriptor（interface 接收者，wLength 是报文长度），不过滤会把 count 打乱。
 *   2. 额外把 Windows 的 MS OS 2.0 描述符集请求（bRequest = MSOS_VENDOR_CODE，
 *      wIndex = 7）当作强信号：只有 Windows 会发，比 wLength 指纹可靠。
 *      不需要时把 KEYOSD_MSOS_HINT 置 0 即回到纯 QMK 规则。
 *   3. QMK 只在 GET_DESCRIPTOR 的 wLength 上做统计，这里保持一致；判定前
 *      每包都会重算 guess，判出非 UNSURE 后仍可被后续更强的 guess 覆盖
 *      （Windows 的 cnt_04 往往在 Linux 的 3 个 0xFF 之后才出现）。
 *
 * 时间基准（重要）：
 *   去抖用 hpm_csr_get_core_mcycle()，不用 FreeRTOS tick。USB 枚举可能发生在
 *   vTaskStartScheduler() 之前（hal_usb_init() 在 app_init() 里），这时 tick 还
 *   停在 0，拿 tick 做时间戳会把整段去抖算错。mcycle 从上电起就在跑，读 CSR
 *   不依赖任何 RTOS 状态，中断/任务/调度器启动前都能用。
 *
 * 注意：QMK 的阈值是针对 QMK 自己的描述符集标定的，本设备接口/字符串更多，
 * 序列长度一定不同。第一次接入时打开 KEYOSD_DEBUG，把各系统实测序列打出来，
 * 再按实际数据修 cnt/ count 条件（QMK 也是这么迭代的）。
 */

#include "keyosd.h"

#include <stdio.h>
#include <string.h>

#include "hpm_csr_drv.h"

#include "keycore.h"      /* core_freq_mhz */
#include "hal_usb.h"
#include "usbd_core.h"

#define TAG "osd: "

/* Windows MS OS 2.0 描述符集请求的 wIndex（MS_OS_20_DESCRIPTOR_INDEX） */
#define KEYOSD_MSOS_WINDEX 0x0007U

#ifndef KEYOSD_MSOS_HINT
#define KEYOSD_MSOS_HINT 1
#endif

typedef struct {
    uint8_t  count;
    uint8_t  cnt_02;
    uint8_t  cnt_04;
    uint8_t  cnt_ff;
    uint16_t last_wlength;
    uint8_t  msos;
} keyosd_data_t;

static keyosd_data_t s_data;

/* IRQ 写、任务读 */
static volatile os_variant_t s_detected    = OS_UNSURE;
static volatile os_variant_t s_reported    = OS_UNSURE;
static volatile bool         s_active      = false;
static volatile bool         s_locked      = false;
static volatile uint32_t     s_last_cycle  = 0U;

#if KEYOSD_DEBUG
static uint16_t s_wlengths[KEYOSD_STORED_SETUPS];
#endif

/* 上电即存在的 cycle 计数器；低 32 位足够（100 MHz 下约 43 s 回绕，减法回绕安全） */
static inline uint32_t keyosd_now(void)
{
    return (uint32_t)hpm_csr_get_core_mcycle();
}

static inline uint32_t keyosd_debounce_cycles(void)
{
    uint32_t mhz = core_freq_mhz;

    if (mhz == 0U) {
        return 0U;  /* 时钟还没算出来，先不判定 */
    }
    return mhz * 1000U * (uint32_t)KEYOSD_DEBOUNCE_MS;
}

/* 每收到一个有效 SETUP 就打一次时间戳（ISR 上下文，不碰 RTOS） */
static inline void keyosd_mark(void)
{
    s_last_cycle = keyosd_now();
    s_active     = true;
}

__attribute__((weak)) void keyosd_changed(os_variant_t os)
{
    (void)os;
}

void keyosd_process_wlength(uint16_t w_length)
{
    os_variant_t guessed = OS_UNSURE;

    if (s_locked) {
        return;
    }
    if (s_data.count >= 0xFFU) {
        return;
    }

#if KEYOSD_DEBUG
    if (s_data.count < KEYOSD_STORED_SETUPS) {
        s_wlengths[s_data.count] = w_length;
    }
#endif

    s_data.count++;
    s_data.last_wlength = w_length;

    if (w_length == 0x02U) {
        s_data.cnt_02++;
    } else if (w_length == 0x04U) {
        s_data.cnt_04++;
    } else if (w_length == 0xFFU) {
        s_data.cnt_ff++;
    }

    /* 与 QMK make_guess() 的判定顺序一致 */
    if (s_data.count >= 3U) {
        if ((s_data.cnt_ff >= 2U) && (s_data.cnt_04 >= 1U)) {
            guessed = OS_WINDOWS;
        } else if (s_data.count == s_data.cnt_ff) {
            guessed = OS_LINUX;
        } else if ((s_data.count >= 5U) && (s_data.last_wlength == 0xFFU) &&
                   (s_data.cnt_ff >= 1U) && (s_data.cnt_02 >= 2U)) {
            guessed = OS_MACOS;
        } else if ((s_data.count == 4U) && (s_data.cnt_ff == 0U) && (s_data.cnt_02 == 2U)) {
            guessed = OS_IOS;
        }
    }

    /* QMK：只在新猜测非 UNSURE 时覆盖，猜空不推翻已有结论 */
    if (guessed != OS_UNSURE) {
        s_detected = guessed;
    }

    keyosd_mark();
}

void keyosd_process_setup(const struct usb_setup_packet *setup)
{
    if ((setup == NULL) || s_locked) {
        return;
    }

#if KEYOSD_MSOS_HINT
    /* Windows 专有：MS OS 2.0 描述符集请求 */
    if ((setup->bmRequestType == 0xC0U) && (setup->bRequest == MSOS_VENDOR_CODE) &&
        (setup->wIndex == KEYOSD_MSOS_WINDEX)) {
        s_data.msos = 1U;
        keyosd_mark();
        return;
    }
#endif

    /* 只统计 device 接收者的标准 GET_DESCRIPTOR（含 config/string/BOS/MS OS） */
    if (setup->bmRequestType != 0x80U) {
        return;
    }
    if (setup->bRequest != USB_REQUEST_GET_DESCRIPTOR) {
        return;
    }

    keyosd_process_wlength(setup->wLength);
}

void keyosd_usb_event(uint8_t event)
{
    switch (event) {
    case USBD_EVENT_RESET:
    case USBD_EVENT_DISCONNECTED:
        /* RESET 是每轮枚举的起点；DISCONNECTED 是物理拔出。
         * CONNECTED 在 resume 时也可能上报，不能用来清状态，否则挂起恢复后结果丢失。 */
        keyosd_reset();
        break;
    default:
        break;
    }
}

void keyosd_reset(void)
{
    memset(&s_data, 0, sizeof(s_data));
    s_detected   = OS_UNSURE;
    s_reported   = OS_UNSURE;
    s_active     = false;
    s_locked     = false;
    s_last_cycle = 0U;
}

void keyosd_task(void)
{
    uint32_t     need;
    os_variant_t os;

    need = keyosd_debounce_cycles();
    if ((need == 0U) || s_locked || !s_active) {
        return;
    }

    /* 距最后一包不足去抖窗口：继续等 */
    if ((uint32_t)(keyosd_now() - s_last_cycle) < need) {
        return;
    }

    os = s_data.msos ? OS_WINDOWS : s_detected;
    if (os == s_reported) {
        return;
    }

    s_reported = os;
    if (os != OS_UNSURE) {
        /* 已给出非 UNSURE 的稳定结果，本轮不再采集，等下次枚举重置 */
        s_locked = true;
    }

#if KEYOSD_DEBUG
    printf(TAG "host os=%u (n=%u 02=%u 04=%u ff=%u msos=%u)\r\n", (unsigned)os, (unsigned)s_data.count,
           (unsigned)s_data.cnt_02, (unsigned)s_data.cnt_04, (unsigned)s_data.cnt_ff, (unsigned)s_data.msos);
    keyosd_dump();
#endif

    keyosd_changed(os);
}

os_variant_t detected_host_os(void)
{
    /* 惰性发布：不依赖任何周期任务，读的时候把去抖结算掉 */
    keyosd_task();
    return s_reported;
}

void keyosd_dump(void)
{
#if KEYOSD_DEBUG
    uint8_t n = (s_data.count < KEYOSD_STORED_SETUPS) ? s_data.count : KEYOSD_STORED_SETUPS;

    printf(TAG "wLength[%u]:", (unsigned)n);
    for (uint8_t i = 0; i < n; i++) {
        printf(" %u", (unsigned)s_wlengths[i]);
    }
    printf("\r\n");
#endif
}

/* ---- 与底层对接的钩子（弱符号覆盖） -------------------------------------- */

/* CherryUSB core：每个 SETUP 包的观察点 */
void usbd_setup_observer(uint8_t busid, const struct usb_setup_packet *setup)
{
    (void)busid;
    keyosd_process_setup(setup);
}

/* HPM HAL：USB 连接/复位/断开事件 */
void hal_usb_event_observer(uint8_t event)
{
    keyosd_usb_event(event);
}
