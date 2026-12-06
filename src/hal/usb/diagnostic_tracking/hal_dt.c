#include "hal_dt.h"
#include "../../hal_usb.h"
#include "../descriptor/hid_descriptor.h"

#include <string.h>

#include "usbd_core.h"
#include "usbd_hid.h"


#if !HAL_USB_DT_WINUSB_ENABLE
extern const usb_descriptor_t g_desc_rpt_dt;
#endif

static struct usbd_interface s_intf;
static uint8_t s_rx_buf[HAL_DT_RX_PACKET_SIZE] __attribute__((aligned(4)));

static hal_dt_cbs_t s_cbs;
static void *s_cb_ctx;


void hal_dt_set_callbacks(const hal_dt_cbs_t *cbs, void *ctx)
{
    if (cbs != NULL) {
        s_cbs = *cbs;
    }
    else {
        memset(&s_cbs, 0, sizeof(s_cbs));
    }
    s_cb_ctx = ctx;
}

static void ep_dt_in_callback(uint8_t busid, uint8_t ep, uint32_t nbytes)
{
    (void)busid;
    (void)ep;
    (void)nbytes;

    if (s_cbs.tx_complete != NULL) {
        s_cbs.tx_complete(s_cb_ctx);
    }
}

static void ep_dt_out_callback(uint8_t busid, uint8_t ep, uint32_t nbytes)
{
    (void)ep;

    if ((nbytes > 0U) && (nbytes <= sizeof(s_rx_buf)) && (s_cbs.rx != NULL)) {
        s_cbs.rx(s_rx_buf, (uint16_t)nbytes, s_cb_ctx);
    }

    /* OUT 端点每收到一包就要重新装载，否则只能收到第一包 */
    if (usb_device_is_configured(busid)) {
        (void)usbd_ep_start_read(busid, INTF_DT_EPO, s_rx_buf, sizeof(s_rx_buf));
    }
}

static void hal_dt_init(uint8_t busid)
{
    memset(&s_intf, 0, sizeof(s_intf));

#if HAL_USB_DT_WINUSB_ENABLE
    usbd_add_interface(busid, &s_intf);
#else
    usbd_add_interface(busid, usbd_hid_init_intf(busid, &s_intf, g_desc_rpt_dt.buf, g_desc_rpt_dt.len));
#endif

    usbd_add_endpoint(busid, &(struct usbd_endpoint){ .ep_addr = INTF_DT_EPI, .ep_cb = ep_dt_in_callback });
    usbd_add_endpoint(busid, &(struct usbd_endpoint){ .ep_addr = INTF_DT_EPO, .ep_cb = ep_dt_out_callback });
}

void hal_dt_usb_configured(uint8_t busid)
{
    (void)usbd_ep_start_read(busid, INTF_DT_EPO, s_rx_buf, sizeof(s_rx_buf));

    if (s_cbs.configured != NULL) {
        s_cbs.configured(s_cb_ctx);
    }
}

int hal_dt_send(const void *data, uint16_t len)
{
    if ((data == NULL) || (len == 0U) || (len > HAL_DT_PACKET_SIZE)) {
        return -1;
    }
    if (!usb_device_is_configured(CONFIG_USBD_BUSID)) {
        return -2;
    }

    if (usbd_ep_start_write(CONFIG_USBD_BUSID, INTF_DT_EPI, data, len) < 0) {
        return -3;
    }
    return 0;
}

const hal_usb_fn_t hal_dt_function = {
    .intf_num = INTF_DT_NUM,
    .name = "dt",
    .init = hal_dt_init,
    .configured = hal_dt_usb_configured,
};
