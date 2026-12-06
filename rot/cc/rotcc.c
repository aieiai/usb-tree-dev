#include "rotcc.h"

#include <stddef.h>
#include <stdio.h>
#include "hal_usb.h"
#include "rotdt.h"
#include "rotpkg.h"

#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"
#include "os_config.h"


#define TAG "rotcc: "

/* Reserve room for four maximum-size USB OUT callback packets, including LEN. */
#define ROTCC_RX_PKT_DEPTH      (2U)
#define ROTCC_RX_BUF_SIZE       ((INTF_CC_EP_SIZE + ROTPKG_HDR_SIZE) * ROTCC_RX_PKT_DEPTH)
#define ROTCC_TX_TIMEOUT_MS     (1000U)
#define ROTCC_TX_TIMEOUT_TICKS  pdMS_TO_TICKS(ROTCC_TX_TIMEOUT_MS)


typedef struct {
    rotrb_t rx_rb;
    uint8_t rx_buf[ROTCC_RX_BUF_SIZE] __attribute__((aligned(4)));
    uint8_t frame_buf[INTF_CC_EP_SIZE] __attribute__((aligned(4)));
    rotgen_t proto;

    volatile uint32_t rx_dropped;
    volatile uint32_t tx_dropped;
    bool initialized;
} rotcc_msg_t;


/* 深度 1 的队列当发送锁用：拿到令牌才能发起一次 Rot-CC 发送。
 * 只用任务通知 + 队列，不引入互斥量。 */
static QueueHandle_t tx_lock;
static TaskHandle_t rotcc_task;
static TaskHandle_t volatile tx_wait_task;
static volatile bool tx_in_flight;

static rotcc_msg_t cc_msg;
static rotgen_frame_fn_t frame_cb = NULL;

_Static_assert(ROTCC_RX_BUF_SIZE >= (ROTCC_RX_PKT_DEPTH * (INTF_CC_EP_SIZE + ROTPKG_HDR_SIZE)), "RX ring must hold the configured number of complete packets");
_Static_assert(INTF_CC_EP_SIZE <= ROTGEN_MAX_FRAME_SIZE, "CC endpoint is larger than one Rot-Gen frame");
_Static_assert(INTF_CC_EP_SIZE <= ROTPKG_MAX_LEN, "CC endpoint size exceeds packet length field");
_Static_assert(INTF_CC_EP_SIZE <= UINT16_MAX, "CC endpoint length does not fit rotgen_feed");

/* RX 唤醒只发给 rotcc 线程；回调可能来自 USB 中断，也可能来自任务上下文 */
static void _rx_signal(void)
{
    if (rotcc_task == NULL) {
        return;
    }

    if (xPortIsInsideInterrupt() != pdFALSE) {
        BaseType_t higherPriorityTaskWoken = pdFALSE;
        vTaskNotifyGiveFromISR(rotcc_task, &higherPriorityTaskWoken);
        portYIELD_FROM_ISR(higherPriorityTaskWoken);
    }
    else {
        (void)xTaskNotifyGive(rotcc_task);
    }
}

/* 发送完成只唤醒当前持有发送锁的那个任务 */
static void _tx_done_signal(void)
{
    TaskHandle_t task = tx_wait_task;
    BaseType_t woken = pdFALSE;

    if (task == NULL) {
        return;
    }
    vTaskNotifyGiveFromISR(task, &woken);
    portYIELD_FROM_ISR(woken);
}

static void _rx_callback(const uint8_t *data, uint16_t len, void *ctx)
{
    (void)ctx;
    if ((data == NULL) || (len == 0U) || (len > INTF_CC_EP_SIZE)) {
        return;
    }

    /* Each callback is one complete USB data block; rotpkg preserves its boundary. */
    if (!rotpkg_put(&cc_msg.rx_rb, data, len)) {
        cc_msg.rx_dropped += len;
        return;
    }

    _rx_signal();
}

static void _configured_callback(void *ctx)
{
    (void)ctx;
    /* 重新枚举后，上一笔传输不会再有完成回调 */
    tx_in_flight = false;
    _rx_signal();
}

/* Runs in USB interrupt context, only signals the sender. */
static void _tx_complete_callback(rotsta_t state, uint16_t len, void *ctx)
{
    (void)state;
    (void)len;
    (void)ctx;
    tx_in_flight = false;
    _tx_done_signal();
}

static void _frame_callback(const rotgen_frame_t *frame, void *ctx)
{
    (void)ctx;
    if (frame_cb != NULL) {
        frame_cb(frame, NULL);
    }
}

static void _tx_clear_done(void)
{
    (void)ulTaskNotifyTake(pdTRUE, 0);
}

static bool _tx_wait_done(void)
{
    return ulTaskNotifyTake(pdTRUE, ROTCC_TX_TIMEOUT_TICKS) != 0;
}

static rotsta_t _tx_start(const void *data, uint32_t len)
{
    TickType_t start = xTaskGetTickCount();

    for (;;) {
        rotsta_t state;

        /* 先置位再启动，避免极快的完成中断在置位前把标志清掉 */
        tx_in_flight = true;
        state = (rotsta_t)hal_cc_send(data, len);
        if (state != rotsta_success) {
            tx_in_flight = false;
        }

        if (state != rotsta_hal_cc_busy) {
            return state;
        }
        if ((TickType_t)(xTaskGetTickCount() - start) >= ROTCC_TX_TIMEOUT_TICKS) {
            return rotsta_rotcc_tx_timeout;
        }
        vTaskDelay(1);
    }
}

/* Raw endpoint send, used as the Rot-Gen transport primitive. */
static rotsta_t rotcc_send(const uint8_t *data, uint16_t len, void *ctx)
{
    rotsta_t state;

    (void)ctx;

    if (!cc_msg.initialized) {
        return rotsta_rotcc_not_init;
    }
    if ((data == NULL) || (len == 0U) || (len > INTF_CC_EP_SIZE)) {
        return rotsta_invalid_argument;
    }
    uint8_t token;

    if (xQueueReceive(tx_lock, &token, portMAX_DELAY) != pdPASS) {
        return rotsta_rotcc_tx_lock_fail;
    }

    /* USB 完成中断需要知道把通知发给哪个任务 */
    tx_wait_task = xTaskGetCurrentTaskHandle();
    _tx_clear_done();
    state = _tx_start(data, len);
    if ((state == rotsta_success) && !_tx_wait_done()) {
        state = rotsta_rotcc_tx_timeout;
        tx_in_flight = false;
    }

    (void)xQueueSend(tx_lock, &token, 0);

    if (state != rotsta_success) {
        cc_msg.tx_dropped += len;
    }
    return state;
}

static void rotcc_thread_entry(void *arg)
{
    (void)arg;

    while (1) {
        if (ulTaskNotifyTake(pdTRUE, portMAX_DELAY) == 0) {
            continue;
        }

        rotpkg_lease_t pkt;

        while (rotpkg_acquire(&cc_msg.rx_rb, &pkt)) {
            /* Feed packet spans directly; no intermediate payload copy. */
            if (pkt.span[0].size != 0U) {
                rotgen_feed(&cc_msg.proto, pkt.span[0].data, (uint16_t)pkt.span[0].size);
            }
            if (pkt.span[1].size != 0U) {
                rotgen_feed(&cc_msg.proto, pkt.span[1].data, (uint16_t)pkt.span[1].size);
            }
            if (!rotpkg_release(&cc_msg.rx_rb, &pkt)) {
                break;
            }
        }

        if (cc_msg.proto.dropped != 0U) {
            uint32_t dropped = cc_msg.proto.dropped;

            cc_msg.proto.dropped = 0U;
            cc_msg.rx_dropped += dropped;
#if ROTCC_RX_LOG_ENABLE
            rotdt_printf(TAG "resync dropped %u byte(s)\r\n", (unsigned)dropped);
#endif
        }
    }
}

rotsta_t rotcc_init(void)
{
    BaseType_t ret;

    if (cc_msg.initialized) {
        return rotsta_success;
    }

    cc_msg.rx_dropped = 0U;
    cc_msg.tx_dropped = 0U;
    if (!rotrb_init(&cc_msg.rx_rb, cc_msg.rx_buf, sizeof(cc_msg.rx_buf))) {
        printf(TAG "RX ring init failed\r\n");
        return rotsta_fail;
    }
    if (!rotgen_init(&cc_msg.proto, cc_msg.frame_buf, sizeof(cc_msg.frame_buf), ROTGEN_ADDR_KEYBOARD, rotcc_send, _frame_callback, NULL)) {
        printf(TAG "protocol init failed\r\n");
        return rotsta_fail;
    }

    tx_lock = xQueueCreate(1, sizeof(uint8_t));
    if (tx_lock == NULL) {
        printf(TAG "tx lock create failed\r\n");
        return rotsta_fail;
    }
    uint8_t token = 0U;
    (void)xQueueSend(tx_lock, &token, 0);
    if (hal_cc_register_callbacks(_rx_callback, _tx_complete_callback, _configured_callback, NULL) != rotsta_success) {
        printf(TAG "callback registration failed\r\n");
        return rotsta_fail;
    }

    ret = xTaskCreate(rotcc_thread_entry, "rotcc_thread", THREAD_STACK_ROTCC / sizeof(StackType_t), NULL, THREAD_PRIORITY_ROTCC, &rotcc_task);
    if (ret != pdPASS) {
        (void)hal_cc_register_callbacks(NULL, NULL, NULL, NULL);
        printf(TAG "thread create failed, ret=%u\r\n", (unsigned)ret);
        return rotsta_fail;
    }
    cc_msg.initialized = true;
    return rotsta_success;
}

void rotcc_register_frame_cb(rotgen_frame_fn_t cb)
{
    frame_cb = cb;
}

rotsta_t rotcc_send_frame(uint8_t options, const void *payload, uint16_t payload_len)
{
    if (!cc_msg.initialized) {
        return rotsta_rotcc_not_init;
    }
    return rotgen_send(&cc_msg.proto, options, ROTGEN_ADDR_CC, payload, payload_len);
}

bool rotcc_is_busy(void)
{
    return tx_in_flight;
}

bool rotcc_wait_idle(uint32_t timeout_ms)
{
    TickType_t start = xTaskGetTickCount();
    TickType_t timeout_ticks = pdMS_TO_TICKS(timeout_ms);

    while (rotcc_is_busy()) {
        if ((TickType_t)(xTaskGetTickCount() - start) >= timeout_ticks) {
            return false;
        }
        vTaskDelay(1);
    }
    return true;
}

uint32_t rotcc_dropped(void)
{
    return cc_msg.rx_dropped;
}

uint32_t rotcc_tx_dropped(void)
{
    return cc_msg.tx_dropped;
}
