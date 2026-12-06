#include "FreeRTOS.h"
#include "task.h"

#include <stdio.h>

#include "board.h"

#include "db.h"
#include "keycalib.h"
#include "keygamepad.h"
#include "keycore.h"
#include "rgb.h"
#include "rotcc.h"
#include "rotcc_proto.h"
#include "rotdt.h"
#include "hal_usb.h"

#define TAG "main: "

static void app_init(void)
{
    rotsta_t result = rotsta_success;

    result = rotdt_init();
    if (result != rotsta_success) {
        printf(TAG "rotdt init failed: 0x%08x\r\n", (unsigned)result);
    }

    result = db_init();
    if (result != rotsta_success) {
        printf(TAG "db init failed: 0x%08x\r\n", (unsigned)result);
    }

    result = keycal_init();
    if (result != rotsta_success) {
        printf(TAG "keycal init failed: 0x%08x, using defaults\r\n", (unsigned)result);
    }

    result = keygamepad_init();
    if (result != rotsta_success) {
        printf(TAG "keygamepad init failed: 0x%08x\r\n", (unsigned)result);
    }

    result = keycore_init();
    if (result != rotsta_success) {
        printf(TAG "keycore init failed: 0x%08x, using defaults\r\n", (unsigned)result);
    }

    result = rgb_init();
    if (result != rotsta_success) {
        printf(TAG "rgb init failed: 0x%08x\r\n", (unsigned)result);
    }

    result = rotcc_init();
    if (result != rotsta_success) {
        printf(TAG "rotcc init failed: 0x%08x\r\n", (unsigned)result);
    }

    result = rotcc_proto_init();
    if (result != rotsta_success) {
        printf(TAG "rotcc proto init failed: 0x%08x\r\n", (unsigned)result);
    }

    hal_usb_init();
    // webusb_hid_keyboard_init(CONFIG_USBD_BUSID, CONFIG_USBD_REG_BASE);
    // gamepad_init(CONFIG_USBD_BUSID, CONFIG_USBD_REG_BASE);
}

int main(void)
{
    board_init();

    app_init();

    vTaskStartScheduler();

    for (;;) {
        ;
    }
    return 0;
}
