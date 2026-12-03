#include "hal_kbd.h"
#include "../../hal_usb.h"
#include "../descriptor/hid_descriptor.h"
#include "../diagnostic_tracking/hal_dt.h"

#include "usbd_core.h"
#include "usbd_hid.h"

#include "tx_api.h"
#include "hpm_csr_drv.h"

#define TAG "kbd: "

/* 由 keycore.c 定义（hpm_core_clock / 1000000） */
extern uint32_t core_freq_mhz;


static struct usbd_interface s_intf;

/* IN 端点的发送完成信号量，以及发送缓冲区。
 * 缓冲区会被端点当作 DMA 源地址使用，必须常驻且地址固定，不能放在栈上。 */
static TX_SEMAPHORE s_tx_sem;
static uint8_t s_tx_buf[HAL_KBD_REPORT_MAX] __attribute__((aligned(4)));

static uint8_t s_out_buf[HAL_KBD_LED_OUT_MAX] __attribute__((aligned(4)));
static volatile uint8_t s_leds;
static volatile uint32_t s_usb_generation;

/* IN 发送等待统计（hal_kbd_send 只由 HID 线程调用，无需加锁）。
 * 只累加 cycle，打印时再换算成 us，避免每个数据包都做除法。 */
typedef struct {
    uint64_t last_cyc;
    uint64_t max_cyc;
    uint64_t total_cyc;
    uint64_t tick;
    uint32_t count;
    uint32_t timeout;
    uint32_t fail;
} kbd_tx_stat_t;

#define KBD_TX_STAT_PERIOD_US (5000000U) /* 每5秒汇总一次 */

static kbd_tx_stat_t s_tx_stat;

/* 周期把上一窗口的等待统计写到 DT，无发送时保持静默 */
static void _tx_stat_report(void)
{
    kbd_tx_stat_t *p = &s_tx_stat;
    uint32_t mhz = core_freq_mhz;
    uint64_t now;
    uint64_t period;

    if (mhz == 0U) {
        return;
    }

    now    = hpm_csr_get_core_mcycle();
    period = (uint64_t)mhz * KBD_TX_STAT_PERIOD_US;
    if ((now - p->tick) < period) {
        return;
    }

    if (p->count != 0U) {
        hal_dt_printf(TAG "tx wait: last=%uus max=%uus avg=%uus n=%u timeout=%u fail=%u\r\n",
                      (unsigned)(p->last_cyc / mhz),
                      (unsigned)(p->max_cyc / mhz),
                      (unsigned)(p->total_cyc / ((uint64_t)p->count * mhz)),
                      (unsigned)p->count,
                      (unsigned)p->timeout,
                      (unsigned)p->fail);
        p->last_cyc  = 0U;
        p->max_cyc   = 0U;
        p->total_cyc = 0U;
        p->count     = 0U;
        p->timeout   = 0U;
        p->fail      = 0U;
    }
    p->tick = now;
}


static void ep_in_callback(uint8_t busid, uint8_t ep, uint32_t nbytes)
{
    (void)busid;
    (void)ep;
    (void)nbytes;

    if (tx_semaphore_put(&s_tx_sem) != TX_SUCCESS) {
        USB_LOG_ERR("tx_semaphore_put failed\r\n");
    }
}

static void ep_out_callback(uint8_t busid, uint8_t ep, uint32_t nbytes)
{
    (void)ep;

    /* Output 报告格式：[Report ID][LED 位图] */
    if (nbytes >= 2U) {
        s_leds = s_out_buf[1];
    } else if (nbytes == 1U) {
        s_leds = s_out_buf[0];
    }

    if (usb_device_is_configured(busid)) {
        (void)usbd_ep_start_read(busid, INTF_KBD_EPO, s_out_buf, sizeof(s_out_buf));
    }
}

static void hal_kbd_init(uint8_t busid)
{
    if (tx_semaphore_create(&s_tx_sem, "kbdtx_sem", 0U) != TX_SUCCESS) {
        USB_LOG_ERR("tx_semaphore_create failed\r\n");
    }

    usbd_add_interface(busid, usbd_hid_init_intf(busid, &s_intf, g_desc_rpt_kbd.buf, g_desc_rpt_kbd.len));
    usbd_add_endpoint(busid, &(struct usbd_endpoint){ .ep_addr = INTF_KBD_EPI, .ep_cb = ep_in_callback });
    usbd_add_endpoint(busid, &(struct usbd_endpoint){ .ep_addr = INTF_KBD_EPO, .ep_cb = ep_out_callback });
}

static void hal_kbd_configured(uint8_t busid)
{
    (void)usbd_ep_start_read(busid, INTF_KBD_EPO, s_out_buf, sizeof(s_out_buf));
}

static void hal_kbd_event(uint8_t busid, uint8_t event)
{
    (void)busid;

    if ((event == USBD_EVENT_RESET) || (event == USBD_EVENT_DISCONNECTED) || (event == USBD_EVENT_CONFIGURED)) {
        s_usb_generation++;
    }
}

const hal_usb_fn_t hal_kbd_function = {
    .intf_num = INTF_KBD_NUM,
    .name = "kbd",
    .init = hal_kbd_init,
    .configured = hal_kbd_configured,
    .event = hal_kbd_event,
};

int hal_kbd_send(const uint8_t *report, uint16_t len, uint32_t timeout_ms)
{
    UINT     st;
    uint64_t t0;
    uint64_t wait_cyc;

    if ((report == NULL) || (len == 0U) || (len > sizeof(s_tx_buf))) {
        return -1;
    }
    if (!usb_device_is_configured(CONFIG_USBD_BUSID)) {
        return -2;
    }

    /* 丢弃上一次可能残留的完成信号，避免误判本次传输已完成。
     * 这里必须非阻塞取，否则每次发送都会先空等一个超时周期。 */
    while (tx_semaphore_get(&s_tx_sem, TX_NO_WAIT) == TX_SUCCESS) {
    }

    memcpy(s_tx_buf, report, len);

    if (usbd_ep_start_write(CONFIG_USBD_BUSID, INTF_KBD_EPI, s_tx_buf, len) < 0) {
        s_tx_stat.fail++;
        return -3;
    }

    /* 只统计真正阻塞的等待：从发起传输到端点完成回调给出信号量 */
    t0       = hpm_csr_get_core_mcycle();
    st       = tx_semaphore_get(&s_tx_sem, timeout_ms);
    wait_cyc = hpm_csr_get_core_mcycle() - t0;

    s_tx_stat.last_cyc  = wait_cyc;
    s_tx_stat.total_cyc += wait_cyc;
    if (wait_cyc > s_tx_stat.max_cyc) {
        s_tx_stat.max_cyc = wait_cyc;
    }
    s_tx_stat.count++;
    if (st != TX_SUCCESS) {
        s_tx_stat.timeout++;
    }
    _tx_stat_report();

    return (st == TX_SUCCESS) ? 0 : -4;
}

uint8_t hal_kbd_get_leds(void)
{
    return s_leds;
}

uint32_t hal_kbd_usb_generation(void)
{
    return s_usb_generation;
}
