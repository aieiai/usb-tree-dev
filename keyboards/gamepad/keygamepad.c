/**
 * @Brief:  手柄后端：KCT_GP 键位状态聚合成 hal_gamepad_state_t，
 *          由独立线程按 4ms 周期（或按键变化时）调用 HAL 发送。
 */
#include "keygamepad.h"
#include "keyprop.h"
#include "rotdt.h"

#include "hal_usb.h"

#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"
#include "os_config.h"

#include <string.h>

#define TAG "gp: "

/* Xbox 主机按 4ms 轮询；HID 模式同样按该周期上报 */
#define KEYGAMEPAD_PERIOD_MS        (4U)
/* 等待 IN 传输完成的时间，超时后下个周期继续发送 */
#define KEYGAMEPAD_TX_TIMEOUT_MS    (2U)

/* 主机 OUT 报告：USB 回调写入深度 1 队列，手柄线程取走解析 */
typedef struct {
    uint16_t len;
    uint8_t buf[INTF_GAMEPAD_XBOX_EPO_SIZE];
} keygamepad_out_msg_t;

/* 同一控制位可能被多个物理键映射，用引用计数合并 */
static uint8_t s_btn_ref[16];
static uint8_t s_hat_ref[4];        /* 上 下 左 右 */
static uint8_t s_ls_ref[4];         /* X- X+ Y- Y+ */
static uint8_t s_rs_ref[4];

static QueueHandle_t s_state_q;
static QueueHandle_t s_out_q;
static TaskHandle_t thread_handle_gp = NULL;

/* 主机震动强度，仅手柄线程读写 */
static uint8_t s_rumble_big;
static uint8_t s_rumble_small;

static void _ref_add(uint8_t *ref, uint16_t bits, uint8_t count)
{
    for (uint8_t i = 0U; i < count; i++) {
        if (((bits & (uint16_t)(1U << i)) != 0U) && (ref[i] != UINT8_MAX)) {
            ref[i]++;
        }
    }
}

static void _ref_del(uint8_t *ref, uint16_t bits, uint8_t count)
{
    for (uint8_t i = 0U; i < count; i++) {
        if (((bits & (uint16_t)(1U << i)) != 0U) && (ref[i] > 0U)) {
            ref[i]--;
        }
    }
}

static bool _gp_valid(const rotkc_t *pkc)
{
    if (pkc->gp.md == GP_XBOX) {
        return pkc->gp.sy < GP_XBOX_MAX;
    }
    if (pkc->gp.md == GP_CLASSIC) {
        return pkc->gp.sy < GP_CLS_MAX;
    }
    return false;
}

static uint16_t _gp_buttons(void)
{
    uint16_t mask = 0U;

    for (uint8_t i = 0U; i < 16U; i++) {
        if (s_btn_ref[i] != 0U) {
            mask |= (uint16_t)(1U << i);
        }
    }
    return mask;
}

static uint8_t _gp_hat(void)
{
    bool up    = s_hat_ref[0] != 0U;
    bool down  = s_hat_ref[1] != 0U;
    bool left  = s_hat_ref[2] != 0U;
    bool right = s_hat_ref[3] != 0U;

    /* 相反方向同时按下时回中，避免输出不存在的方向 */
    if (up && down) {
        up = false;
        down = false;
    }
    if (left && right) {
        left = false;
        right = false;
    }

    if (up && left) {
        return HAL_GAMEPAD_HAT_UP_LEFT;
    }
    if (up && right) {
        return HAL_GAMEPAD_HAT_UP_RIGHT;
    }
    if (down && left) {
        return HAL_GAMEPAD_HAT_DOWN_LEFT;
    }
    if (down && right) {
        return HAL_GAMEPAD_HAT_DOWN_RIGHT;
    }
    if (up) {
        return HAL_GAMEPAD_HAT_UP;
    }
    if (down) {
        return HAL_GAMEPAD_HAT_DOWN;
    }
    if (left) {
        return HAL_GAMEPAD_HAT_LEFT;
    }
    if (right) {
        return HAL_GAMEPAD_HAT_RIGHT;
    }
    return HAL_GAMEPAD_HAT_NONE;
}

static int16_t _gp_axis(const uint8_t *ref)
{
    int32_t value = 0;

    if (ref[1] != 0U) {
        value += 32767;
    }
    if (ref[0] != 0U) {
        value -= 32767;
    }
    return (int16_t)value;
}

/* 把当前引用计数合成一帧状态，覆盖写入深度 1 队列并唤醒发送线程 */
static void _gp_publish(void)
{
    hal_gamepad_state_t state;

    memset(&state, 0, sizeof(state));
    state.buttons = _gp_buttons();
    state.hat     = _gp_hat();
    state.lx      = _gp_axis(&s_ls_ref[0]);
    state.ly      = _gp_axis(&s_ls_ref[2]);
    state.rx      = _gp_axis(&s_rs_ref[0]);
    state.ry      = _gp_axis(&s_rs_ref[2]);

    if (NULL != s_state_q) {
        (void)xQueueOverwrite(s_state_q, &state);
        if (NULL != thread_handle_gp) {
            (void)xTaskNotifyGiveIndexed(thread_handle_gp, 0U);
        }
    }
}

void keygamepad_press(uint8_t ki, const rotkc_t *pkc)
{
    uint16_t co;

    (void)ki;

    if ((pkc == NULL) || (pkc->ty != KCT_GP) || !_gp_valid(pkc) || (pkc->gp.co == 0U)) {
        return;
    }

    co = pkc->gp.co;

    switch (pkc->gp.sy) {
    case GP_CLS_LS:       /* 与 GP_XBOX_LS 同值 */
        _ref_add(s_ls_ref, co, 4U);
        break;
    case GP_CLS_RS:
        _ref_add(s_rs_ref, co, 4U);
        break;
    case GP_CLS_CROSS:
        _ref_add(s_hat_ref, co, 4U);
        break;
    case GP_CLS_SYS:
    case GP_CLS_SHOULDER:
    case GP_CLS_FUNC:
    case GP_CLS_EXPAND:
        _ref_add(s_btn_ref, co, 16U);
        break;
    default:
        return;
    }

    _gp_publish();
}

void keygamepad_release(uint8_t ki, const rotkc_t *pkc)
{
    uint16_t co;

    (void)ki;

    if ((pkc == NULL) || (pkc->ty != KCT_GP) || !_gp_valid(pkc) || (pkc->gp.co == 0U)) {
        return;
    }

    co = pkc->gp.co;

    switch (pkc->gp.sy) {
    case GP_CLS_LS:
        _ref_del(s_ls_ref, co, 4U);
        break;
    case GP_CLS_RS:
        _ref_del(s_rs_ref, co, 4U);
        break;
    case GP_CLS_CROSS:
        _ref_del(s_hat_ref, co, 4U);
        break;
    case GP_CLS_SYS:
    case GP_CLS_SHOULDER:
    case GP_CLS_FUNC:
    case GP_CLS_EXPAND:
        _ref_del(s_btn_ref, co, 16U);
        break;
    default:
        return;
    }

    _gp_publish();
}

/* IN 传输完成回调（中断上下文） */
static void _gp_tx_complete(void *ctx)
{
    (void)ctx;

    if (NULL != thread_handle_gp) {
        BaseType_t woken = pdFALSE;

        vTaskNotifyGiveIndexedFromISR(thread_handle_gp, 1U, &woken);
        portYIELD_FROM_ISR(woken);
    }
}

/* Xbox OUT 报告回调（中断上下文）：只缓存，解析放到任务里做 */
static void _gp_out_report(const uint8_t *data, uint16_t len, void *ctx)
{
    (void)ctx;

    if ((data != NULL) && (len > 0U) && (len <= INTF_GAMEPAD_XBOX_EPO_SIZE) && (s_out_q != NULL)) {
        keygamepad_out_msg_t msg;
        BaseType_t woken = pdFALSE;

        msg.len = len;
        memcpy(msg.buf, data, len);
        xQueueOverwriteFromISR(s_out_q, &msg, &woken);
        portYIELD_FROM_ISR(woken);
    }
}

static void _gp_log_out(void)
{
    keygamepad_out_msg_t msg;
    hal_gamepad_xbox_out_report_t rpt;

    if ((s_out_q == NULL) || (xQueueReceive(s_out_q, &msg, 0) != pdPASS)) {
        return;
    }
    if ((msg.len < sizeof(rpt)) || (msg.buf[0] != 0x00U)) {
        return;
    }

    memcpy(&rpt, msg.buf, sizeof(rpt));
    if ((rpt.big_motor != s_rumble_big) || (rpt.small_motor != s_rumble_small)) {
        s_rumble_big = rpt.big_motor;
        s_rumble_small = rpt.small_motor;
        rotdt_printf(TAG "rumble L=%u R=%u\r\n",
                     (unsigned)s_rumble_big, (unsigned)s_rumble_small);
    }
}

static void _thread_entry_gp(void *arg)
{
    hal_gamepad_state_t state;

    (void)arg;

    memset(&state, 0, sizeof(state));
    state.hat = HAL_GAMEPAD_HAT_NONE;

    for (;;) {
        /* 周期上报；有按键变化时会被提前唤醒 */
        (void)ulTaskNotifyTakeIndexed(0U, pdTRUE, pdMS_TO_TICKS(KEYGAMEPAD_PERIOD_MS));

        /* 深度 1 队列只保留最新状态，取到哪帧发哪帧 */
        (void)xQueueReceive(s_state_q, &state, 0);
        _gp_log_out();

        /* 清掉可能残留的完成通知，避免误判本次传输已完成 */
        (void)ulTaskNotifyTakeIndexed(1U, pdTRUE, 0U);
        if (hal_gamepad_send(&state, 0U) == 0) {
            (void)ulTaskNotifyTakeIndexed(1U, pdTRUE, pdMS_TO_TICKS(KEYGAMEPAD_TX_TIMEOUT_MS));
        }
    }
}

rotsta_t keygamepad_init(void)
{
    gamepad_mode_ty mode;
    static const hal_gamepad_cbs_t cbs = {
        .tx_complete = _gp_tx_complete,
        .out_report = _gp_out_report,
    };

    switch (g_obi.fs.gp_mode) {
    case KPROP_GP_HID:
        mode = HAL_GAMEPAD_MODE_HID;
        break;
    case KPROP_GP_XBOX:
        mode = HAL_GAMEPAD_MODE_XBOX;
        break;
    default:
        mode = HAL_GAMEPAD_MODE_OFF;
        break;
    }

    /* 只影响本次枚举；运行中改模式需要重启 */
    hal_usb_gamepad_select_mode(mode);

    if (HAL_GAMEPAD_MODE_OFF == mode) {
        rotdt_puts(TAG "disabled\r\n");
        return rotsta_success;
    }

    s_state_q = xQueueCreate(1U, sizeof(hal_gamepad_state_t));
    s_out_q = xQueueCreate(1U, sizeof(keygamepad_out_msg_t));
    if ((s_state_q == NULL) || (s_out_q == NULL)) {
        rotdt_puts(TAG "queue create failed\r\n");
        return rotsta_fail;
    }

    hal_gamepad_set_callbacks(&cbs, NULL);

    if (NULL == thread_handle_gp) {
        if (pdPASS != xTaskCreate(_thread_entry_gp, "thread_gp", THREAD_STACK_GP, NULL, THREAD_PRIORITY_GP, &thread_handle_gp)) {
            thread_handle_gp = NULL;
            rotdt_puts(TAG "thread create failed\r\n");
            return rotsta_fail;
        }
    }

    rotdt_printf(TAG "mode=%s\r\n", (mode == HAL_GAMEPAD_MODE_XBOX) ? "xbox" : "hid");
    return rotsta_success;
}
