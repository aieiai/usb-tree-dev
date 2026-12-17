#include "rotcc.h"

#include "rotdt.h"
#include "rotpkg.h"
#include "rotatomic.h"
#include "rotcc_proto.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "os_config.h"

#include "hal_usb.h"

#define TAG "rotcc: "

/*
 * 发送往返诊断（开关在 rotcc.h 的 ROTCC_TX_DIAG_EN）：
 * 提交时打一次 mcycle，完成中断里再打一次，得到"提交 -> 主机取走"的真实时间。
 *
 * 这个数字是判断"上报频率上不去"归属的关键：
 *   txwait 大（几百 us）→ 主机隔这么久才来取数据，固件优化无解
 *   txwait 小（几十 us）→ USB 很快，慢在固件侧（打包/抢占）
 */
#if ROTCC_TX_DIAG_EN
#include "hpm_csr_drv.h"
extern uint32_t core_freq_mhz;

volatile uint32_t g_rotcc_tx_wait_last_us;
volatile uint32_t g_rotcc_tx_wait_max_us;
static volatile uint32_t s_tx_start_cycle;
#endif

// Reserve room for a few maximum-size USB OUT callback packets, including LEN.
#define ROTCC_RX_PKT_DEPTH      (4U)
#define ROTCC_RX_BUF_SIZE       ((INTF_CC_EP_SIZE + ROTPKG_HDR_SIZE) * ROTCC_RX_PKT_DEPTH)


typedef struct {
    rotrb_t rx_rb;
    uint8_t rx_buf[ROTCC_RX_BUF_SIZE] __attribute__((aligned(4)));
    uint8_t frame_buf[INTF_CC_EP_SIZE] __attribute__((aligned(4)));
    rotgen_t proto;

    volatile uint32_t rx_dropped;
    volatile uint32_t tx_dropped;      /* 总丢帧数（兼容原诊断接口） */
    volatile uint32_t tx_reply_drop;   /* 其中：reply 丢弃 —— 非 0 即上位机会超时 */
    volatile uint32_t tx_notify_drop;  /* 其中：notify 丢弃 —— 8kHz 下属正常让路 */
    bool initialized;
} rotcc_ctx_t;

static rotcc_ctx_t cc_ctx;
static rotgen_frame_fn_t frame_cb = NULL;
static TaskHandle_t task_handle_rotcc = NULL;

/*
 * 发送模型（对齐参考工程 melgeek/mg_hid.c 的做法）：
 *
 *  - 只有 CC 线程碰 IN 端点。别的线程从不直接提交传输，只把帧放进发送队列，
 *    所以既不需要互斥锁，也不需要信号量。
 *  - 两种上行流量各一条 rotpkg 队列（复用本工程的环形缓冲 + 包边界）：
 *      reply  : CC 线程自己产生（命令应答），优先发；
 *      notify : calib 线程产生（曲线 / 校准位图），尽力而为。
 *  - 完成中断只做两件事：清 in-flight 标志、唤醒 CC 线程。
 *    唤醒用裸任务通知（索引 0），不带数据、不区分来源 —— 它只表示
 *    "去检查一下队列"，和参考工程 hive 线程的用法一致。
 *  - CC 线程循环：喂 RX -> 把排队的帧推出去 -> 睡在通知上。
 *
 * 端点发送要求缓冲连续且 4 字节对齐（USB 控制器直接 DMA 读），而 rotpkg 的
 * lease 可能跨环尾拆成两段，所以出队用 rotpkg_get() 整帧拷进 s_tx_buf 再提交；
 * 一次只传一笔，这一块缓冲就够，DMA 期间不会有人覆写它。
 */
#define ROTCC_TX_QUEUE_FRAMES   (3U)   /* 每条队列按 3 个最大帧分配 */
#define ROTCC_TX_QUEUE_SIZE     (ROTCC_TX_QUEUE_FRAMES * (INTF_CC_EP_SIZE + ROTPKG_HDR_SIZE))

/* reply 环：生产者和消费者都是 CC 线程 */
static rotrb_t s_rep_q;
static uint8_t s_rep_pool[ROTCC_TX_QUEUE_SIZE] __attribute__((aligned(4)));

/*
 * notify 环：生产者是 calib 线程，消费者是 CC 线程。
 *
 * rotpkg 本身不做同步，这里靠三点保证安全（单核、可抢占调度）：
 *  - 生产者（calib，优先级 2）比消费者（CC，优先级 4）低；消费者运行时
 *    生产者插不进来，所以消费者一次 acquire + release 是原子的。
 *  - rotpkg_put() 先拷数据、最后一步才发布 rb->in，消费者只能读到完整包。
 *  - reply 队列的生产者/消费者都是 CC 线程，天然串行。
 * USB 中断不碰这两条发送队列。
 */
static rotrb_t s_ntf_q;
static uint8_t s_ntf_pool[ROTCC_TX_QUEUE_SIZE] __attribute__((aligned(4)));

/* 端点 DMA 源：同一时刻只有一笔传输，所以一块就够 */
static uint8_t s_tx_buf[INTF_CC_EP_SIZE] __attribute__((aligned(4)));
/* notify 帧的编码缓冲：只有 calib 线程用 */
static uint8_t s_ntf_frame[INTF_CC_EP_SIZE] __attribute__((aligned(4)));

/* 端点里有一笔传输；提交时置位，完成中断 / 重新枚举时清掉 */
static volatile bool tx_in_flight;
/* 正在传的是不是 reply；只在 CC 线程里读写，rotcc_wait_idle() 用 */
static bool s_tx_is_reply;

/* USB 重新枚举计数：中断里加，线程看到变化就回收作废的那笔传输 */
static volatile uint32_t s_usb_gen;
static uint32_t s_usb_gen_seen;

_Static_assert(ROTCC_TX_QUEUE_SIZE >= (INTF_CC_EP_SIZE + ROTPKG_HDR_SIZE), "TX queue must hold one maximum frame");
_Static_assert(ROTCC_RX_BUF_SIZE >= (ROTCC_RX_PKT_DEPTH * (INTF_CC_EP_SIZE + ROTPKG_HDR_SIZE)), "RX ring must hold the configured number of complete packets");
_Static_assert(INTF_CC_EP_SIZE <= ROTGEN_MAX_FRAME_SIZE, "CC endpoint is larger than one Rot-Gen frame");
_Static_assert(INTF_CC_EP_SIZE <= ROTPKG_MAX_LEN, "CC endpoint size exceeds packet length field");
_Static_assert(INTF_CC_EP_SIZE <= UINT16_MAX, "CC endpoint length does not fit rotgen_feed");


/*
 * 唯一的唤醒手段：裸任务通知，索引 0，不带数据。
 * RX 中断、发送完成中断、calib 线程（放好一帧 notify 之后）都调用它。
 */
static void _cc_wake(void)
{
    if (NULL == task_handle_rotcc) {
        return;
    }

    if (xPortIsInsideInterrupt() != pdFALSE) {
        BaseType_t higherPriorityTaskWoken = pdFALSE;
        vTaskNotifyGiveFromISR(task_handle_rotcc, &higherPriorityTaskWoken);
        portYIELD_FROM_ISR(higherPriorityTaskWoken);
    }
    else {
        (void)xTaskNotifyGive(task_handle_rotcc);
    }
}

static void _rx_callback(const uint8_t *data, uint16_t len, void *ctx)
{
    (void)ctx;
    if ((data == NULL) || (len == 0U) || (len > INTF_CC_EP_SIZE)) {
        return;
    }

    /* Each callback is one complete USB data block; rotpkg preserves its boundary. */
    if (!rotpkg_put(&cc_ctx.rx_rb, data, len)) {
        rotaomc_add(cc_ctx.rx_dropped, len);
        return;
    }

    _cc_wake();
}

static void _configured_callback(void *ctx)
{
    (void)ctx;

    /*
     * 重新枚举会把端点里那笔传输作废，完成中断不会再来。这里不动队列
     * （中断里清队列会打断线程/生产者正在进行的操作），只加一个代数让
     * 线程自己去收尾。
     */
    rotaomc_inc(s_usb_gen);
    _cc_wake();
}

/* Runs in USB interrupt context: 清标志 + 唤醒，队列由线程处理 */
static void _tx_complete_callback(rotsta_t state, uint16_t len, void *ctx)
{
    (void)state;
    (void)len;
    (void)ctx;

#if ROTCC_TX_DIAG_EN
    if (core_freq_mhz != 0U) {
        /* 32 位 cycle 差值：一次传输远小于 2^32 个 cycle，回绕不影响 */
        uint32_t dt = (uint32_t)hpm_csr_get_core_mcycle() - s_tx_start_cycle;
        uint32_t us = dt / core_freq_mhz;

        g_rotcc_tx_wait_last_us = us;
        if (us > g_rotcc_tx_wait_max_us) {
            g_rotcc_tx_wait_max_us = us;
        }
    }
#endif

    tx_in_flight = false;
    _cc_wake();
}

/* 收掉重新枚举前的那笔传输和所有排队帧 */
static void _tx_reset(void)
{
    tx_in_flight = false;
    s_tx_is_reply = false;

    /*
     * 逐条丢，不用 rotrb_reset()：生产者（calib）可能正处在 rotpkg_put()
     * 中间，直接清游标会让它随后发布的序号对不上。
     */
    while (rotpkg_drop(&s_rep_q)) {
    }
    while (rotpkg_drop(&s_ntf_q)) {
    }
}

static bool _tx_submit(const uint8_t *buf, uint16_t len, bool is_reply)
{
#if ROTCC_TX_DIAG_EN
    s_tx_start_cycle = (uint32_t)hpm_csr_get_core_mcycle();
#endif
    /* 先置位再启动，避免极快的完成中断在置位前把标志清掉 */
    tx_in_flight = true;
    if ((rotsta_t)hal_cc_send(buf, len) != rotsta_success) {
        tx_in_flight = false;
        return false;
    }
    s_tx_is_reply = is_reply;
    return true;
}

/*
 * 取一帧交给端点：一次只交一笔（端点同时只有一笔），剩下的等完成中断
 * 唤醒线程后再继续。reply 优先 —— 主机正等它。
 */
static void _tx_pump(void)
{
    rotpkg_len_t len;

    if (tx_in_flight) {
        return;
    }

    /* 应答优先：丢了上位机就超时 */
    if (rotpkg_get(&s_rep_q, s_tx_buf, (rotpkg_len_t)sizeof(s_tx_buf), &len)) {
        if (_tx_submit(s_tx_buf, (uint16_t)len, true)) {
            return;
        }
        /* 端点没准备好：这一帧发不出去，丢掉并记账 */
        rotaomc_add(cc_ctx.tx_dropped, len);
        rotaomc_add(cc_ctx.tx_reply_drop, 1U);
    }

    if (rotpkg_get(&s_ntf_q, s_tx_buf, (rotpkg_len_t)sizeof(s_tx_buf), &len)) {
        if (_tx_submit(s_tx_buf, (uint16_t)len, false)) {
            return;
        }
        rotaomc_add(cc_ctx.tx_dropped, len);
        rotaomc_add(cc_ctx.tx_notify_drop, 1U);
    }
}

static void _frame_callback(const rotgen_frame_t *frame, void *ctx)
{
    (void)ctx;

    if (frame_cb != NULL) {
        frame_cb(frame, NULL);
    }

    /* 命令处理完立刻把回答推出去，不让 reply 队列堆积 */
    _tx_pump();
}

static rotsta_t rotcc_send(const uint8_t *data, uint16_t len, void *ctx)
{
    (void)ctx;

    if (!cc_ctx.initialized) {
        return rotsta_rotcc_not_init;
    }
    if ((data == NULL) || (len == 0U) || (len > INTF_CC_EP_SIZE)) {
        return rotsta_invalid_argument;
    }

    if (!rotpkg_put(&s_rep_q, data, (rotpkg_len_t)len)) {
        /* 队列满：正常的命令一问一答不会到这里，出现就是上位机超时 */
        rotaomc_add(cc_ctx.tx_dropped, len);
        rotaomc_add(cc_ctx.tx_reply_drop, 1U);
        rotdt_printf(TAG "reply queue full\r\n");
        return rotsta_rotcc_tx_lock_fail;
    }

    return rotsta_success;
}

/*
 * 异步 notify 发送（calib 线程）：编码后放进 notify 队列，立刻返回。
 *
 * 这是 8kHz 上报的关键：打包在 calib 线程里做，提交和等待完成都不占它，
 * 周期变成 max(编码, 传输)，8kHz 才有戏。
 * 队列满（上一帧还没传完）就丢这一帧，绝不阻塞调用者。
 */
rotsta_t rotcc_send_notify_async(const void *payload, uint16_t payload_len)
{
    uint16_t total;
    rotrb_siz_t need;

    if (!cc_ctx.initialized) {
        return rotsta_rotcc_not_init;
    }
    if ((payload == NULL) || (payload_len == 0U)) {
        return rotsta_invalid_argument;
    }
    if (((uint32_t)ROTGEN_HEADER_SIZE + payload_len) > sizeof(s_ntf_frame)) {
        return rotsta_invalid_argument;
    }

    total = (uint16_t)(ROTGEN_HEADER_SIZE + payload_len);
    need = (rotrb_siz_t)total + ROTPKG_HDR_SIZE;

    /* 先看空间再编码：队列满时省掉这次编码 */
    if (rotrb_get_free(&s_ntf_q) < need) {
        rotaomc_add(cc_ctx.tx_notify_drop, 1U);
        rotaomc_add(cc_ctx.tx_dropped, payload_len);
        return rotsta_rotcc_tx_lock_fail;
    }

    total = rotgen_encode(&cc_ctx.proto, 0U, ROTGEN_ADDR_CC, payload, payload_len, s_ntf_frame, (uint16_t)sizeof(s_ntf_frame));
    if (total == 0U) {
        return rotsta_invalid_argument;
    }

    if (!rotpkg_put(&s_ntf_q, s_ntf_frame, (rotpkg_len_t)total)) {
        rotaomc_add(cc_ctx.tx_notify_drop, 1U);
        rotaomc_add(cc_ctx.tx_dropped, payload_len);
        return rotsta_rotcc_tx_lock_fail;
    }

    _cc_wake();

    return rotsta_success;
}

/* 把 RX 环形缓冲里的数据喂给协议层；命令处理里产生的回答会落进 reply 队列 */
static void _rx_process(void)
{
    rotpkg_lease_t pkt;

    while (rotpkg_acquire(&cc_ctx.rx_rb, &pkt)) {
        /* Feed packet spans directly; no intermediate payload copy. */
        if (pkt.span[0].size != 0U) {
            rotgen_feed(&cc_ctx.proto, pkt.span[0].data, (uint16_t)pkt.span[0].size);
        }
        if (pkt.span[1].size != 0U) {
            rotgen_feed(&cc_ctx.proto, pkt.span[1].data, (uint16_t)pkt.span[1].size);
        }
        if (!rotpkg_release(&cc_ctx.rx_rb, &pkt)) {
            break;
        }
    }

    if (cc_ctx.proto.dropped != 0U) {
        uint32_t dropped = cc_ctx.proto.dropped;

        cc_ctx.proto.dropped = 0U;
        rotaomc_add(cc_ctx.rx_dropped, dropped);
#if ROTCC_RX_LOG_ENABLE
        rotdt_printf(TAG "resync dropped %u byte(s)\r\n", (unsigned)dropped);
#endif
    }
}

static void _thread_entry_rotcc(void *arg)
{
    (void)arg;

    for (;;) {
        if (rotaomc_read(s_usb_gen) != s_usb_gen_seen) {
            s_usb_gen_seen = rotaomc_read(s_usb_gen);
            _tx_reset();
        }

        _rx_process();
        _tx_pump();

        /*
         * 通知只有一种含义：醒来检查上面两件事。处理期间到达的通知会
         * 留在计数里，这里立刻返回，不会漏掉。
         */
        (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    }
}

rotsta_t rotcc_init(void)
{
    if (cc_ctx.initialized) {
        return rotsta_success;
    }

    cc_ctx.rx_dropped = 0U;
    cc_ctx.tx_dropped = 0U;
    cc_ctx.tx_reply_drop = 0U;
    cc_ctx.tx_notify_drop = 0U;
    tx_in_flight = false;
    s_tx_is_reply = false;
    s_usb_gen = 0U;
    s_usb_gen_seen = 0U;

    if (!rotrb_init(&cc_ctx.rx_rb, cc_ctx.rx_buf, sizeof(cc_ctx.rx_buf))) {
        printf(TAG "RX ring init failed\r\n");
        return rotsta_fail;
    }
    if (!rotrb_init(&s_rep_q, s_rep_pool, sizeof(s_rep_pool)) ||
        !rotrb_init(&s_ntf_q, s_ntf_pool, sizeof(s_ntf_pool))) {
        printf(TAG "TX queue init failed\r\n");
        return rotsta_fail;
    }
    if (!rotgen_init(&cc_ctx.proto, cc_ctx.frame_buf, sizeof(cc_ctx.frame_buf), ROTGEN_ADDR_KEYBOARD, rotcc_send, _frame_callback, NULL)) {
        printf(TAG "protocol init failed\r\n");
        return rotsta_fail;
    }

    if (rotsta_success != hal_cc_register_callbacks(_rx_callback, _tx_complete_callback, _configured_callback, NULL)) {
        printf(TAG "callback registration failed\r\n");
        return rotsta_fail;
    }

    if (rotsta_success != rotcc_proto_init()) {
        printf(TAG "rotcc proto init failed\r\n");
    }

    if (NULL == task_handle_rotcc) {
        if (pdPASS != xTaskCreate(_thread_entry_rotcc, "thread_rotcc", THREAD_STACK_ROTCC, NULL, THREAD_PRIORITY_ROTCC, &task_handle_rotcc)) {
            task_handle_rotcc = NULL;
            (void)hal_cc_register_callbacks(NULL, NULL, NULL, NULL);
            printf(TAG "thread create failed\r\n");
            return rotsta_fail;
        }
    }
    cc_ctx.initialized = true;
    return rotsta_success;
}

void rotcc_register_frame_cb(rotgen_frame_fn_t cb)
{
    frame_cb = cb;
}

rotsta_t rotcc_send_frame(uint8_t options, const void *payload, uint16_t payload_len)
{
    if (!cc_ctx.initialized) {
        return rotsta_rotcc_not_init;
    }
    return rotgen_send(&cc_ctx.proto, options, ROTGEN_ADDR_CC, payload, payload_len);
}

bool rotcc_is_busy(void)
{
    return rotaomc_read_relaxed(tx_in_flight);
}

/*
 * 等 reply 队列排空、并且最后一笔 reply 真的被主机取走（重启前刷应答用）。
 * 只能在 CC 线程里调：它自己把待发帧推出去，不依赖别的任务调度。
 */
bool rotcc_wait_idle(uint32_t timeout_ms)
{
    TickType_t start = xTaskGetTickCount();
    TickType_t timeout_ticks = pdMS_TO_TICKS(timeout_ms);

    for (;;) {
        _tx_pump();

        /* reply 队列只有 CC 线程访问，这里查空是安全的 */
        if (rotrb_is_empty(&s_rep_q) && !(tx_in_flight && s_tx_is_reply)) {
            return true;
        }
        if ((TickType_t)(xTaskGetTickCount() - start) >= timeout_ticks) {
            return false;
        }

        vTaskDelay(1U);
    }
}

uint32_t rotcc_dropped(void)
{
    return rotaomc_read(cc_ctx.rx_dropped);
}

uint32_t rotcc_tx_dropped(void)
{
    return rotaomc_read(cc_ctx.tx_dropped);
}

uint32_t rotcc_tx_reply_dropped(void)
{
    /* 非 0 说明仍有 reply 被丢，这是上位机超时的直接原因 */
    return rotaomc_read(cc_ctx.tx_reply_drop);
}

uint32_t rotcc_tx_notify_dropped(void)
{
    /* 8kHz 上报下持续增长是正常的：notify 给 reply 让路 */
    return rotaomc_read(cc_ctx.tx_notify_drop);
}
