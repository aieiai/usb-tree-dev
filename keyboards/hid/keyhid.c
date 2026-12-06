/**
 * @Brief:  HID 报告发送通道：队列 + 发送线程。
 *          只接收已组好的报告并发送，不参与键码映射/组包。
 */
#include "keyhid.h"
#include "keyrpt.h"
#include "rotpkg.h"

#include "usb/keyboard/hal_kbd.h"

#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"
#include "os_config.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define TAG "hid: "

/* 等待 IN 传输完成的时间：主机按端点间隔轮询，正常情况下远小于该值。 */
#define KEYHID_TX_TIMEOUT_MS    (5U)

/* HID 发送线程：keycore 只负责组包入队，USB 等待全部在这里完成。 */
#define KEYHID_TXQ_LEN          (16U)   /* 队列记录数上限，与原定长队列一致 */
#define KEYHID_TXQ_BUF_SIZE     (512U)  /* 字节预算；实际队列深度还受每条报告长度影响 */
#define KEYHID_RPT_MAX          (sizeof(keyrpt_nkro_t))

_Static_assert(KEYHID_TXQ_BUF_SIZE >= (ROTPKG_HDR_SIZE + KEYHID_RPT_MAX), "TX queue buffer is too small for one packet");
_Static_assert(KEYHID_TXQ_LEN >= 2U, "TX queue must allow at least two reports");
_Static_assert(KEYHID_RPT_MAX <= ROTPKG_MAX_LEN, "HID report exceeds packet length field");

/* 队列积压过半才合并鼠标报告：正常跟得上时保持一帧一包，
 * 否则合并会把 8kHz 回报率直接压成 6.8k/4k。 */
#define KEYHID_MS_MERGE_DEPTH   (KEYHID_TXQ_LEN / 2U)

typedef struct {
    uint16_t len;
    uint8_t buf[KEYHID_RPT_MAX];
} keyhid_txq_item_t;

static rotrb_t s_txq;
static uint8_t s_txq_buf[KEYHID_TXQ_BUF_SIZE] __attribute__((aligned(4)));

static TaskHandle_t thread_handle_hid;
/* 深度 1 的队列当锁用：core 和 HID 线程共享环形缓冲 */
static QueueHandle_t hid_lock;

static inline int16_t _clamp_i16(int32_t v)
{
    if (v > INT16_MAX) {
        return INT16_MAX;
    }
    if (v < INT16_MIN) {
        return INT16_MIN;
    }
    return (int16_t)v;
}

/*
 * 报告入队：调用方只做一次拷贝和置事件，USB 等待由 HID 线程完成。
 * 队列满时丢弃最旧一包；只有队列明显积压时才把鼠标报告合并到队尾，
 * 既避免 8kHz 移动时把队列挤满，也不影响正常的主机轮询节奏。
 */
bool keyhid_send(const uint8_t *buf, uint16_t len)
{
    bool queued = false;
    uint8_t token;

    if ((buf == NULL) || (len == 0U) || (len > KEYHID_RPT_MAX) || (hid_lock == NULL)) {
        return false;
    }

    if (xQueueReceive(hid_lock, &token, portMAX_DELAY) != pdPASS) {
        return false;
    }

    if ((buf[0] == KRPT_ID_MS) && (rotpkg_get_count(&s_txq) >= KEYHID_MS_MERGE_DEPTH) &&
        (len == sizeof(keyrpt_ms_t))) {
        keyrpt_ms_t last;
        keyrpt_ms_t src;
        rotpkg_len_t last_len = 0U;

        /* buf may have byte alignment only; copy before accessing struct members. */
        memcpy(&src, buf, sizeof(src));
        if (rotpkg_peek_last(&s_txq, &last, sizeof(last), &last_len) &&
            (last_len == len) && (last.id == KRPT_ID_MS)) {
            last.btn = src.btn;
            last.x   = _clamp_i16((int32_t)last.x + src.x);
            last.y   = _clamp_i16((int32_t)last.y + src.y);
            last.w   = _clamp_i16((int32_t)last.w + src.w);
            last.pan = _clamp_i16((int32_t)last.pan + src.pan);
            queued = rotpkg_rewrite_last(&s_txq, &last, len);
        }
    }

    if (!queued) {
        while (rotpkg_get_count(&s_txq) >= KEYHID_TXQ_LEN) {
            if (!rotpkg_drop(&s_txq)) {
                break;
            }
        }
        queued = rotpkg_cover(&s_txq, buf, len);
    }

    (void)xQueueSend(hid_lock, &token, 0);

    if (queued && (thread_handle_hid != NULL)) {
        (void)xTaskNotifyGiveIndexed(thread_handle_hid, 0U);
    }
    return queued;
}

static bool _hid_dequeue(keyhid_txq_item_t *item)
{
    bool ok = false;
    rotpkg_len_t len = 0U;
    uint8_t token;

    if (xQueueReceive(hid_lock, &token, portMAX_DELAY) != pdPASS) {
        return false;
    }
    if (rotpkg_get(&s_txq, item->buf, KEYHID_RPT_MAX, &len)) {
        item->len = (uint16_t)len;
        ok = true;
    }
    (void)xQueueSend(hid_lock, &token, 0);
    return ok;
}

void keyhid_queue_clear(void)
{
    uint8_t token;

    if (xQueueReceive(hid_lock, &token, portMAX_DELAY) != pdPASS) {
        return;
    }
    rotpkg_reset(&s_txq);
    (void)xQueueSend(hid_lock, &token, 0);
}

/* USB IN 完成回调（中断上下文）：通知 HID 线程本次发送结束 */
static void _kbd_tx_complete(void *ctx)
{
    (void)ctx;

    if (thread_handle_hid != NULL) {
        BaseType_t woken = pdFALSE;

        vTaskNotifyGiveIndexedFromISR(thread_handle_hid, 1U, &woken);
        portYIELD_FROM_ISR(woken);
    }
}

static void keyhid_thread_entry(void *arg)
{
    (void)arg;

    for (;;) {
        keyhid_txq_item_t item;

        (void)ulTaskNotifyTakeIndexed(0U, pdTRUE, portMAX_DELAY);

        while (_hid_dequeue(&item)) {
            /* 清掉可能残留的完成通知，避免误判本次传输已完成 */
            (void)ulTaskNotifyTakeIndexed(1U, pdTRUE, 0);

            if (hal_kbd_send(item.buf, item.len) == 0) {
                (void)ulTaskNotifyTakeIndexed(1U, pdTRUE, pdMS_TO_TICKS(KEYHID_TX_TIMEOUT_MS));
            }
        }
    }
}

void keyhid_init(void)
{
    uint8_t token = 0U;

    hid_lock = xQueueCreate(1, sizeof(uint8_t));
    if (hid_lock == NULL) {
        printf(TAG "queue create failed\r\n");
        return;
    }
    (void)xQueueSend(hid_lock, &token, 0);

    if (!rotrb_init(&s_txq, s_txq_buf, KEYHID_TXQ_BUF_SIZE)) {
        printf(TAG "tx queue init failed\r\n");
        return;
    }
    keyhid_queue_clear();

    static const hal_kbd_cbs_t kbd_cbs = {
        .tx_complete = _kbd_tx_complete,
        .led = NULL,
    };
    hal_kbd_set_callbacks(&kbd_cbs, NULL);

    if (xTaskCreate(keyhid_thread_entry, "thread_handle_hid", THREAD_STACK_HID / sizeof(StackType_t), NULL, THREAD_PRIORITY_HID, &thread_handle_hid) != pdPASS) {
        printf(TAG "thread create failed\r\n");
    }
}
