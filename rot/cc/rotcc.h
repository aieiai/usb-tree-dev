// Rays Of Trace Control Center
#ifndef ROTCC_H
#define ROTCC_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stdint.h>

#include "rotgen_proto.h"
#include "rotsta.h"

#ifndef ROTCC_RX_LOG_ENABLE
#define ROTCC_RX_LOG_ENABLE 1
#endif

/*
 * 发送往返诊断：提交时打一次 mcycle，完成中断里再打一次，得到
 * "提交 -> 主机取走"的真实时间，由完成中断更新。
 */
#ifndef ROTCC_TX_DIAG_EN
#define ROTCC_TX_DIAG_EN 1
#endif


enum {
    rotsta_rotcc_init_fail = ROTSTA_MAKE(rotsta_group_rotcc, 1),
    rotsta_rotcc_not_init,
    rotsta_rotcc_tx_timeout,
    rotsta_rotcc_tx_lock_fail,      /* 发送槽位已满 / 端点没准备好，这一帧被丢 */
};

/*
 * Receive path: the USB OUT callback only appends bytes to an internal ring
 * buffer and wakes the CC thread; the thread feeds the bytes into the Rot-Gen
 * layer, which reassembles frames and calls the registered frame callback.
 *
 * Send path (see rotcc.c): no mutex, no semaphore, no second notification
 * index. Only the CC thread touches the IN endpoint. Producers put the frame
 * into a rotpkg queue (replies from the CC thread, notifications from the calib
 * thread) and wake the CC thread; the completion interrupt only clears the
 * in-flight flag and wakes it again. rotcc_send_frame() therefore returns once
 * the frame is queued, not once the host took it.
 */
rotsta_t rotcc_init(void);

/* Rot-Gen frame handler, invoked from the CC thread. Pass NULL to detach. */
void rotcc_register_frame_cb(rotgen_frame_fn_t cb);

/* Queues one reply frame; the CC thread sends it right after parsing. Thread context only. */
rotsta_t rotcc_send_frame(uint8_t options, const void *payload, uint16_t payload_len);

/*
 * 异步发送一个 notify 帧：编码进内部发送槽后立刻返回，不等 USB 完成。
 * 用于 8kHz sensor 上报 —— 打包与传输并行，避免每帧阻塞一个微帧。
 * 任何失败都是"丢这一帧"，不会阻塞调用者（单一生产者：calib 线程）。
 */
rotsta_t rotcc_send_notify_async(const void *payload, uint16_t payload_len);

/* True while a frame is still on its way to the host. */
bool rotcc_is_busy(void);
/* 等 reply 排空并被主机取走；只能在 CC 线程里调用（重启前刷应答用）。 */
bool rotcc_wait_idle(uint32_t timeout_ms);
uint32_t rotcc_dropped(void);
uint32_t rotcc_tx_dropped(void);
/* tx_dropped 的细分：reply 丢弃会导致上位机超时；notify 丢弃属正常让路 */
uint32_t rotcc_tx_reply_dropped(void);
uint32_t rotcc_tx_notify_dropped(void);

#if ROTCC_TX_DIAG_EN
/* 最近一次 / 本秒内最大的"提交 -> 主机取走"时间（us），由完成中断更新 */
extern volatile uint32_t g_rotcc_tx_wait_last_us;
extern volatile uint32_t g_rotcc_tx_wait_max_us;
#endif


#ifdef __cplusplus
}
#endif

#endif
