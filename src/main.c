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
#include "hal_gpio.h"

#define TAG "main: "

static void app_init(void)
{
    rotsta_t result = rotsta_success;

    hal_gpio_init();

    result = db_init();
    if (result != rotsta_success) {
        printf(TAG "db init failed: 0x%08x\r\n", (unsigned)result);
    }

    result = rotdt_init();
    if (result != rotsta_success) {
        printf(TAG "rotdt init failed: 0x%08x\r\n", (unsigned)result);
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

// configCHECK_FOR_STACK_OVERFLOW = 2 时，任务栈写穿会走到这里。* 停在这里并报出任务名，内存好定位
void vApplicationStackOverflowHook(TaskHandle_t xTask, char *pcTaskName)
{
    (void)xTask;
    taskDISABLE_INTERRUPTS();
    printf("main: stack overflow in task [%s]\r\n", (pcTaskName != NULL) ? pcTaskName : "?");
    for (;;) {
        ;
    }
}

int main(void)
{
    board_init();

    app_init();

    /* 任务和队列都从 FreeRTOS 堆里分配，任何一个 xTaskCreate 失败都只会在
     * 日志里留一句 "thread create failed"，很难定位。这里统一报一次余量：
     * 启动前余量过低就说明 os_config.h 的 configTOTAL_HEAP_SIZE 不够。 */
    printf(TAG "free heap %u / %u bytes\r\n", (unsigned)xPortGetFreeHeapSize(), (unsigned)configTOTAL_HEAP_SIZE);

    vTaskStartScheduler();

    for (;;) {
        ;
    }
    return 0;
}
