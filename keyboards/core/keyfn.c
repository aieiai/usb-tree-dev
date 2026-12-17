#include "keyfn.h"

#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "os_config.h"

#define TAG "fn: "
#define FN_QUEUE_LEN 32

typedef struct {
    uint8_t tmp;
} fn_evt_t;


static TaskHandle_t thread_handle_fn = NULL;
static QueueHandle_t queue_fn = NULL;

void keyfn_push_evt(void)
{
    if (NULL == thread_handle_fn) {
        return;
    }

    BaseType_t result;

    if (xPortIsInsideInterrupt() != pdFALSE) {
        BaseType_t higherPriorityTaskWoken = pdFALSE;
        vTaskNotifyGiveFromISR(thread_handle_fn, &higherPriorityTaskWoken);
        portYIELD_FROM_ISR(higherPriorityTaskWoken);
    }
    else {
        result = xTaskNotifyGive(thread_handle_fn);
    }
    
    if (pdPASS != result) {
        // TODO: error frame count
        // printf("failed to notify fn task in thread\r\n");
    }
}


static void _thread_entry_fn(void *arg)
{
    (void)arg;
    fn_evt_t evt;

    for (;;) {
        (uint32_t *)(uintptr_t)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

        while (pdPASS == xQueueReceive(queue_fn, &evt, 0)) {

        }

    }
}

rotsta_t keyfn_init(void)
{
    queue_fn = xQueueCreate(FN_QUEUE_LEN, sizeof(fn_evt_t));
    if (queue_fn == NULL)
    {
        printf(TAG "queue create failed\r\n");
        return rotsta_fail;
    }

    if (NULL == thread_handle_fn) {
        if (pdPASS != xTaskCreate(_thread_entry_fn, "thread_fn", THREAD_STACK_FN, NULL, THREAD_PRIORITY_FN, &thread_handle_fn)) {
            thread_handle_fn = NULL;
            return rotsta_fail;
        }
    }
    return rotsta_success;
}
