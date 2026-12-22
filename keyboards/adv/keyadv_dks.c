/**
 * @Brief:  DKS（Dynamic Keystroke）：参考量产 sk_dks.c 的四阶段动态键程。
 * @Note:   - 两个深度阈值：top_depth（起始/完全释放）、bot_depth（触底/抬起）；
 *          - 最多 8 个键码，每个键码用 8 bit 事件掩码绑定到 4 个动作阶段：
 *            bit(2*a)=阶段 a 按下(U2D)，bit(2*a+1)=阶段 a 抬起(D2U)；
 *          - 阶段0 按下初段、阶段1 按下触底、阶段2 抬起初段、阶段3 完全释放；
 *          - 每个阶段的按下/抬起位独立生效；某阶段出现按下时会自动抬起该行之前
 *            按下但未抬起的键码（如链式事件 down0/down1/up2 在阶段1先抬起阶段0
 *            的键码再按下阶段1的键码），抬起位只释放当前按住的键码；
 *          - 一次按压周期结束时兜底释放仍未抬起的所有行，避免卡键；
 *          - 所有输出事件进入队列，按 5ms（不同键）/8ms（同键）间隔依次派发，
 *            避免快速连发被主机合并丢键。
 */
#include "keyadv_int.h"
#include "keyevt.h"
#include "keyaxis.h"

#define DKS_PH_IDLE   (0U)
#define DKS_PH_ACTIVE (1U)

#define DKS_Q_LEN         (128U)
#define DKS_Q_MASK        (DKS_Q_LEN - 1U)
#define DKS_PACE_DIFF_MS  (5U)
#define DKS_PACE_SAME_MS  (8U)

typedef struct {
    rotkc_t code;
    uint8_t down;
    uint8_t rsv[3];
} dks_q_item_t;

_Static_assert(sizeof(dks_q_item_t) == 8U, "dks_q_item_t must be 8 bytes");

typedef struct {
    dks_q_item_t q[DKS_Q_LEN];
    uint8_t  head;
    uint8_t  tail;
    uint8_t  count;
    uint8_t  last_valid;
    uint32_t last_code;
    uint32_t last_tick;
} adv_dks_ctx_t;

static adv_dks_ctx_t dks_ctx;

static int32_t _dks_depth(uint8_t ki)
{
    float df;
    keyevt_t *p_evt = &g_keyevt[ki];

    if (ki >= KBD_KEY_MAX) {
        return 0;
    }
    df = p_evt->d;
    return (df > 0.0f) ? (int32_t)(df + 0.5f) : 0;
}

static void _next_at(uint32_t when, uint32_t *next)
{
    if ((when == 0U) || ((*next == 0U) || ((int32_t)(when - *next) < 0))) {
        *next = when;
    }
}

/* 按当前轴体实际行程限制阈值（对应量产 dks_scale_update 的运行时约束）。 */
static void _dks_clamp_depth(uint8_t ki, const kadv_dks_t *slot, keyadv_sta_dks_t *p_dks)
{
    const keyaxis_para_t *p_axis = (const keyaxis_para_t *)g_keyevt[ki].axis;
    uint32_t travel = KAXIS_STROKE_MAX;
    uint32_t top = slot->top_depth;
    uint32_t bot = slot->bot_depth;

    if ((p_axis != NULL) && (p_axis->t2b_dst >= 200.0f)) {
        travel = (uint32_t)(p_axis->t2b_dst + 0.5f);
    }
    if (top > (travel - 100U)) {
        top = travel - 100U;
    }
    if (top < 100U) {
        top = 100U;
    }
    if (bot > travel) {
        bot = travel;
    }
    if (bot < (top + 100U)) {
        bot = top + 100U;
    }
    if (bot > travel) {
        bot = travel;
    }
    p_dks->top_depth = (uint16_t)top;
    p_dks->bot_depth = (uint16_t)bot;
}

static void _dks_q_push(const rotkc_t *pkc, bool down)
{
    adv_dks_ctx_t *p_ctx = &dks_ctx;
    dks_q_item_t *p_item;

    if (p_ctx->count >= DKS_Q_LEN) {
        return;
    }
    p_item = &p_ctx->q[p_ctx->tail];
    p_item->code = *pkc;
    p_item->down = down ? 1U : 0U;
    memset(p_item->rsv, 0, sizeof(p_item->rsv));
    p_ctx->tail = (uint8_t)((p_ctx->tail + 1U) & DKS_Q_MASK);
    p_ctx->count++;
}

static uint32_t _dks_gap_ms(const adv_dks_ctx_t *p_ctx, const dks_q_item_t *p_item)
{
    if (p_ctx->last_valid == 0U) {
        return 0U;
    }
    return (p_item->code.code == p_ctx->last_code) ? DKS_PACE_SAME_MS : DKS_PACE_DIFF_MS;
}

/* 派发队首事件；队列未清空时通过 next 返回下一次最早可派发时间。 */
bool adv_dks_tick(uint32_t now, uint32_t *next)
{
    adv_dks_ctx_t *p_ctx = &dks_ctx;
    dks_q_item_t item;
    uint32_t gap;

    if (p_ctx->count == 0U) {
        return false;
    }
    gap = _dks_gap_ms(p_ctx, &p_ctx->q[p_ctx->head]);
    if ((gap != 0U) && ((uint32_t)(now - p_ctx->last_tick) < gap)) {
        _next_at(p_ctx->last_tick + gap, next);
        return true;
    }

    item = p_ctx->q[p_ctx->head];
    p_ctx->head = (uint8_t)((p_ctx->head + 1U) & DKS_Q_MASK);
    p_ctx->count--;
    if (item.down != 0U) {
        (void)adv_out_down(&item.code);
    }
    else {
        (void)adv_out_up(&item.code);
    }
    p_ctx->last_code = item.code.code;
    p_ctx->last_tick = now;
    p_ctx->last_valid = 1U;

    if (p_ctx->count != 0U) {
        uint32_t next_gap = _dks_gap_ms(p_ctx, &p_ctx->q[p_ctx->head]);

        _next_at(now + next_gap, next);
    }
    return true;
}

bool adv_dks_busy(void)
{
    return dks_ctx.count != 0U;
}

void adv_dks_rst(void)
{
    memset(&dks_ctx, 0, sizeof(dks_ctx));
}

static void _dks_state_reset(keyadv_sta_t *p_st)
{
    memset(&p_st->u.dks, 0, sizeof(p_st->u.dks));
    p_st->phase = DKS_PH_IDLE;
    p_st->deadline = 0U;
}

/* 强制释放本键仍按下的行（如层切换/重映射/异常清理）。 */
static void _dks_force_release(keyadv_sta_t *p_st)
{
    keyadv_sta_dks_t *p_dks = &p_st->u.dks;

    if (p_dks->down_mask != 0U) {
        for (uint8_t row = 0U; row < KBD_ADV_DKS_KEY_MAX; row++) {
            uint8_t bit = (uint8_t)(1U << row);
            const rotkc_t *pkc = &p_dks->key_code[row];

            if ((p_dks->down_mask & bit) == 0U) {
                continue;
            }
            if (pkc->code != 0U) {
                _dks_q_push(pkc, false);
            }
            p_dks->down_mask &= (uint8_t)~bit;
        }
    }
    _dks_state_reset(p_st);
}

/* 生成一行键码的按下/抬起事件；按 down_mask 去重，避免重复按下/抬起。 */
static void _dks_emit_row(keyadv_sta_t *p_st, uint8_t row, const rotkc_t *pkc, bool down)
{
    keyadv_sta_dks_t *p_dks = &p_st->u.dks;
    uint8_t bit = (uint8_t)(1U << row);

    if (down) {
        if ((p_dks->down_mask & bit) != 0U) {
            return;
        }
        p_dks->down_mask |= bit;
    }
    else {
        if ((p_dks->down_mask & bit) == 0U) {
            return;
        }
        p_dks->down_mask &= (uint8_t)~bit;
    }
    _dks_q_push(pkc, down);
}

/* 向前查找最近一个“只按下未配置抬起”的阶段（量产 dks_key_find_is_d2u_action）。 */
static bool _dks_find_prev_press_only(uint8_t ev, int8_t act)
{
    for (int8_t a = act; a >= 0; a--) {
        bool u2d = (ev & (1U << (a * 2))) != 0U;
        bool d2u = (ev & (1U << (a * 2 + 1))) != 0U;

        if (u2d && !d2u) {
            return true;
        }
        if (u2d && d2u) {
            return false;
        }
    }
    return false;
}

/* 当前阶段触发时，是否需要抬起该行之前保持按下的键码。 */
static bool _dks_prev_held(uint8_t ev, uint8_t act)
{
    bool cur_u2d = (ev & (1U << (act * 2U))) != 0U;

    if (act == 0U) {
        return false;
    }
    if (!((act != 0U && cur_u2d) || (act == 3U))) {
        return false;
    }
    return _dks_find_prev_press_only(ev, (int8_t)act - 1);
}

/* 触发一个动作阶段（0..3）。 */
static void _dks_push_action(keyadv_sta_t *p_st, uint8_t act)
{
    keyadv_sta_dks_t *p_dks = &p_st->u.dks;

    for (uint8_t row = 0U; row < KBD_ADV_DKS_KEY_MAX; row++) {
        uint8_t ev = p_dks->key_event[row].buffer;
        const rotkc_t *pkc = &p_dks->key_code[row];

        if ((ev == 0U) || (pkc->code == 0U)) {
            continue;
        }
        switch (act) {
            case 0U:
                if ((ev & 0x01U) != 0U) {
                    _dks_emit_row(p_st, row, pkc, true);
                }
                if ((ev & 0x02U) != 0U) {
                    _dks_emit_row(p_st, row, pkc, false);
                }
                break;

            case 1U:
            case 2U:
                if (_dks_prev_held(ev, act)) {
                    _dks_emit_row(p_st, row, pkc, false);
                }
                if ((ev & (1U << (act * 2U))) != 0U) {
                    _dks_emit_row(p_st, row, pkc, true);
                }
                if ((ev & (1U << (act * 2U + 1U))) != 0U) {
                    _dks_emit_row(p_st, row, pkc, false);
                }
                break;

            case 3U:
                if (_dks_prev_held(ev, 3U)) {
                    _dks_emit_row(p_st, row, pkc, false);
                }
                if ((ev & (1U << 6)) != 0U) {
                    _dks_emit_row(p_st, row, pkc, true);
                }
                if ((ev & (1U << 7)) != 0U) {
                    _dks_emit_row(p_st, row, pkc, false);
                }
                break;

            default:
                break;
        }
    }
}

/* 一次按压周期结束（阶段3触发后）。 */
static void _dks_finish(keyadv_sta_t *p_st, uint8_t ki, uint32_t now)
{
    keyadv_sta_dks_t *p_dks = &p_st->u.dks;

    (void)ki;
    (void)now;
    if (p_dks->active == 0U) {
        return;
    }
    if (p_dks->bottom != 0U) {
        _dks_push_action(p_st, 2U);
        p_dks->bottom = 0U;
    }
    _dks_push_action(p_st, 3U);
    /* 配置异常时兜底释放仍未抬起的行，避免卡键 */
    if (p_dks->down_mask != 0U) {
        for (uint8_t row = 0U; row < KBD_ADV_DKS_KEY_MAX; row++) {
            uint8_t bit = (uint8_t)(1U << row);
            const rotkc_t *pkc = &p_dks->key_code[row];

            if ((p_dks->down_mask & bit) == 0U) {
                continue;
            }
            if (pkc->code != 0U) {
                _dks_q_push(pkc, false);
            }
            p_dks->down_mask &= (uint8_t)~bit;
        }
    }
    p_dks->active = 0U;
    p_st->phase = DKS_PH_IDLE;
    p_st->deadline = 0U;
}

void adv_dks_evt(keyadv_sta_t *p_st, const adv_evt_t *evt, const rotkc_t *p_kc, uint32_t now)
{
    uint8_t ki = evt->ki;
    bool pressed = (evt->act == ADV_EVT_DOWN);
    uint32_t phc = evt->phc;
    keyadv_sta_dks_t *p_dks = &p_st->u.dks;
    uint8_t idx;
    kadv_dks_t slot;
    bool any = false;

    (void)phc;
    if (!pressed) {
        if (p_dks->active != 0U) {
            _dks_finish(p_st, ki, now);
        }
        return;
    }

    if (p_dks->active != 0U) {
        _dks_force_release(p_st);
    }
    idx = (uint8_t)p_kc->adv.co;
    if ((idx >= KBD_ADV_DKS_MAX) || !keyadv_slot_read(ADV_DKS, idx, &slot)) {
        _dks_state_reset(p_st);
        return;
    }

    memset(p_dks, 0, sizeof(*p_dks));
    _dks_clamp_depth(ki, &slot, p_dks);
    for (uint8_t i = 0U; i < KBD_ADV_DKS_KEY_MAX; i++) {
        p_dks->key_code[i] = slot.key_code[i];
        p_dks->key_event[i] = slot.key_event[i];
        if ((slot.key_code[i].code != 0U) && (slot.key_event[i].buffer != 0U)) {
            any = true;
        }
    }
    if (!any) {
        _dks_state_reset(p_st);
        return;
    }

    p_dks->active = 1U;
    p_st->phase = DKS_PH_ACTIVE;
    p_st->deadline = now + 1U;
    _dks_push_action(p_st, 0U);

    /* 线程处理事件时若已压到触底，立即补阶段1，避免快速按压丢事件 */
    if (_dks_depth(ki) >= (int32_t)p_dks->bot_depth) {
        p_dks->bottom = 1U;
        _dks_push_action(p_st, 1U);
    }
}

void adv_dks_to(keyadv_sta_t *p_st, uint8_t ki, uint32_t now)
{
    keyadv_sta_dks_t *p_dks = &p_st->u.dks;
    int32_t depth;
    int32_t rel_top;

    if (p_st->phase != DKS_PH_ACTIVE) {
        p_st->deadline = 0U;
        return;
    }
    depth = _dks_depth(ki);
    rel_top = (p_dks->top_depth > 100U) ? (int32_t)(p_dks->top_depth - 100U) : 0;

    if (p_dks->bottom == 0U) {
        if (depth >= (int32_t)p_dks->bot_depth) {
            p_dks->bottom = 1U;
            _dks_push_action(p_st, 1U);
        }
    }
    else if (depth < (int32_t)p_dks->bot_depth) {
        p_dks->bottom = 0U;
        _dks_push_action(p_st, 2U);
    }

    if (depth <= rel_top) {
        _dks_finish(p_st, ki, now);
        return;
    }
    p_st->deadline = now + 1U;
}

void adv_dks_clr(keyadv_sta_t *p_st, uint8_t ki)
{
    (void)ki;
    _dks_force_release(p_st);
}
