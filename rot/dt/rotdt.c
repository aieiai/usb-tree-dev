#include "rotdt.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"
#include "os_config.h"

#include "usb/diagnostic_tracking/hal_dt.h"


#define TAG "rotdt: "

/* 单条日志消息上限：控制栈内临时缓冲不超过 128B */
#define ROTDT_TX_MSG_SIZE       ((HAL_DT_PACKET_SIZE < 128U) ? HAL_DT_PACKET_SIZE : 128U)
#define ROTDT_TX_Q_DEPTH        (4U)
#define ROTDT_RX_Q_DEPTH        (2U)
#define ROTDT_TX_TIMEOUT_MS     (100U)

/* dt 线程通知索引：0=主机已配置，1=IN 传输完成 */
#define ROTDT_NOTIFY_IDX_CFG    (0U)
#define ROTDT_NOTIFY_IDX_TX     (1U)

typedef struct {
    uint16_t len;
    uint8_t buf[ROTDT_TX_MSG_SIZE];
} rotdt_tx_msg_t;

typedef struct {
    uint16_t len;
    uint8_t buf[HAL_DT_RX_PACKET_SIZE];
} rotdt_rx_msg_t;

static TaskHandle_t dt_thread;
static QueueHandle_t s_tx_q;
static QueueHandle_t s_rx_q;

/* 端点 DMA 源缓冲，发送线程在完成通知前不会复用 */
static uint8_t s_tx_buf[HAL_DT_PACKET_SIZE] __attribute__((aligned(4)));

static volatile uint32_t s_dropped;


static void _dt_tx_complete(void *ctx)
{
    (void)ctx;

    if (dt_thread != NULL) {
        BaseType_t woken = pdFALSE;

        vTaskNotifyGiveIndexedFromISR(dt_thread, ROTDT_NOTIFY_IDX_TX, &woken);
        portYIELD_FROM_ISR(woken);
    }
}

static void _dt_configured(void *ctx)
{
    (void)ctx;

    if (dt_thread != NULL) {
        BaseType_t woken = pdFALSE;

        vTaskNotifyGiveIndexedFromISR(dt_thread, ROTDT_NOTIFY_IDX_CFG, &woken);
        portYIELD_FROM_ISR(woken);
    }
}

static void _dt_rx(const uint8_t *data, uint16_t len, void *ctx)
{
    (void)ctx;

    if ((data == NULL) || (len == 0U) || (len > HAL_DT_RX_PACKET_SIZE) || (s_rx_q == NULL)) {
        return;
    }

    rotdt_rx_msg_t msg;
    BaseType_t woken = pdFALSE;

    msg.len = len;
    memcpy(msg.buf, data, len);
    if (xQueueSendFromISR(s_rx_q, &msg, &woken) != pdPASS) {
        (void)__atomic_fetch_add(&s_dropped, len, __ATOMIC_RELAXED);
    }
    portYIELD_FROM_ISR(woken);
}

/* 发送线程：从队列取一包诊断数据，交给 hal_dt 发送并等待完成 */
static void rotdt_thread_entry(void *arg)
{
    (void)arg;

    for (;;) {
        rotdt_tx_msg_t msg;
        int st;

        if (xQueueReceive(s_tx_q, &msg, portMAX_DELAY) != pdPASS) {
            continue;
        }

        memcpy(s_tx_buf, msg.buf, msg.len);

        (void)ulTaskNotifyTakeIndexed(ROTDT_NOTIFY_IDX_TX, pdTRUE, 0);

        st = hal_dt_send(s_tx_buf, msg.len);

        if (st == -2) {
            /* 主机未配置：放回队首，等配置事件或超时后重试 */
            if (xQueueSendToFront(s_tx_q, &msg, 0) != pdPASS) {
                (void)__atomic_fetch_add(&s_dropped, msg.len, __ATOMIC_RELAXED);
            }
            (void)ulTaskNotifyTakeIndexed(ROTDT_NOTIFY_IDX_CFG, pdTRUE, pdMS_TO_TICKS(ROTDT_TX_TIMEOUT_MS));
            continue;
        }

        if (st != 0) {
            (void)__atomic_fetch_add(&s_dropped, msg.len, __ATOMIC_RELAXED);
            continue;
        }

        if (ulTaskNotifyTakeIndexed(ROTDT_NOTIFY_IDX_TX, pdTRUE, pdMS_TO_TICKS(ROTDT_TX_TIMEOUT_MS)) == 0U) {
            /* 主机长时间不取数据，丢弃这一包，避免整个通道卡死 */
            (void)__atomic_fetch_add(&s_dropped, msg.len, __ATOMIC_RELAXED);
        }
    }
}

rotsta_t rotdt_init(void)
{
    if (s_tx_q == NULL) {
        s_tx_q = xQueueCreate(ROTDT_TX_Q_DEPTH, sizeof(rotdt_tx_msg_t));
    }
    if (s_rx_q == NULL) {
        s_rx_q = xQueueCreate(ROTDT_RX_Q_DEPTH, sizeof(rotdt_rx_msg_t));
    }
    if ((s_tx_q == NULL) || (s_rx_q == NULL)) {
        return rotsta_rotdt_init_fail;
    }

    static const hal_dt_cbs_t cbs = {
        .rx = _dt_rx,
        .tx_complete = _dt_tx_complete,
        .configured = _dt_configured,
    };
    hal_dt_set_callbacks(&cbs, NULL);

    if (dt_thread == NULL) {
        if (xTaskCreate(rotdt_thread_entry, "dt_thread", THREAD_STACK_DT / sizeof(StackType_t), NULL, THREAD_PRIORITY_DT, &dt_thread) != pdPASS) {
            return rotsta_rotdt_init_fail;
        }
    }

    return rotsta_success;
}

void rotdt_write(const void *data, uint32_t len)
{
    const uint8_t *p = (const uint8_t *)data;

    if ((p == NULL) || (len == 0U) || (s_tx_q == NULL)) {
        return;
    }

    while (len > 0U) {
        rotdt_tx_msg_t msg;
        uint32_t chunk = (len > ROTDT_TX_MSG_SIZE) ? ROTDT_TX_MSG_SIZE : len;
        BaseType_t ok;
        BaseType_t woken = pdFALSE;

        msg.len = (uint16_t)chunk;
        memcpy(msg.buf, p, chunk);

        if (xPortIsInsideInterrupt()) {
            ok = xQueueSendFromISR(s_tx_q, &msg, &woken);
            portYIELD_FROM_ISR(woken);
        }
        else {
            ok = xQueueSend(s_tx_q, &msg, 0);
        }

        if (ok != pdPASS) {
            (void)__atomic_fetch_add(&s_dropped, len, __ATOMIC_RELAXED);
            break;
        }

        p += chunk;
        len -= chunk;
    }
}

void rotdt_puts(const char *str)
{
    if (str != NULL) {
        rotdt_write(str, (uint32_t)strlen(str));
    }
}

void rotdt_printf(const char *fmt, ...)
{
    char buf[128];
    va_list ap;
    int n;

    if (fmt == NULL) {
        return;
    }

    va_start(ap, fmt);
    n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);

    if (n > 0) {
        if ((uint32_t)n >= sizeof(buf)) {
            n = (int)sizeof(buf) - 1;
        }
        rotdt_write(buf, (uint32_t)n);
    }
}

uint32_t rotdt_dropped(void)
{
    return __atomic_load_n(&s_dropped, __ATOMIC_RELAXED);
}

int rotdt_read(void *buf, uint32_t len, uint32_t timeout_ms)
{
    rotdt_rx_msg_t msg;
    uint32_t n;

    if ((buf == NULL) || (len == 0U) || (s_rx_q == NULL)) {
        return -1;
    }

    if (xQueueReceive(s_rx_q, &msg, pdMS_TO_TICKS(timeout_ms)) != pdPASS) {
        return -1;
    }

    n = (msg.len > len) ? len : msg.len;
    memcpy(buf, msg.buf, n);
    return (int)n;
}
