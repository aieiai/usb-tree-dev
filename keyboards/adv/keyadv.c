/**
 * @Author:
 * @Brief:  key advanced.
 * @Date:   2024/07/02
 */
#include "keyadv.h"
#include "keyadv_int.h"
#include "db.h"
#include "keyadv_out.h"

#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"
#include "os_config.h"
#include "rotatomic.h"

#define TAG "adv: "

#define ADV_EVT_Q_LEN (512U)
#define ADV_ACT_Q_LEN (128U)
#define ADV_OWNER_NONE (0xFFU)

/*
 * adv 模块上下文。core 与 adv 线程通过这些字段通信：
 * - evt_q/evt_head/evt_tail：core -> adv 的按键事件 SPSC 队列；
 * - act_q/act_head/act_tail/act_seen：adv -> core 的输出动作 SPSC 队列；
 * - reset_req/fault/cfg_req/adv_alive/ctx_need：跨线程标志；
 * - epoch/owner：panic 版本和按下时的 feature 归属。
 */
typedef struct {
    adv_evt_t evt_q[ADV_EVT_Q_LEN];
    volatile uint32_t evt_head;     /* 生产者 core 写 */
    volatile uint32_t evt_tail;     /* 消费者 adv 写 */

    adv_act_t act_q[ADV_ACT_Q_LEN];
    volatile uint32_t act_head;     /* 生产者 adv 写 */
    volatile uint32_t act_tail;     /* 消费者 core 写 */
    uint32_t act_seen;              /* core 已消费到的位置 */

    volatile uint8_t reset_req;     /* 请求 panic */
    volatile uint8_t fault;         /* 队列/账本异常 */
    volatile uint8_t cfg_req;       /* 请求重建 ownership/config */
    volatile uint8_t adv_alive;     /* adv 线程已启动 */
    /* core-visible: the adv thread currently needs normal-key context. */
    volatile uint8_t ctx_need;      /* 仅 combo pending / MT permissive pending */

    uint8_t epoch;                  /* adv 侧看到的 panic 版本 */
    uint8_t owner[KBD_KEY_MAX];     /* 物理键当前归属的 ADV_* */

} adv_ctx_t;


volatile uint8_t g_adv_epoch;

static TaskHandle_t thread_handle_adv = NULL;
static adv_ctx_t adv_ctx;

static void _ctx_hint(uint8_t ki, const rotkc_t *pkc, uint8_t flags);

/* 唤醒 adv 线程；线程只处理队列/定时器，不直接输出。 */
static void _notify_adv(void)
{
    if (thread_handle_adv != NULL) {
        (void)xTaskNotifyGive(thread_handle_adv);
    }
}

/**
 * @Brief:  panic：释放 adv 已输出的全部键，并使旧动作失效。
 * @Note:   输出账本在 keyadv_out 中维护；这里只负责 epoch 和唤醒 adv 线程。
 */
uint8_t keyadv_panic(void)
{
    uint8_t dirty = adv_out_panic();
    adv_ctx_t *p_ctx = &adv_ctx;

    rotaomc_write(g_adv_epoch, (uint8_t)(rotaomc_read(g_adv_epoch) + 1U));
    rotaomc_write(p_ctx->reset_req, 0U);
    rotaomc_write(p_ctx->fault, 0U);
    _notify_adv();
    return dirty;
}

/* 判断是否还有待应用动作或 panic 请求，core 每帧轮询。 */
bool keyadv_actions_pending(void)
{
    adv_ctx_t *p_ctx = &adv_ctx;

    if (rotaomc_read(p_ctx->adv_alive) == 0U) {
        return false;
    }
    if ((rotaomc_read(p_ctx->reset_req) != 0U) || (rotaomc_read(p_ctx->fault) != 0U)) {
        return true;
    }
    return rotaomc_read(p_ctx->act_head) != p_ctx->act_seen;
}

/**
 * @Brief:  在 core 上下文应用 adv 动作。
 * @Note:   adv 线程只负责把动作写入 act_q；keyref/keyrpt 不是线程安全的，
 *          所有真正的输出都必须在 core 这里完成。epoch 过滤用于丢弃 panic
 *          之前入队、panic 之后才被消费的旧动作。
 */
uint8_t keyadv_apply_actions(void)
{
    uint8_t dirty = 0U;
    uint32_t tail;
    adv_ctx_t *p_ctx = &adv_ctx;

    if ((rotaomc_read(p_ctx->reset_req) != 0U) || (rotaomc_read(p_ctx->fault) != 0U)) {
        dirty |= keyadv_panic();
    }

    tail = p_ctx->act_tail;
    while (tail != rotaomc_read(p_ctx->act_head)) {
        adv_act_t act = p_ctx->act_q[tail & (ADV_ACT_Q_LEN - 1U)];

        tail++;
        if (act.epoch != rotaomc_read(g_adv_epoch)) {
            continue;
        }

        rotkc_t kc = { .code = act.code };

        if (act.act == ADV_ACT_DOWN) {
            uint8_t d = 0U;

            if (!adv_out_down(&kc, &d)) {
                rotaomc_write(p_ctx->fault, 1U);
            }
            dirty |= d;
        }
        else {
            (void)adv_out_up(&kc, &dirty);
        }
    }
    rotaomc_write(p_ctx->act_tail, tail);
    p_ctx->act_seen = tail;

    return dirty;
}

/* core 投递按下事件：flags=0 的普通键只在 adv 确实需要上下文时入队，
 * 避免配置了 combo/MT 就让 adv 被每次打字唤醒。 */
bool keyadv_post_press(uint8_t ki, const rotkc_t *pkc, uint8_t flags)
{
    adv_evt_t evt;
    uint32_t head;
    uint32_t tail;
    adv_ctx_t *p_ctx = &adv_ctx;

    if (rotaomc_read(p_ctx->adv_alive) == 0U) {
        /* Advanced-key thread is not running: ADV mappings degrade to no-op,
         * but core must not keep faulting on every press. */
        return true;
    }
    _ctx_hint(ki, pkc, flags);
    if ((flags == 0U) &&
        (!keyadv_cfg_active() || !keyadv_need_ctx() || (rotaomc_read(p_ctx->ctx_need) == 0U))) {
        return true;
    }

    head = p_ctx->evt_head;
    tail = rotaomc_read(p_ctx->evt_tail);
    if ((pkc == NULL) || (ki >= KBD_KEY_MAX) || ((head - tail) >= ADV_EVT_Q_LEN)) {
        rotaomc_write(p_ctx->fault, 1U);
        return false;
    }

    evt.code = pkc->code;
    evt.ki = ki;
    evt.act = ADV_EVT_DOWN;
    evt.flags = flags;
    evt.epoch = rotaomc_read(g_adv_epoch);
    p_ctx->evt_q[head & (ADV_EVT_Q_LEN - 1U)] = evt;
    rotaomc_write(p_ctx->evt_head, head + 1U);
    _notify_adv();
    return true;
}

/* core 投递抬起事件：普通键抬起对 combo/MT 无意义，直接丢弃；
 * ADV/WITHHELD 必须投递，否则输出无法释放。 */
bool keyadv_post_release(uint8_t ki, const rotkc_t *pkc, uint8_t flags)
{
    adv_evt_t evt;
    uint32_t head;
    uint32_t tail;
    adv_ctx_t *p_ctx = &adv_ctx;

    if (rotaomc_read(p_ctx->adv_alive) == 0U) {
        return true;
    }
    if (flags == 0U) {
        /* Normal releases are irrelevant to COMBO/MT: combo fallback is
         * triggered by the next normal press, MT permissive hold by a normal
         * press. Skipping them keeps the adv thread asleep. */
        return true;
    }

    head = p_ctx->evt_head;
    tail = rotaomc_read(p_ctx->evt_tail);
    if ((pkc == NULL) || (ki >= KBD_KEY_MAX) || ((head - tail) >= ADV_EVT_Q_LEN)) {
        rotaomc_write(p_ctx->fault, 1U);
        return false;
    }

    evt.code = pkc->code;
    evt.ki = ki;
    evt.act = ADV_EVT_UP;
    evt.flags = flags;
    evt.epoch = rotaomc_read(g_adv_epoch);
    p_ctx->evt_q[head & (ADV_EVT_Q_LEN - 1U)] = evt;
    rotaomc_write(p_ctx->evt_head, head + 1U);
    _notify_adv();
    return true;
}

/* adv 线程入队一个输出动作；真正的 keyref/keyrpt 在 core 上下文执行。 */
bool adv_act_down(const rotkc_t *pkc, uint16_t src)
{
    adv_act_t act;
    adv_ctx_t *p_ctx = &adv_ctx;
    uint32_t head = p_ctx->act_head;
    uint32_t tail = rotaomc_read(p_ctx->act_tail);

    if ((pkc == NULL) || ((head - tail) >= ADV_ACT_Q_LEN)) {
        rotaomc_write(p_ctx->fault, 1U);
        return false;
    }

    act.code = pkc->code;
    act.act = ADV_ACT_DOWN;
    act.epoch = p_ctx->epoch;
    act.src = src;
    p_ctx->act_q[head & (ADV_ACT_Q_LEN - 1U)] = act;
    rotaomc_write(p_ctx->act_head, head + 1U);
    return true;
}

/* adv 线程入队一个释放动作。 */
bool adv_act_up(const rotkc_t *pkc, uint16_t src)
{
    adv_act_t act;
    adv_ctx_t *p_ctx = &adv_ctx;
    uint32_t head = p_ctx->act_head;
    uint32_t tail = rotaomc_read(p_ctx->act_tail);

    if ((pkc == NULL) || ((head - tail) >= ADV_ACT_Q_LEN)) {
        rotaomc_write(p_ctx->fault, 1U);
        return false;
    }

    act.code = pkc->code;
    act.act = ADV_ACT_UP;
    act.epoch = p_ctx->epoch;
    act.src = src;
    p_ctx->act_q[head & (ADV_ACT_Q_LEN - 1U)] = act;
    rotaomc_write(p_ctx->act_head, head + 1U);
    return true;
}

/* 在 core 侧提前置 ctx_need：combo participant/MT 按下后，同一轮扫描里的
 * 下一个普通键不能被漏掉。SOCD/RS 不需要普通键事件流。 */
static void _ctx_hint(uint8_t ki, const rotkc_t *pkc, uint8_t flags)
{
    adv_ctx_t *p_ctx = &adv_ctx;
    if ((flags & ADV_EVT_F_WITHHELD) != 0U) {
        /* Combo participant: a following normal key must flush it.
         * SOCD/RS participants do not need the normal-key stream. */
        if (keyadv_key_owner(ki) == ADV_COMBO) {
            rotaomc_write(p_ctx->ctx_need, 1U);
        }
        return;
    }
    if ((pkc != NULL) && (pkc->ty == KCT_ADV) &&
        ((pkc->adv.sy == ADV_COMBO) || (pkc->adv.sy == ADV_MT))) {
        /* Set immediately so a second key in the same scan is not skipped
         * before the adv thread gets a chance to run. */
        rotaomc_write(p_ctx->ctx_need, 1U);
    }
}

/* 根据 combo pending / MT permissive pending 重新计算 ctx_need。 */
static void _ctx_refresh(void)
{
    bool need = false;

    if (keyadv_cfg_active()) {
        need = adv_combo_need_ctx() || adv_mt_need_ctx();
    }
    rotaomc_write(adv_ctx.ctx_need, need ? 1U : 0U);
}

static void _adv_reset_all(void)
{
    adv_combo_reset();
    adv_shortcut_reset();
    adv_replace_reset();
    adv_macro_reset();
    adv_mt_reset();
    adv_tgl_reset();
    adv_socd_reset();
    adv_rs_reset();
    /* feature 的 reset 只清各自全局状态；per-key union 统一在这里清。 */
    adv_key_reset_all();
    memset(adv_ctx.owner, ADV_OWNER_NONE, sizeof(adv_ctx.owner));
    _ctx_refresh();
}

/* 按下事件分发：ADV 按定义类型走 feature；WITHHELD 按 ownership 归属分发。 */
static bool _dispatch_down(const adv_evt_t *evt, uint32_t now)
{
    rotkc_t kc = { .code = evt->code };
    kadv_def_t def;
    adv_ctx_t *p_ctx = &adv_ctx;

    adv_mt_on_other_key(evt->ki, &kc, now);

    if ((evt->flags & ADV_EVT_F_ADV) != 0U) {
        if (!keyadv_def_get((uint8_t)kc.adv.co, (uint8_t)kc.adv.sy, &def)) {
            return false;
        }
        if (def.ty != ADV_COMBO) {
            adv_combo_flush(now);
        }
        switch (def.ty) {
            case ADV_COMBO:
                if (adv_combo_on_press(evt->ki, &kc, evt->flags, now)) {
                    p_ctx->owner[evt->ki] = ADV_COMBO;
                }
                break;
            case ADV_SHORTCUT:
                if (adv_shortcut_on_press(evt->ki, (uint8_t)kc.adv.co, now)) {
                    p_ctx->owner[evt->ki] = ADV_SHORTCUT;
                }
                break;
            case ADV_REPLACE:
                if (adv_replace_on_press(evt->ki, (uint8_t)kc.adv.co, now)) {
                    p_ctx->owner[evt->ki] = ADV_REPLACE;
                }
                break;
            case ADV_MACRO:
                if (adv_macro_on_press(evt->ki, (uint8_t)kc.adv.co, now)) {
                    p_ctx->owner[evt->ki] = ADV_MACRO;
                }
                break;
            case ADV_MT:
                if (adv_mt_on_press(evt->ki, (uint8_t)kc.adv.co, now)) {
                    p_ctx->owner[evt->ki] = ADV_MT;
                }
                break;
            case ADV_TGL:
                if (adv_tgl_on_press(evt->ki, (uint8_t)kc.adv.co, now)) {
                    p_ctx->owner[evt->ki] = ADV_TGL;
                }
                break;
            case ADV_SOCD:
            case ADV_RS:
                /* 双键规则由物理键 ownership 驱动，不通过 ADV 映射触发。 */
                break;
            default:
                break;
        }
    }
    else if ((evt->flags & ADV_EVT_F_WITHHELD) != 0U) {
        switch (keyadv_key_owner(evt->ki)) {
            case ADV_SOCD:
                /* 非参与者按下会让 pending combo 立即结算，后面不再可能凑齐。 */
                adv_combo_flush(now);
                if (adv_socd_on_press(evt->ki, &kc, now)) {
                    p_ctx->owner[evt->ki] = ADV_SOCD;
                }
                break;
            case ADV_RS:
                adv_combo_flush(now);
                if (adv_rs_on_press(evt->ki, &kc, now)) {
                    p_ctx->owner[evt->ki] = ADV_RS;
                }
                break;
            case ADV_COMBO:
            default:
                /* 位图过期（配置刚删除规则）时 combo 会按普通键回退输出。 */
                if (adv_combo_on_press(evt->ki, &kc, evt->flags, now)) {
                    p_ctx->owner[evt->ki] = ADV_COMBO;
                }
                break;
        }
    }
    else {
        adv_combo_flush(now);
    }

    return true;
}

/* 抬起事件分发：owner 记录按下时归属，避免切层后释放到错 feature。 */
static void _dispatch_up(const adv_evt_t *evt, uint32_t now)
{
    adv_ctx_t *p_ctx = &adv_ctx;
    uint8_t owner = p_ctx->owner[evt->ki];

    p_ctx->owner[evt->ki] = ADV_OWNER_NONE;
    switch (owner) {
        case ADV_COMBO:
            adv_combo_on_release(evt->ki, now);
            break;
        case ADV_SHORTCUT:
            adv_shortcut_on_release(evt->ki, now);
            break;
        case ADV_REPLACE:
            adv_replace_on_release(evt->ki, now);
            break;
        case ADV_MT:
            adv_mt_on_release(evt->ki, now);
            break;
        case ADV_TGL:
            adv_tgl_on_release(evt->ki, now);
            break;
        case ADV_SOCD:
            adv_socd_on_release(evt->ki, now);
            break;
        case ADV_RS:
            adv_rs_on_release(evt->ki, now);
            break;
        default:
            break;
    }

    adv_macro_on_release(evt->ki, now);
}

/* 取出事件队列并 dispatch；epoch 不匹配的事件直接丢弃。 */
static void _drain_events(uint32_t now)
{
    adv_ctx_t *p_ctx = &adv_ctx;
    uint32_t tail = p_ctx->evt_tail;
    uint32_t head = rotaomc_read(p_ctx->evt_head);

    while (tail != head) {
        adv_evt_t evt = p_ctx->evt_q[tail & (ADV_EVT_Q_LEN - 1U)];

        tail++;
        if (evt.epoch != p_ctx->epoch) {
            continue;
        }
        if (evt.act == ADV_EVT_DOWN) {
            (void)_dispatch_down(&evt, now);
        }
        else {
            _dispatch_up(&evt, now);
        }
    }
    rotaomc_write(p_ctx->evt_tail, tail);
}

/* 运行 combo/macro/MT/RS 定时器；next 返回最早 deadline。 */
static void _run_ticks(uint32_t now, uint32_t *next)
{
    (void)adv_combo_tick(now, next);
    (void)adv_macro_tick(now, next);
    (void)adv_mt_tick(now, next);
    (void)adv_rs_tick(now, next);
}

static bool _adv_busy(void)
{
    if (rotaomc_read(adv_ctx.cfg_req) != 0U) {
        return true;
    }
    return adv_combo_busy() || adv_mt_busy() || adv_macro_busy() || adv_rs_busy();
}

static void _thread_entry_adv(void *arg)
{
    (void)arg;
    adv_ctx_t *p_ctx = &adv_ctx;

    p_ctx->epoch = rotaomc_read(g_adv_epoch);
    keyadv_owns_build();
    _ctx_refresh();

    for (;;) {
        uint32_t now = (uint32_t)xTaskGetTickCount();
        uint32_t next = 0U;

        if (p_ctx->epoch != rotaomc_read(g_adv_epoch)) {
            p_ctx->epoch = rotaomc_read(g_adv_epoch);
            _adv_reset_all();
        }

        _drain_events(now);
        _run_ticks(now, &next);
        _ctx_refresh();

        if (rotaomc_read(p_ctx->cfg_req) != 0U) {
            uint32_t gen = rotaomc_read_seqcst(g_oba_cfg_gen);

            if ((gen & 1U) != 0U) {
                next = now + 1U;
            }
            else {
                rotaomc_write(p_ctx->cfg_req, 0U);
                keyadv_owns_build();
                _ctx_refresh();
            }
        }

        TickType_t wait;

        if (!_adv_busy()) {
            /* No pending timers and no configuration work: sleep until a key
             * event, a reload or a panic notification wakes us. */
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

/* 请求重新加载配置；adv 线程在安全点重建 ownership map。 */
void keyadv_reload(void)
{
    rotaomc_write(adv_ctx.cfg_req, 1U);
    _notify_adv();
}

/* 请求一次 panic；实际释放由 core 在 keyadv_apply_actions 中完成。 */
void keyadv_reset_request(void)
{
    rotaomc_write(adv_ctx.reset_req, 1U);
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

    if (!keyadv_oba_valid()) {
        printf(TAG "oba invalid, write defaults\r\n");
        keyadv_oba_load_defaults();
        result = db_update(DB_ITEM_OBA, DB_SAVE_TY_NOW);
        if (result != rotsta_success) {
            printf(TAG "oba default save failed: 0x%08x\r\n", (unsigned)result);
        }
    }

    return result;
}

/* 初始化高级键模块：清状态、注册 g_oba、创建 adv 线程。 */
rotsta_t keyadv_init(void)
{
    adv_ctx_t *p_ctx = &adv_ctx;
    memset(p_ctx->owner, ADV_OWNER_NONE, sizeof(p_ctx->owner));
    keyadv_owns_clear();

    p_ctx->evt_head = 0U;
    p_ctx->evt_tail = 0U;
    p_ctx->act_head = 0U;
    p_ctx->act_tail = 0U;
    p_ctx->act_seen = 0U;
    rotaomc_write(p_ctx->reset_req, 0U);
    rotaomc_write(p_ctx->fault, 0U);
    rotaomc_write(p_ctx->cfg_req, 0U);
    rotaomc_write(p_ctx->adv_alive, 0U);
    p_ctx->epoch = 0U;
    rotaomc_write(g_adv_epoch, 0U);

    _adv_reset_all();
    adv_out_reset();
    keyadv_owns_build();
    _ctx_refresh();

    if (NULL == thread_handle_adv) {
        if (pdPASS != xTaskCreate(_thread_entry_adv, "thread_adv", THREAD_STACK_ADV, NULL,
                                  THREAD_PRIORITY_ADV, &thread_handle_adv)) {
            thread_handle_adv = NULL;
            keyadv_owns_clear();
            printf(TAG "thread create failed\r\n");
            return rotsta_fail;
        }
    }
    rotaomc_write(p_ctx->adv_alive, 1U);

    return rotsta_success;
}
