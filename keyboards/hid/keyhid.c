/**
 * @Brief:  HID 报告发送通道：队列 + 发送线程。
 *          只接收已组好的报告并发送，不参与键码映射/组包。
 */
#include "keyhid.h"
#include "keyrpt.h"
#include "rotrb.h"

#include "usb/keyboard/hal_kbd.h"

#include "tx_api.h"
#include "tx_config.h"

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
#define KEYHID_EVT_TX           (0x1UL)

_Static_assert((KEYHID_TXQ_BUF_SIZE & (KEYHID_TXQ_BUF_SIZE - 1U)) == 0U, "TX queue size must be a power of two");
_Static_assert(KEYHID_TXQ_BUF_SIZE >= (KEYHID_RPT_MAX + ROTRB_HDR_SIZE), "TX queue buffer is too small");
_Static_assert(KEYHID_TXQ_LEN >= 2U, "TX queue must allow at least two reports");
_Static_assert(KEYHID_RPT_MAX <= UINT16_MAX, "HID report exceeds queue item length type");

/* 队列积压过半才合并鼠标报告：正常跟得上时保持一帧一包，
 * 否则合并会把 8kHz 回报率直接压成 6.8k/4k。 */
#define KEYHID_MS_MERGE_DEPTH   (KEYHID_TXQ_LEN / 2U)

typedef struct {
    uint16_t len;
    uint8_t buf[KEYHID_RPT_MAX];
} keyhid_txq_item_t;

static rotrb_t s_txq;
static uint8_t s_txq_buf[KEYHID_TXQ_BUF_SIZE] __attribute__((aligned(4)));

static TX_THREAD hid_thread;
static uint8_t hid_thread_stack[HID_THREAD_STACK] __attribute__((aligned(8U)));
static TX_EVENT_FLAGS_GROUP hid_events;
static TX_MUTEX hid_lock;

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

    if ((buf == NULL) || (len == 0U) || (len > KEYHID_RPT_MAX)) {
        return false;
    }

    if (tx_mutex_get(&hid_lock, TX_WAIT_FOREVER) != TX_SUCCESS) {
        return false;
    }

    if ((buf[0] == KRPT_ID_MS) && (rotrb_get_count(&s_txq) >= KEYHID_MS_MERGE_DEPTH) &&
        (len == sizeof(keyrpt_ms_t))) {
        keyrpt_ms_t last;
        keyrpt_ms_t src;
        rotrb_siz_t last_len = 0U;

        /* buf may have byte alignment only; copy before accessing struct members. */
        memcpy(&src, buf, sizeof(src));
        if (rotrb_peek_last(&s_txq, &last, sizeof(last), &last_len) &&
            (last_len == len) && (last.id == KRPT_ID_MS)) {
            last.btn = src.btn;
            last.x   = _clamp_i16((int32_t)last.x + src.x);
            last.y   = _clamp_i16((int32_t)last.y + src.y);
            last.w   = _clamp_i16((int32_t)last.w + src.w);
            last.pan = _clamp_i16((int32_t)last.pan + src.pan);
            queued = rotrb_rewrite_last(&s_txq, &last, len);
        }
    }

    if (!queued) {
        while (rotrb_get_count(&s_txq) >= KEYHID_TXQ_LEN) {
            if (!rotrb_drop(&s_txq)) {
                break;
            }
        }
        queued = rotrb_cover(&s_txq, buf, len);
    }

    (void)tx_mutex_put(&hid_lock);

    if (queued) {
        (void)tx_event_flags_set(&hid_events, KEYHID_EVT_TX, TX_OR);
    }
    return queued;
}

static bool _hid_dequeue(keyhid_txq_item_t *item)
{
    bool ok = false;
    rotrb_siz_t len = 0U;

    if (tx_mutex_get(&hid_lock, TX_WAIT_FOREVER) != TX_SUCCESS) {
        return false;
    }
    if (rotrb_get(&s_txq, item->buf, KEYHID_RPT_MAX, &len)) {
        item->len = (uint16_t)len;
        ok = true;
    }
    (void)tx_mutex_put(&hid_lock);
    return ok;
}

void keyhid_queue_clear(void)
{
    if (tx_mutex_get(&hid_lock, TX_WAIT_FOREVER) != TX_SUCCESS) {
        return;
    }
    rotrb_reset(&s_txq);
    (void)tx_mutex_put(&hid_lock);
}

static void keyhid_thread_entry(ULONG id)
{
    (void)id;

    for (;;) {
        ULONG events = 0U;
        keyhid_txq_item_t item;

        if (tx_event_flags_get(&hid_events, KEYHID_EVT_TX, TX_OR_CLEAR, &events,
                               TX_WAIT_FOREVER) != TX_SUCCESS) {
            continue;
        }
        while (_hid_dequeue(&item)) {
            (void)hal_kbd_send(item.buf, item.len, KEYHID_TX_TIMEOUT_MS);
        }
    }
}

void keyhid_init(void)
{
    if (tx_mutex_create(&hid_lock, "hid_lock", TX_INHERIT) != TX_SUCCESS) {
        printf(TAG "mutex create failed\r\n");
        return;
    }
    if (!rotrb_init(&s_txq, s_txq_buf, KEYHID_TXQ_BUF_SIZE)) {
        printf(TAG "tx queue init failed\r\n");
        return;
    }
    keyhid_queue_clear();
    if (tx_event_flags_create(&hid_events, "hid_evt") != TX_SUCCESS) {
        printf(TAG "event group create failed\r\n");
        return;
    }
    if (tx_thread_create(&hid_thread, "hid_thread", keyhid_thread_entry, 0U,
                         hid_thread_stack, sizeof(hid_thread_stack),
                         HID_THREAD_PRIORITY, HID_THREAD_PRIORITY,
                         TX_NO_TIME_SLICE, TX_AUTO_START) != TX_SUCCESS) {
        printf(TAG "thread create failed\r\n");
    }
}
