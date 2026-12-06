#include "hal_kbd.h"
#include "../../hal_usb.h"
#include "../descriptor/hid_descriptor.h"

#include "usbd_core.h"
#include "usbd_hid.h"


static struct usbd_interface s_intf;

/* 发送缓冲区会被端点当作 DMA 源地址使用，必须常驻且地址对齐 */
static uint8_t s_tx_buf[HAL_KBD_REPORT_MAX] __attribute__((aligned(4)));

static uint8_t s_out_buf[HAL_KBD_LED_OUT_MAX] __attribute__((aligned(4)));
static volatile uint8_t s_leds;
static volatile uint32_t s_usb_generation;

static hal_kbd_cbs_t s_cbs;
static void *s_cb_ctx;


void hal_kbd_set_callbacks(const hal_kbd_cbs_t *cbs, void *ctx)
{
    if (cbs != NULL) {
        s_cbs = *cbs;
    }
    else {
        memset(&s_cbs, 0, sizeof(s_cbs));
    }
    s_cb_ctx = ctx;
}

static void ep_in_callback(uint8_t busid, uint8_t ep, uint32_t nbytes)
{
    (void)busid;
    (void)ep;
    (void)nbytes;

    if (s_cbs.tx_complete != NULL) {
        s_cbs.tx_complete(s_cb_ctx);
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

    if (s_cbs.led != NULL) {
        s_cbs.led(s_leds, s_cb_ctx);
    }

    if (usb_device_is_configured(busid)) {
        (void)usbd_ep_start_read(busid, INTF_KBD_EPO, s_out_buf, sizeof(s_out_buf));
    }
}

static void hal_kbd_init(uint8_t busid)
{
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

int hal_kbd_send(const uint8_t *report, uint16_t len)
{
    if ((report == NULL) || (len == 0U) || (len > sizeof(s_tx_buf))) {
        return -1;
    }
    if (!usb_device_is_configured(CONFIG_USBD_BUSID)) {
        return -2;
    }

    memcpy(s_tx_buf, report, len);

    if (usbd_ep_start_write(CONFIG_USBD_BUSID, INTF_KBD_EPI, s_tx_buf, len) < 0) {
        return -3;
    }
    return 0;
}

uint32_t hal_kbd_usb_generation(void)
{
    return s_usb_generation;
}
