/**
 * @Brief:  HID 报告发送通道：无锁环形队列 + 发送线程。
 *          只接收已组好的报告并发送，不参与键码映射/组包。
 *
 *          生产者（core 线程）只写 in 游标，消费者（HID 线程）只写 out 游标，
 *          因此不需要任何锁/信号量。报告是完整状态快照，队列满时丢弃最新一包
 *          不会让主机停在错误状态：下一次状态变化会把完整状态重新发出去。
 */
#include "keyhid.h"
#include "keyrpt.h"
#include "rotpkg.h"

#include "usb/keyboard/hal_kbd.h"

#include "FreeRTOS.h"
#include "task.h"
#include "os_config.h"
#include "rotatomic.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define TAG "hid: "

/* 等待 IN 传输完成的时间：主机按端点间隔轮询，正常情况下远小于该值。 */
#define KEYHID_TX_TIMEOUT_MS    (5U)

/* HID 发送线程：keycore 只负责组包入队，USB 等待全部在这里完成。 */
#define KEYHID_TXQ_LEN          (32U)   /* 队列记录数上限 */
#define KEYHID_TXQ_BUF_SIZE     (512U)  /* 字节预算；实际队列深度还受每条报告长度影响 */
#define KEYHID_RPT_MAX          (sizeof(keyrpt_nkro_t))

_Static_assert(KEYHID_TXQ_BUF_SIZE >= (ROTPKG_HDR_SIZE + KEYHID_RPT_MAX), "TX queue buffer is too small for one packet");
_Static_assert(KEYHID_TXQ_LEN >= 2U, "TX queue must allow at least two reports");
_Static_assert(KEYHID_RPT_MAX <= ROTPKG_MAX_LEN, "HID report exceeds packet length field");

typedef struct {
    uint16_t len;
    uint8_t buf[KEYHID_RPT_MAX];
} keyhid_txq_item_t;

static rotrb_t s_txq;
static uint8_t s_txq_buf[KEYHID_TXQ_BUF_SIZE] __attribute__((aligned(4)));

static TaskHandle_t thread_handle_hid = NULL;

/* 队列里的记录数：生产者 +1、消费者 -1，各自单写，不需要原子读改写。 */
static volatile uint32_t s_txq_cnt;
/* 生产者请求丢弃"调用这一刻之前"入队的残留包，由消费者在自己的上下文里执行。
 * 记录生产游标快照，这样清空之后紧接着入队的报告不会被误删。 */
static volatile uint8_t s_clear_req;
static volatile rotrb_siz_t s_clear_upto;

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
 * 报告入队：只做一次拷贝和一次通知，不阻塞、不加锁。
 * 队列满（主机长时间不取数据）时丢弃本包并计数，避免拖住 core 线程。
 */
bool keyhid_send(const uint8_t *buf, uint16_t len)
{
    bool queued;

    if ((buf == NULL) || (len == 0U) || (len > KEYHID_RPT_MAX)) {
        return false;
    }

    /* 单生产者：先看记录数，再看字节余量，任一不足就丢弃本包 */
    if ((rotaomc_read_relaxed(&s_txq_cnt) >= KEYHID_TXQ_LEN) ||
        (rotrb_get_free(&s_txq) < (ROTPKG_HDR_SIZE + (rotrb_siz_t)len))) {
        return false;
    }

    queued = rotpkg_put(&s_txq, buf, len);
    if (queued) {
        rotaomc_inc(&s_txq_cnt);
        if (thread_handle_hid != NULL) {
            (void)xTaskNotifyGiveIndexed(thread_handle_hid, 0U);
        }
    }
    return queued;
}

/*
 * 出队一包。鼠标报告在消费侧合并：主机按 1ms 轮询时，队列里会堆下好几包
 * 125us 周期的移动量，这里把它们加成一包再发，位移一点不丢。
 *
 * 合并在消费者上下文做（只改 out 游标），生产者永远只追加，
 * 所以整条路径不需要锁；生产者也就不必回写队列里的旧包。
 */
static bool _hid_dequeue(keyhid_txq_item_t *item)
{
    rotpkg_len_t len = 0U;

    if (!rotpkg_get(&s_txq, item->buf, KEYHID_RPT_MAX, &len)) {
        return false;
    }
    item->len = (uint16_t)len;
    rotaomc_dec(&s_txq_cnt);

    if ((len == sizeof(keyrpt_ms_t)) && (item->buf[0] == KRPT_ID_MS)) {
        keyrpt_ms_t cur;
        keyrpt_ms_t next;
        rotpkg_len_t next_len = 0U;

        memcpy(&cur, item->buf, sizeof(cur));
        while (rotpkg_peek(&s_txq, &next, sizeof(next), &next_len) &&
               (next_len == sizeof(next)) && (next.id == KRPT_ID_MS) &&
               rotpkg_drop(&s_txq)) {
            rotaomc_dec(&s_txq_cnt);
            /* 按键状态用最新值，位移量累加 */
            cur.btn = next.btn;
            cur.x   = _clamp_i16((int32_t)cur.x + next.x);
            cur.y   = _clamp_i16((int32_t)cur.y + next.y);
            cur.w   = _clamp_i16((int32_t)cur.w + next.w);
            cur.pan = _clamp_i16((int32_t)cur.pan + next.pan);
        }
        memcpy(item->buf, &cur, sizeof(cur));
    }
    return true;
}

/* 只置标志，实际丢弃由 HID 线程完成，避免和消费者同时改 out 游标。 */
void keyhid_queue_clear(void)
{
    /* 快照生产游标：它是包边界，消费者丢到该位置为止。
     * 先写游标再置请求，release 保证消费者看到请求时游标一定是最新的。 */
    rotaomc_write(&s_clear_upto, s_txq.in);
    rotaomc_write(&s_clear_req, 1U);
    if (thread_handle_hid != NULL) {
        (void)xTaskNotifyGiveIndexed(thread_handle_hid, 0U);
    }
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

static void _thread_entry_hid(void *arg)
{
    (void)arg;

    for (;;) {
        keyhid_txq_item_t item;

        (void)ulTaskNotifyTakeIndexed(0U, pdTRUE, portMAX_DELAY);

        if (rotaomc_read(&s_clear_req) != 0U) {
            rotrb_siz_t upto = rotaomc_read(&s_clear_upto);

            rotaomc_write(&s_clear_req, 0U);
            /* 丢掉清空点之前的残留包；之后的报告（如重新枚举后的归零报告）保留 */
            while ((s_txq.out != upto) && rotpkg_drop(&s_txq)) {
                rotaomc_dec(&s_txq_cnt);
            }
        }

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
    if (!rotrb_init(&s_txq, s_txq_buf, KEYHID_TXQ_BUF_SIZE)) {
        printf(TAG "tx queue init failed\r\n");
        return;
    }
    rotaomc_write(&s_txq_cnt, 0U);
    rotaomc_write(&s_clear_req, 0U);
    rotaomc_write(&s_clear_upto, 0U);

    static const hal_kbd_cbs_t kbd_cbs = {
        .tx_complete = _kbd_tx_complete,
        .led = NULL,
    };
    hal_kbd_set_callbacks(&kbd_cbs, NULL);

    if (NULL == thread_handle_hid) {
        if (pdPASS != xTaskCreate(_thread_entry_hid, "thread_hid", THREAD_STACK_HID, NULL, THREAD_PRIORITY_HID, &thread_handle_hid)) {
            thread_handle_hid = NULL;
            printf(TAG "thread create failed\r\n");
        }
    }
}
