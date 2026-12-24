/**
 * @Author:
 * @Brief:  Combo.
 * @Date:   2024/07/02
 */
#include "keyadv_int.h"
#include "keysnap.h"

/* 组合键每个参与键的状态：
 * PENDING      已按下，等待凑齐/超时
 * FALLBACK_HELD 已回退为普通键，键仍按住
 * PASS_HELD    组合键已激活，本键透传并等抬起
 * CONSUMED     本键已被组合键消费
 * TAP_UP       已回退输出 down，等待一个 tap_hold 后再补 up
 */
#define C_NONE          (0U)
#define C_PENDING       (1U)
#define C_FALLBACK_HELD (2U)
#define C_PASS_HELD     (3U)
#define C_CONSUMED      (4U)
#define C_TAP_UP        (5U)

#define PEND_WORDS ((KBD_KEY_MAX + 31U) / 32U)

/*
 * 组合键全局状态。per-key 的 state/down/code/tap_up_tick 在 adv_keys[] union 中；
 * 这里只保留“跨键”的判定信息：
 * - pend[]/pend_cnt/pend_first：当前待判定键集合与最早按下时间；
 * - active/chord_*：已触发的组合键输出，以及最小 hold 时间。
 */
typedef struct {
    uint32_t pend[PEND_WORDS];
    uint32_t pend_first;
    int32_t  active;            /* 当前激活的 combo 槽位，-1 表示无 */
    rotkc_t  chord[ADV_CHORD_MAX];
    uint32_t chord_down_tick;   /* 组合键按下 tick，用于最小 hold */
    uint32_t chord_up_tick;     /* one-shot/最短 hold 的释放 tick */
    uint16_t chord_hold_ms;     /* 当前 chord 的最短保持时间（按下时保存） */
    uint8_t  chord_down;        /* 组合键输出是否仍按住 */
    uint8_t  chord_oneshot;     /* one-shot：自动释放 */
    uint8_t  chord_n;           /* chord[] 有效数量 */
    uint8_t  pend_cnt;
} combo_ctx_t;

static combo_ctx_t combo_ctx;

static void _chord_up(void);

/* 更新 next 为更早的 deadline；0 表示未设置。 */
static void _next_at(uint32_t when, uint32_t *next)
{
    if ((*next == 0U) || ((int32_t)(when - *next) < 0)) {
        *next = when;
    }
}

/* pending 位图按物理键索引；pend_cnt 维护总数量。 */
static bool _pend_test(uint8_t ki)
{
    return (combo_ctx.pend[ki >> 5] & (1UL << (ki & 31U))) != 0UL;
}

static void _pend_set(uint8_t ki)
{
    if (!_pend_test(ki)) {
        combo_ctx.pend[ki >> 5] |= (1UL << (ki & 31U));
        combo_ctx.pend_cnt++;
    }
}

static void _pend_clr(uint8_t ki)
{
    if (_pend_test(ki)) {
        combo_ctx.pend[ki >> 5] &= ~(1UL << (ki & 31U));
        if (combo_ctx.pend_cnt > 0U) {
            combo_ctx.pend_cnt--;
        }
    }
}

static void _pend_clear(void)
{
    memset(combo_ctx.pend, 0, sizeof(combo_ctx.pend));
    combo_ctx.pend_cnt = 0U;
    combo_ctx.pend_first = 0U;
}

/* 判断 ki 是否属于某个 combo 定义；用于校验 ownership map 是否过期。 */
static bool _key_in_def(const kadv_combo_t *p_def, uint8_t ki)
{
    uint8_t n = p_def->n;

    if (n > ADV_COMBO_KEY_MAX) {
        n = ADV_COMBO_KEY_MAX;
    }
    for (uint8_t i = 0U; i < n; i++) {
        if (p_def->keys[i] == ki) {
            return true;
        }
    }
    return false;
}

/* 查找包含 ki 的第一个 combo 并返回其 tap_hold 时间。 */
static bool _key_combo_hold(uint8_t ki, uint16_t *p_hold)
{
    uint16_t cursor = 0U;
    kadv_combo_t def;

    while (keyadv_slot_iter(ADV_COMBO, &cursor, NULL, &def)) {
        if (_key_in_def(&def, ki)) {
            if (p_hold != NULL) {
                *p_hold = adv_eff_hold_ms(def.tap_hold_ms);
            }
            return true;
        }
    }
    return false;
}

static bool _def_touches_pending(const kadv_combo_t *p_def)
{
    uint8_t n = p_def->n;

    if (n > ADV_COMBO_KEY_MAX) {
        n = ADV_COMBO_KEY_MAX;
    }
    for (uint8_t i = 0U; i < n; i++) {
        uint8_t ki = p_def->keys[i];

        if ((ki < KBD_KEY_MAX) && _pend_test(ki)) {
            return true;
        }
    }
    return false;
}

/* 输出组合键 chord；若上一个 chord 还在最短 hold 中，先补 up。 */
static void _chord_down(const kadv_combo_t *p_def, uint32_t now)
{
    combo_ctx_t *p_ctx = &combo_ctx;
    uint8_t n = p_def->out_n;

    /* A previous chord may still be waiting for its minimum-hold release.
     * Flush it before overwriting the chord state, otherwise its codes could
     * stay logically pressed forever. */
    if ((p_ctx->chord_down != 0U) || (p_ctx->chord_up_tick != 0U)) {
        p_ctx->chord_up_tick = 0U;
        _chord_up();
    }

    if (n > ADV_CHORD_MAX) {
        n = ADV_CHORD_MAX;
    }
    p_ctx->chord_n = n;
    p_ctx->chord_down = 1U;
    p_ctx->chord_oneshot = (p_def->flags & ADV_COMBO_F_ONESHOT) != 0U;
    p_ctx->chord_hold_ms = adv_eff_hold_ms(p_def->tap_hold_ms);
    p_ctx->chord_down_tick = now;
    p_ctx->chord_up_tick = 0U;

    for (uint8_t i = 0U; i < n; i++) {
        p_ctx->chord[i] = p_def->out[i];
        (void)adv_out_down(&p_ctx->chord[i]);
    }

    if (p_ctx->chord_oneshot) {
        p_ctx->chord_up_tick = now + p_ctx->chord_hold_ms;
    }
}

/* 释放 chord 输出；one-shot 和最短 hold 都通过 chord_up_tick 走到这里。 */
static void _chord_up(void)
{
    combo_ctx_t *p_ctx = &combo_ctx;

    if (p_ctx->chord_down == 0U) {
        p_ctx->chord_up_tick = 0U;
        return;
    }
    for (uint8_t i = p_ctx->chord_n; i > 0U; i--) {
        (void)adv_out_up(&p_ctx->chord[i - 1U]);
    }
    p_ctx->chord_down = 0U;
    p_ctx->chord_up_tick = 0U;
}

/* 组合键参与键松开：满足最短 hold 后释放，否则延迟到 chord_up_tick。 */
static void _chord_release(uint32_t now)
{
    combo_ctx_t *p_ctx = &combo_ctx;

    if (p_ctx->chord_down == 0U) {
        p_ctx->chord_up_tick = 0U;
        return;
    }
    if ((uint32_t)(now - p_ctx->chord_down_tick) < p_ctx->chord_hold_ms) {
        p_ctx->chord_up_tick = p_ctx->chord_down_tick + p_ctx->chord_hold_ms;
    }
    else {
        _chord_up();
    }
}

/* 回退单个 pending 键：输出 down，按住则进 FALLBACK_HELD，
 * 已松开则进 TAP_UP，等待 tap_hold 后补 up。 */
static void _flush_one(uint8_t ki, uint32_t now)
{
    keyadv_sta_combo_t *p_combo = &keyadv_sta[ki].u.combo;
    uint8_t state = p_combo->state;
    uint32_t code = p_combo->code;

    _pend_clr(ki);
    if (state != C_PENDING) {
        p_combo->state = C_NONE;
        return;
    }
    if (code == 0U) {
        /* pending 输入码正常已保存在 union 中；这里仅作为异常情况的兜底。 */
        code = keysnap_peek(ki);
    }
    if (code == 0U) {
        p_combo->state = C_NONE;
        return;
    }

    rotkc_t kc = { .code = code };

    (void)adv_out_down(&kc);
    if (p_combo->down != 0U) {
        p_combo->state = C_FALLBACK_HELD;
    }
    else {
        p_combo->state = C_TAP_UP;
        p_combo->tap_up_tick = now + adv_eff_hold_ms(p_combo->hold_ms);
        p_combo->code = code;
    }
}

/* 回退全部 pending 键。 */
static void _flush_pending(uint32_t now)
{
    for (uint8_t ki = 0U; ki < KBD_KEY_MAX; ki++) {
        if (_pend_test(ki)) {
            _flush_one(ki, now);
        }
    }
    _pend_clear();
}

/* 触发组合键：非 winner 的 pending 键先回退，winner 键标记 CONSUMED，
 * 然后输出 chord。 */
static bool _trigger(uint16_t idx, const kadv_combo_t *p_def, uint32_t now)
{
    uint8_t n = p_def->n;

    if (n > ADV_COMBO_KEY_MAX) {
        n = ADV_COMBO_KEY_MAX;
    }

    /* Pending keys that are not part of the winner fall back immediately. */
    for (uint8_t ki = 0U; ki < KBD_KEY_MAX; ki++) {
        if (_pend_test(ki) && !_key_in_def(p_def, ki)) {
            _flush_one(ki, now);
        }
    }
    _pend_clear();

    for (uint8_t i = 0U; i < n; i++) {
        uint8_t ki = p_def->keys[i];

        if (ki < KBD_KEY_MAX) {
            keyadv_sta[ki].u.combo.state = C_CONSUMED;
        }
    }

    combo_ctx.active = (int32_t)idx;
    _chord_down(p_def, now);
    return true;
}

/* 在所有 combo 定义中找“当前 pending 键最多、且槽位最小”的 winner。 */
static bool _try_trigger(uint32_t now)
{
    int32_t best = -1;
    uint16_t best_idx = 0U;
    uint8_t best_n = 0U;
    kadv_combo_t best_def = {0};
    uint16_t cursor = 0U;
    uint16_t idx = 0U;
    kadv_combo_t def;

    if ((combo_ctx.active >= 0) || (combo_ctx.pend_cnt == 0U)) {
        return false;
    }

    while (keyadv_slot_iter(ADV_COMBO, &cursor, &idx, &def)) {
        uint32_t term;

        if ((def.n < 2U) || (def.n > ADV_COMBO_KEY_MAX)) {
            continue;
        }
        term = adv_eff_term_ms(def.term_ms);
        if ((uint32_t)(now - combo_ctx.pend_first) >= term) {
            continue;
        }
        if (def.n < best_n) {
            continue;
        }
        if ((def.n == best_n) && (best >= 0) && (idx >= best_idx)) {
            continue;
        }

        bool ok = true;

        for (uint8_t k = 0U; k < def.n; k++) {
            uint8_t ki = def.keys[k];

            if ((ki >= KBD_KEY_MAX) || !_pend_test(ki) || (keyadv_sta[ki].u.combo.down == 0U)) {
                ok = false;
                break;
            }
        }
        if (ok) {
            best = (int32_t)idx;
            best_idx = idx;
            best_n = def.n;
            best_def = def;
        }
    }

    if (best < 0) {
        return false;
    }
    return _trigger(best_idx, &best_def, now);
}

/* 按下处理：ADV 映射或 core withhold 的普通键都进入这里。
 * combo 已激活时透传非 ADV 键；否则加入 pending 并尝试触发。 */
static bool adv_combo_on_press(uint8_t ki, const rotkc_t *pkc, uint8_t flags, uint32_t now)
{
    combo_ctx_t *p_ctx = &combo_ctx;
    keyadv_sta_combo_t *p_combo;
    kadv_combo_t def;
    uint32_t code = pkc->code;
    uint16_t hold_ms = (uint16_t)ADV_TAP_HOLD_MS;

    if (ki >= KBD_KEY_MAX) {
        return false;
    }
    p_combo = &keyadv_sta[ki].u.combo;

    if (p_ctx->active >= 0) {
        /* A combo is active: pass this key through and swallow its release. */
        uint32_t pass_code = ((flags & ADV_EVT_F_ADV) != 0U) ? 0U : code;

        p_combo->down = 1U;
        p_combo->state = C_PASS_HELD;
        p_combo->code = pass_code;
        if (pass_code != 0U) {
            rotkc_t kc = { .code = pass_code };
            (void)adv_out_down(&kc);
        }
        return true;
    }

    if ((flags & ADV_EVT_F_ADV) != 0U) {
        uint16_t idx = pkc->adv.idx;

        if (!keyadv_slot_read(ADV_COMBO, idx, &def) || !_key_in_def(&def, ki)) {
            return false;
        }
        p_combo->down = 1U;
        code = 0U;
        hold_ms = adv_eff_hold_ms(def.tap_hold_ms);
    }
    else {
        if (!_key_combo_hold(ki, &hold_ms)) {
            /* Stale ownership map: core withheld a key that no combo owns. */
            p_combo->down = 1U;
            p_combo->code = code;
            p_combo->state = C_PASS_HELD;
            rotkc_t kc = { .code = code };
            (void)adv_out_down(&kc);
            return true;
        }
        p_combo->down = 1U;
    }

    if (p_combo->state == C_TAP_UP) {
        rotkc_t kc = { .code = p_combo->code };
        (void)adv_out_up(&kc);
        p_combo->state = C_NONE;
    }
    if (p_combo->state != C_NONE) {
        return true;
    }

    p_combo->state = C_PENDING;
    p_combo->code = code;
    p_combo->hold_ms = hold_ms;
    _pend_set(ki);
    if (p_ctx->pend_cnt == 1U) {
        p_ctx->pend_first = now;
    }

    (void)_try_trigger(now);
    return true;
}

/* 抬起处理：pending 键在最后一个键松开时整体回退；已输出的键补 up。 */
static void adv_combo_on_release(uint8_t ki, uint32_t now)
{
    combo_ctx_t *p_ctx = &combo_ctx;
    keyadv_sta_combo_t *p_combo;

    if (ki >= KBD_KEY_MAX) {
        return;
    }
    p_combo = &keyadv_sta[ki].u.combo;
    p_combo->down = 0U;

    switch (p_combo->state) {
        case C_PENDING: {
            bool other_down = false;

            for (uint8_t i = 0U; i < KBD_KEY_MAX; i++) {
                if ((i != ki) && _pend_test(i) && (keyadv_sta[i].u.combo.down != 0U)) {
                    other_down = true;
                    break;
                }
            }
            if (!other_down) {
                _flush_pending(now);
            }
            break;
        }

        case C_FALLBACK_HELD:
        case C_PASS_HELD: {
            if (p_combo->code != 0U) {
                rotkc_t kc = { .code = p_combo->code };
                (void)adv_out_up(&kc);
            }
            p_combo->state = C_NONE;
            p_combo->code = 0U;
            break;
        }

        case C_CONSUMED:
            if (p_ctx->active >= 0) {
                _chord_release(now);
                p_ctx->active = -1;
            }
            p_combo->state = C_NONE;
            break;

        case C_TAP_UP:
        case C_NONE:
        default:
            break;
    }
}

/* 统一事件入口：ADV 映射或 core withhold 的普通键都从这里进入 combo。 */
void adv_combo_evt(keyadv_sta_t *p_st, const adv_evt_t *evt, const rotkc_t *pkc, uint32_t now)
{
    (void)p_st;
    if (evt->act == ADV_EVT_DOWN) {
        (void)adv_combo_on_press(evt->ki, pkc, evt->flags, now);
    }
    else {
        adv_combo_on_release(evt->ki, now);
    }
}

/* 普通键按下/非 combo ADV 按下时，立即结束 pending，避免按住不放。 */
void adv_combo_flush(uint32_t now)
{
    if (combo_ctx.pend_cnt != 0U) {
        _flush_pending(now);
    }
}

/* 定时器：pending 超时回退、TAP_UP 补 up、chord one-shot/最短 hold 释放。 */
bool adv_combo_tick(uint32_t now, uint32_t *next)
{
    combo_ctx_t *p_ctx = &combo_ctx;

    if (p_ctx->pend_cnt != 0U) {
        uint16_t cursor = 0U;
        kadv_combo_t def;
        bool any_def = false;
        bool viable = false;

        while (keyadv_slot_iter(ADV_COMBO, &cursor, NULL, &def)) {
            uint32_t expiry;

            if (!_def_touches_pending(&def)) {
                continue;
            }
            any_def = true;
            expiry = p_ctx->pend_first + adv_eff_term_ms(def.term_ms);
            if ((int32_t)(now - expiry) < 0) {
                viable = true;
                _next_at(expiry, next);
            }
        }
        if (!any_def) {
            uint32_t expiry = p_ctx->pend_first + (uint32_t)ADV_COMBO_TERM_MS;

            viable = ((int32_t)(now - expiry) < 0);
            if (viable) {
                _next_at(expiry, next);
            }
        }
        if (!viable) {
            _flush_pending(now);
        }
    }

    for (uint8_t ki = 0U; ki < KBD_KEY_MAX; ki++) {
        keyadv_sta_t *p_sta =  &keyadv_sta[ki];
        keyadv_sta_combo_t *p_combo = &p_sta->u.combo;

        if ((p_sta->sty == ADV_COMBO) && (p_combo->state == C_TAP_UP)) {
            if ((int32_t)(now - p_combo->tap_up_tick) >= 0) {
                rotkc_t kc = { .code = p_combo->code };
                (void)adv_out_up(&kc);
                p_combo->state = C_NONE;
                p_combo->code = 0U;
            }
            else {
                _next_at(p_combo->tap_up_tick, next);
            }
        }
    }

    if (p_ctx->chord_up_tick != 0U) {
        if ((int32_t)(now - p_ctx->chord_up_tick) >= 0) {
            _chord_up();
            p_ctx->active = -1;
        }
        else {
            _next_at(p_ctx->chord_up_tick, next);
        }
    }

    return true;
}

/* 是否仍有 combo 定时器/未完成输出；决定 adv 线程是否可阻塞。 */
bool adv_combo_busy(void)
{
    combo_ctx_t *p_ctx = &combo_ctx;

    if ((p_ctx->pend_cnt != 0U) || (p_ctx->chord_up_tick != 0U)) {
        return true;
    }
    for (uint8_t ki = 0U; ki < KBD_KEY_MAX; ki++) {
        keyadv_sta_t *p_sta = &keyadv_sta[ki];
        keyadv_sta_combo_t *p_combo = &p_sta->u.combo;
        if ((p_sta->sty == ADV_COMBO) && (p_combo->state == C_TAP_UP)) {
            return true;
        }
    }
    return false;
}

/* 只有仍有 pending 键时才需要普通键上下文（下一个普通键按下会 flush）。 */
bool adv_combo_ctx(void)
{
    /* Normal key events are only needed while a combo is still undecided:
     * any other key press flushes the pending participants immediately. */
    return combo_ctx.pend_cnt != 0U;
}

/**
 * @Brief:  在 union 被其他 feature 复用前，取消本键的 combo 状态。
 * @Note:   主要处理 C_TAP_UP（输出已 down、等 tick 再 up）和
 *          C_FALLBACK_HELD/C_PASS_HELD；pending 只清位图，不产生输出。
 */
void adv_combo_cancel_key(keyadv_sta_t *p_st, uint8_t ki)
{
    combo_ctx_t *p_ctx = &combo_ctx;
    keyadv_sta_combo_t *p_combo;
    uint8_t state;

    if (ki >= KBD_KEY_MAX) {
        return;
    }
    p_combo = &p_st->u.combo;
    state = p_combo->state;
    if ((state == C_FALLBACK_HELD) || (state == C_PASS_HELD) || (state == C_TAP_UP)) {
        if (p_combo->code != 0U) {
            rotkc_t kc = { .code = p_combo->code };
            (void)adv_out_up(&kc);
        }
    }
    else if (state == C_CONSUMED) {
        if (p_ctx->active >= 0) {
            _chord_up();
            p_ctx->active = -1;
        }
    }
    _pend_clr(ki);
    p_combo->state = C_NONE;
    p_combo->code = 0U;
    p_combo->down = 0U;
}

/* 复位 combo 全局状态；per-key union 由 adv_key_reset_all() 统一清。 */
void adv_combo_rst(void)
{
    combo_ctx_t *p_ctx = &combo_ctx;

    _pend_clear();
    p_ctx->active = -1;
    p_ctx->chord_hold_ms = 0U;
    p_ctx->chord_n = 0U;
    p_ctx->chord_down = 0U;
    p_ctx->chord_oneshot = 0U;
    p_ctx->chord_down_tick = 0U;
    p_ctx->chord_up_tick = 0U;
    memset(p_ctx->chord, 0, sizeof(p_ctx->chord));
}
