/**
 * @Author:
 * @Brief:  key advanced.
 * @Date:   2024/07/02
 * @Note:   core 只投递物理键事件，adv 线程按逐键状态机
 *          直接输出（keyadv_out），不再经过动作队列和 core 每帧消费。
 */
#include "keyadv.h"
#include "keyadv_int.h"
#include "keyadv_out.h"
#include "keyevt.h"
#include "db.h"

#include "FreeRTOS.h"
#include "task.h"
#include "os_config.h"
#include "rotatomic.h"

#define TAG "adv: "

#define ADV_EVT_Q_LEN   (128U)
#define ADV_EVT_Q_MASK  (ADV_EVT_Q_LEN - 1U)
#define ADV_OWNER_NONE  (0xFFU)

/* 帧率（KBD_DT=125us -> 8 帧/ms）。 */
#define ADV_FRAMES_PER_MS (1000U / KBD_DT) /* KBD_MS2TICK(1000)*/

/*
 * adv 模块上下文：
 * - evt_q/head/tail：core -> adv 的按键事件 SPSC 队列；
 * - cfg_req/adv_alive/ctx_need：跨线程标志。
 */
typedef struct {
    adv_evt_t evt_q[ADV_EVT_Q_LEN];
    volatile uint32_t evt_head;     /* 生产者 core 写 */
    volatile uint32_t evt_tail;     /* 消费者 adv 写 */

    volatile uint8_t cfg_req;       /* 请求重建 ownership/config */
    volatile uint8_t adv_alive;     /* adv 线程已启动 */
    volatile uint8_t ctx_need;      /* core 是否需要投递普通键上下文 */

    uint8_t epoch;                  /* adv 侧看到的 panic 版本 */
} adv_ctx_t;

keyadv_sta_t keyadv_sta[KBD_KEY_MAX];
volatile uint8_t g_adv_epoch;

static TaskHandle_t thread_handle_adv = NULL;
static adv_ctx_t adv_ctx;

/*
 * 高级键类型操作表：keyadv.c 只按类型查表调用，不再在各处分发 switch。
 * 新增类型时只需实现对应回调并在 s_adv_ops 中注册一行。
 */
#define ADV_OPS_F_CLEAR_ON_RELEASE (1U << 0)

typedef struct {
    void (*evt)(keyadv_sta_t *p_st, const adv_evt_t *evt, const rotkc_t *pkc, uint32_t now);
    void (*to)(keyadv_sta_t *p_st, uint8_t ki, uint32_t now);
    void (*clr)(keyadv_sta_t *p_st, uint8_t ki);
    void (*rst)(void);
    bool (*tick)(uint32_t now, uint32_t *next);
    bool (*busy)(void);
    bool (*ctx)(void);
    uint8_t flags;
} adv_ops_t;

static const adv_ops_t s_adv_ops[ADV_MAX] = {
    [ADV_COMBO]    = { .evt = adv_combo_evt, .clr = adv_combo_cancel_key, .rst = adv_combo_rst, .tick = adv_combo_tick, .busy = adv_combo_busy, .ctx = adv_combo_ctx, },
    [ADV_SHORTCUT] = { .evt = adv_shortcut_evt, .clr = adv_shortcut_clr, .rst = adv_shortcut_rst, .flags = ADV_OPS_F_CLEAR_ON_RELEASE, },
    [ADV_REPLACE]  = { .evt = adv_replace_evt, .clr = adv_replace_clr, .rst = adv_replace_rst, .flags = ADV_OPS_F_CLEAR_ON_RELEASE, },
    [ADV_MACRO]    = { .evt = adv_macro_evt, .rst = adv_macro_rst, .tick = adv_macro_tick, .busy = adv_macro_busy, .flags = ADV_OPS_F_CLEAR_ON_RELEASE, },
    [ADV_MT]       = { .evt = adv_mt_evt, .to = adv_mt_to, .clr = adv_mt_clr, .rst = adv_mt_rst, .ctx = adv_mt_ctx, },
    [ADV_TGL]      = { .evt = adv_tgl_evt, .to = adv_tgl_to, .clr = adv_tgl_clr, },
    [ADV_SOCD]     = { .evt = adv_socd_evt, .to = adv_socd_to, .clr = adv_socd_clr, .rst = adv_socd_rst, },
    [ADV_RS]       = { .evt = adv_rs_evt, .to = adv_rs_to, .clr = adv_rs_clr, .rst = adv_rs_rst, },
    [ADV_MPT]      = { .evt = adv_mpt_evt, .to = adv_mpt_to, .clr = adv_mpt_clr, },
    [ADV_END]      = { .evt = adv_end_evt, .to = adv_end_to, .clr = adv_end_clr, },
    [ADV_DKS]      = { .evt = adv_dks_evt, .to = adv_dks_to, .clr = adv_dks_clr, .rst = adv_dks_rst, .tick = adv_dks_tick, .busy = adv_dks_busy, },
};

static const adv_ops_t *_ops_of(uint8_t ty)
{
    return (ty < ADV_MAX) ? &s_adv_ops[ty] : NULL;
}

/* 根据 combo pending 状态重新计算 core 是否需要普通键事件流。 */
static void _ctx_refresh(void)
{
    bool need = false;

    if (keyadv_cfg_active()) {
        for (uint8_t ty = 0U; ty < ADV_MAX; ty++) {
            if ((s_adv_ops[ty].ctx != NULL)) {
                if (s_adv_ops[ty].ctx()) {
                    need = true;
                    break;
                }
            }
        }
    }
    rotaomc_write(adv_ctx.ctx_need, need ? 1U : 0U);
}

static void _notify_adv(void)
{
    if (thread_handle_adv != NULL) {
        (void)xTaskNotifyGive(thread_handle_adv);
    }
}

uint32_t adv_term_frames(uint16_t term_ms)
{
    uint32_t frames = KBD_MS2TICK((term_ms != 0U) ? term_ms : (uint16_t)ADV_TAP_TERM_DFT_MS);

    return (frames != 0U) ? frames : 1U;
}

/* phc 帧数换算成 tick，仅用于 adv 线程的睡眠超时；判定仍以 phc 为准。 */
uint32_t adv_frames_to_ticks(uint32_t frames)
{
    uint32_t ms = (frames + ADV_FRAMES_PER_MS - 1U) / ADV_FRAMES_PER_MS;
    TickType_t ticks = pdMS_TO_TICKS(ms);

    return (ticks != 0U) ? (uint32_t)ticks : 1U;
}

bool adv_key_still_down(uint8_t ki)
{
    if (ki >= KBD_KEY_MAX) {
        return false;
    }
    return EVT_IS_HD(g_keyevt[ki].trg);
}

/* 清理一个物理键当前归属 feature 的运行状态（不主动输出，panic 由账本处理）。 */
static void _key_clear(keyadv_sta_t *p_st, uint8_t ki)
{
    const adv_ops_t *ops = _ops_of(p_st->sty);

    if ((ops != NULL) && (ops->clr != NULL)) {
        ops->clr(p_st, ki);
        return;
    }
    memset(&p_st->u, 0, sizeof(p_st->u));
    p_st->phase = 0U;
    p_st->deadline = 0U;
}

static void _state_begin(keyadv_sta_t *p_st, uint8_t ki, uint8_t ty)
{
    if (p_st->sty != ty) {
        if (p_st->sty != ADV_STY_NONE) {
            _key_clear(p_st, ki);
        }
        memset(&p_st->u, 0, sizeof(p_st->u));
        p_st->phase = 0U;
        p_st->deadline = 0U;
        p_st->sty = ty;
    }
}

static void _adv_reset_all(void)
{
    memset(keyadv_sta, 0, sizeof(keyadv_sta));
    for (uint8_t ki = 0U; ki < KBD_KEY_MAX; ki++) {
        keyadv_sta[ki].sty = ADV_STY_NONE;
    }
    for (uint8_t ty = 0U; ty < ADV_MAX; ty++) {
        if (s_adv_ops[ty].rst != NULL) {
            s_adv_ops[ty].rst();
        }
    }
    _ctx_refresh();
}

/* 按下事件分发：ADV 映射按类型走 feature，WITHHELD 交给 combo，普通键用于 flush。 */
static void _dispatch_down(const adv_evt_t *evt, uint32_t now)
{
    uint8_t ki = evt->ki;
    rotkc_t kc = { .code = evt->code };
    keyadv_sta_t *p_st = &keyadv_sta[ki];

    /* 其它键按下：先按 permissive hold 规则结算 pending 的 MT，再处理 combo。 */
    adv_mt_other_key(ki, &kc, now);

    if ((evt->flags & ADV_EVT_F_ADV) != 0U) {
        uint8_t sy = (uint8_t)kc.adv.sy;
        const adv_ops_t *ops;

        if (sy >= ADV_MAX) {
            return;
        }
        ops = &s_adv_ops[sy];
        if (sy != ADV_COMBO) {
            /* 非 combo 的高级键按下也会结束待判定的 combo，避免 pending 挂住。 */
            adv_combo_flush(now);
        }
        _state_begin(p_st, ki, sy);
        if (ops->evt != NULL) {
            ops->evt(p_st, evt, &kc, now);
        }
    }
    else if ((evt->flags & ADV_EVT_F_WITHHELD) != 0U) {
        if (p_st->sty != ADV_COMBO) {
            _state_begin(p_st, ki, ADV_COMBO);
        }
        if (s_adv_ops[ADV_COMBO].evt != NULL) {
            s_adv_ops[ADV_COMBO].evt(p_st, evt, &kc, now);
        }
    }
    else {
        /* 普通键按下：让 pending 的 combo 立即结算，避免按住不放。 */
        adv_combo_flush(now);
    }
}

/* 抬起事件分发：按按下时记录的 sty 路由，避免切层/改映射后释放错 feature。 */
static void _dispatch_up(const adv_evt_t *evt, uint32_t now)
{
    uint8_t ki = evt->ki;
    rotkc_t kc = { .code = evt->code };
    keyadv_sta_t *p_st = &keyadv_sta[ki];
    const adv_ops_t *ops = _ops_of(p_st->sty);

    if ((ops == NULL) || (ops->evt == NULL)) {
        return;
    }
    ops->evt(p_st, evt, &kc, now);
    if ((ops->flags & ADV_OPS_F_CLEAR_ON_RELEASE) != 0U) {
        _key_clear(p_st, ki);
        p_st->sty = ADV_STY_NONE;
    }
}

/* 取出事件队列并分发；epoch 不匹配的事件直接丢弃。 */
static void _drain_events(void)
{
    adv_ctx_t *p_ctx = &adv_ctx;
    uint32_t tail = p_ctx->evt_tail;
    uint32_t head = rotaomc_read(p_ctx->evt_head);

    while (tail != head) {
        adv_evt_t evt = p_ctx->evt_q[tail & ADV_EVT_Q_MASK];
        uint32_t now = (uint32_t)xTaskGetTickCount();

        tail++;
        if (evt.epoch != p_ctx->epoch) {
            continue;
        }
        if (evt.act == ADV_EVT_DOWN) {
            _dispatch_down(&evt, now);
        }
        else {
            _dispatch_up(&evt, now);
        }
    }
    rotaomc_write(p_ctx->evt_tail, tail);
}

/* 逐个物理键检查 deadline 并执行对应 feature 的超时处理。 */
static void _run_timeouts(uint32_t now)
{
    for (uint8_t ki = 0U; ki < KBD_KEY_MAX; ki++) {
        keyadv_sta_t *p_st = &keyadv_sta[ki];

        if (p_st->deadline == 0U) {
            continue;
        }
        if ((int32_t)(now - p_st->deadline) < 0) {
            continue;
        }
        const adv_ops_t *ops = _ops_of(p_st->sty);

        if ((ops != NULL) && (ops->to != NULL)) {
            ops->to(p_st, ki, now);
        }
        else {
            p_st->deadline = 0U;
        }
    }
}

static void _next_at(uint32_t when, uint32_t *next)
{
    if ((when == 0U) || ((*next == 0U) || ((int32_t)(when - *next) < 0))) {
        *next = when;
    }
}

static uint32_t _collect_deadlines(uint32_t now, uint32_t next)
{
    for (uint8_t ki = 0U; ki < KBD_KEY_MAX; ki++) {
        if (keyadv_sta[ki].deadline != 0U) {
            _next_at(keyadv_sta[ki].deadline, &next);
        }
    }
    (void)now;
    return next;
}

static bool _adv_busy(uint32_t next)
{
    if (rotaomc_read(adv_ctx.cfg_req) != 0U) {
        return true;
    }
    if (next != 0U) {
        return true;
    }
    for (uint8_t ty = 0U; ty < ADV_MAX; ty++) {
        if ((s_adv_ops[ty].busy != NULL) && s_adv_ops[ty].busy()) {
            return true;
        }
    }
    return false;
}

static void _thread_entry_adv(void *arg)
{
    (void)arg;
    adv_ctx_t *p_ctx = &adv_ctx;

    p_ctx->epoch = rotaomc_read(g_adv_epoch);
    keyadv_owns_build();
    _ctx_refresh();

    for (;;) {
        if (p_ctx->epoch != rotaomc_read(g_adv_epoch)) {
            p_ctx->epoch = rotaomc_read(g_adv_epoch);
            /* core 的 panic 通常已清账本；若 adv 在线程切换窗口内又输出过，
             * 这里再兜底撤销一次，避免残留按键。 */
            (void)adv_out_panic();
            _adv_reset_all();
        }

        _drain_events();

        uint32_t now = (uint32_t)xTaskGetTickCount();

        _run_timeouts(now);

        uint32_t next = 0U;

        for (uint8_t ty = 0U; ty < ADV_MAX; ty++) {
            const adv_ops_t *ops = &s_adv_ops[ty];

            if ((ops->busy != NULL) && (ops->tick != NULL) && ops->busy()) {
                (void)ops->tick(now, &next);
            }
        }

        next = _collect_deadlines(now, next);
        _ctx_refresh();

        if (rotaomc_read(p_ctx->cfg_req) != 0U) {
            uint32_t gen = rotaomc_read_seqcst(g_oba_cfg_gen);

            if ((gen & 1U) != 0U) {
                _next_at(now + 1U, &next);
            }
            else {
                rotaomc_write(p_ctx->cfg_req, 0U);
                keyadv_owns_build();
                _ctx_refresh();
            }
        }

        TickType_t wait;

        if (!_adv_busy(next)) {
            wait = portMAX_DELAY;
        }
        else {
            if (next == 0U) {
                next = now + 1U;
            }
            int32_t delta = (int32_t)(next - now);

            wait = (delta > 0) ? (TickType_t)delta : 0U;
        }
        (void)ulTaskNotifyTake(pdTRUE, wait);
    }
}

/**
 * @Brief:  panic：释放 adv 已输出的全部键，并使在途事件失效。
 * @Note:   输出账本在 keyadv_out 中且受临界区保护；任何线程均可调用。
 */
uint8_t keyadv_panic(void)
{
    uint8_t dirty = adv_out_panic();

    rotaomc_write(g_adv_epoch, (uint8_t)(rotaomc_read(g_adv_epoch) + 1U));
    _notify_adv();
    return dirty;
}

static bool _enqueue_event(uint8_t ki, const rotkc_t *pkc, uint8_t act, uint8_t flags)
{
    adv_evt_t evt;
    uint32_t head;
    uint32_t tail;
    adv_ctx_t *p_ctx = &adv_ctx;

    head = p_ctx->evt_head;
    tail = rotaomc_read(p_ctx->evt_tail);
    if ((pkc == NULL) || (ki >= KBD_KEY_MAX) || ((head - tail) >= ADV_EVT_Q_LEN)) {
        return false;
    }

    evt.code = pkc->code;
    evt.phc = g_keyevt[ki].phc;
    evt.ki = ki;
    evt.act = act;
    evt.flags = flags;
    evt.epoch = rotaomc_read(g_adv_epoch);
    p_ctx->evt_q[head & ADV_EVT_Q_MASK] = evt;
    rotaomc_write(p_ctx->evt_head, head + 1U);
    _notify_adv();
    return true;
}

/* 在 core 侧提前置 ctx_need：combo 按下后同一轮扫描里的下一个普通键不能漏掉。 */
static void _ctx_hint(uint8_t ki, const rotkc_t *pkc, uint8_t flags)
{
    adv_ctx_t *p_ctx = &adv_ctx;

    if ((flags & ADV_EVT_F_WITHHELD) != 0U) {
        if (keyadv_key_owner(ki) == ADV_COMBO) {
            rotaomc_write(p_ctx->ctx_need, 1U);
        }
        return;
    }
    if ((pkc != NULL) && (pkc->ty == KCT_ADV) && ((pkc->adv.sy == ADV_COMBO) || (pkc->adv.sy == ADV_MT))) {
        rotaomc_write(p_ctx->ctx_need, 1U);
    }
}

bool keyadv_post_press(uint8_t ki, const rotkc_t *pkc, uint8_t flags)
{
    adv_ctx_t *p_ctx = &adv_ctx;

    if (rotaomc_read(p_ctx->adv_alive) == 0U) {
        return true;
    }
    _ctx_hint(ki, pkc, flags);
    if ((flags == 0U) &&
        (!keyadv_cfg_active() || !keyadv_need_ctx() || (rotaomc_read(p_ctx->ctx_need) == 0U))) {
        return true;
    }
    return _enqueue_event(ki, pkc, ADV_EVT_DOWN, flags);
}

bool keyadv_post_release(uint8_t ki, const rotkc_t *pkc, uint8_t flags)
{
    adv_ctx_t *p_ctx = &adv_ctx;

    if (rotaomc_read(p_ctx->adv_alive) == 0U) {
        return true;
    }
    if (flags == 0U) {
        return true;
    }
    return _enqueue_event(ki, pkc, ADV_EVT_UP, flags);
}

void keyadv_reload(void)
{
    rotaomc_write(adv_ctx.cfg_req, 1U);
    _notify_adv();
}

void keyadv_reset_request(void)
{
    (void)keyadv_panic();
}

/**
 * @brief: Register g_oba with db and load/validate its content.
 */
rotsta_t oba_db_register(void)
{
    rotsta_t result = rotsta_success;

    result = db_register(DB_ITEM_OBA, &g_oba, (uint32_t)sizeof(g_oba));
    if (result != rotsta_success) {
        printf(TAG "oba register failed: 0x%08x\r\n", (unsigned)result);
        return result;
    }

    if (!keyadv_table_valid()) {
        bool changed = false;

        if (keyadv_table_repair(&changed)) {
            printf(TAG "oba repaired (changed=%u)\r\n", (unsigned)(changed ? 1U : 0U));
            if (keyadv_macro_store_prune()) {
                result = db_update(DB_ITEM_OBMA, DB_SAVE_TY_NOW);
                if (result != rotsta_success) {
                    printf(TAG "macro prune save failed: 0x%08x\r\n", (unsigned)result);
                }
            }
            if (result == rotsta_success) {
                result = db_update(DB_ITEM_OBA, DB_SAVE_TY_NOW);
                if (result != rotsta_success) {
                    printf(TAG "oba repair save failed: 0x%08x\r\n", (unsigned)result);
                }
            }
        }
        else {
            printf(TAG "oba invalid, write defaults\r\n");
            keyadv_load_defaults();
            keyadv_macro_store_reset();
            result = db_update(DB_ITEM_OBA, DB_SAVE_TY_NOW);
            if (result != rotsta_success) {
                printf(TAG "oba default save failed: 0x%08x\r\n", (unsigned)result);
            }
            else {
                result = db_update(DB_ITEM_OBMA, DB_SAVE_TY_NOW);
                if (result != rotsta_success) {
                    printf(TAG "macro default save failed: 0x%08x\r\n", (unsigned)result);
                }
            }
        }
    }

    return result;
}

/* 初始化高级键模块：清状态、注册 g_oba、创建 adv 线程。 */
rotsta_t keyadv_init(void)
{
    adv_ctx_t *p_ctx = &adv_ctx;

    p_ctx->evt_head = 0U;
    p_ctx->evt_tail = 0U;
    rotaomc_write(p_ctx->cfg_req, 0U);
    rotaomc_write(p_ctx->adv_alive, 0U);
    rotaomc_write(p_ctx->ctx_need, 0U);
    p_ctx->epoch = 0U;
    rotaomc_write(g_adv_epoch, 0U);

    adv_out_reset();
    _adv_reset_all();
    keyadv_owns_clear();
    keyadv_owns_build();
    _ctx_refresh();

    if (NULL == thread_handle_adv) {
        if (pdPASS != xTaskCreate(_thread_entry_adv, "thread_adv", THREAD_STACK_ADV, NULL, THREAD_PRIORITY_ADV, &thread_handle_adv)) {
            thread_handle_adv = NULL;
            keyadv_owns_clear();
            printf(TAG "thread create failed\r\n");
            return rotsta_fail;
        }
    }
    rotaomc_write(p_ctx->adv_alive, 1U);

    return rotsta_success;
}
