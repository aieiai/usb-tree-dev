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
    uint8_t  pend_cnt;
    uint32_t pend_first;

    int16_t  active;            /* 当前激活的 combo 槽位，-1 表示无 */
    uint8_t  chord_n;           /* chord[] 有效数量 */
    uint8_t  chord_down;        /* 组合键输出是否仍按住 */
    uint8_t  chord_oneshot;     /* one-shot：自动释放 */
    uint32_t chord_down_tick;   /* 组合键按下 tick，用于最小 hold */
    uint32_t chord_up_tick;     /* one-shot/最短 hold 的释放 tick */
    rotkc_t  chord[ADV_CHORD_MAX];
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
static bool _key_in_def(const kadv_def_t *p_def, uint8_t ki)
{
    uint8_t n = p_def->u.combo.n;

    if (n > ADV_COMBO_KEY_MAX) {
        n = ADV_COMBO_KEY_MAX;
    }
    for (uint8_t i = 0U; i < n; i++) {
        if (p_def->u.combo.keys[i] == ki) {
            return true;
        }
    }
    return false;
}

static bool _key_in_any_combo(uint8_t ki)
{
    kadv_def_t def;

    for (uint8_t i = 0U; i < g_oba.def_cnt; i++) {
        if (!keyadv_def_read(i, &def)) {
            continue;
        }
        if ((def.ty == ADV_COMBO) && _key_in_def(&def, ki)) {
            return true;
        }
    }
    return false;
}

/* 输出组合键 chord；若上一个 chord 还在最短 hold 中，先补 up。 */
static void _chord_down(const kadv_def_t *p_def, uint32_t now)
{
    combo_ctx_t *p_ctx = &combo_ctx;
    uint8_t n = p_def->u.combo.out_n;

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
    p_ctx->chord_down_tick = now;
    p_ctx->chord_up_tick = 0U;

    for (uint8_t i = 0U; i < n; i++) {
        p_ctx->chord[i] = p_def->u.combo.out[i];
        (void)adv_act_down(&p_ctx->chord[i], ADV_SRC(ADV_COMBO, p_ctx->active));
    }

    if (p_ctx->chord_oneshot) {
        p_ctx->chord_up_tick = now + adv_tap_hold_ms();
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
        (void)adv_act_up(&p_ctx->chord[i - 1U], ADV_SRC(ADV_COMBO, p_ctx->active));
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
    if ((uint32_t)(now - p_ctx->chord_down_tick) < adv_tap_hold_ms()) {
        p_ctx->chord_up_tick = p_ctx->chord_down_tick + adv_tap_hold_ms();
    }
    else {
        _chord_up();
    }
}

/* 回退单个 pending 键：输出 down，按住则进 FALLBACK_HELD，
 * 已松开则进 TAP_UP，等待 tap_hold 后补 up。 */
static void _flush_one(uint8_t ki, uint32_t now)
{
    adv_combo_key_t *p_key = &adv_keys[ki].combo;
    uint8_t state = p_key->state;
    uint32_t code = p_key->code;

    _pend_clr(ki);
    if (state != C_PENDING) {
        p_key->state = C_NONE;
        return;
    }
    if (code == 0U) {
        /* pending 输入码正常已保存在 union 中；这里仅作为异常情况的兜底。 */
        code = keysnap_peek(ki);
    }
    if (code == 0U) {
        p_key->state = C_NONE;
        return;
    }

    rotkc_t kc = { .code = code };

    (void)adv_act_down(&kc, ADV_SRC(ADV_COMBO, 0U));
    if (p_key->down != 0U) {
        p_key->state = C_FALLBACK_HELD;
    }
    else {
        p_key->state = C_TAP_UP;
        p_key->tap_up_tick = now + adv_tap_hold_ms();
        p_key->code = code;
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
static bool _trigger(uint8_t idx, const kadv_def_t *p_def, uint32_t now)
{
    uint8_t n = p_def->u.combo.n;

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
        uint8_t ki = p_def->u.combo.keys[i];

        if (ki < KBD_KEY_MAX) {
            adv_keys[ki].combo.state = C_CONSUMED;
        }
    }

    combo_ctx.active = (int16_t)idx;
    _chord_down(p_def, now);
    return true;
}

/* 在所有 combo 定义中找“当前 pending 键最多、且槽位最小”的 winner。 */
static bool _try_trigger(uint32_t now)
{
    int16_t best = -1;
    uint8_t best_n = 0U;
    kadv_def_t best_def = {0};
    uint32_t term = adv_combo_term_ms();

    if ((combo_ctx.active >= 0) || (combo_ctx.pend_cnt == 0U)) {
        return false;
    }
    if ((uint32_t)(now - combo_ctx.pend_first) >= term) {
        return false;
    }

    for (uint8_t i = 0U; i < g_oba.def_cnt; i++) {
        kadv_def_t def;

        if (!keyadv_def_get(i, ADV_COMBO, &def)) {
            continue;
        }
        if ((def.u.combo.n < 2U) || (def.u.combo.n > ADV_COMBO_KEY_MAX)) {
            continue;
        }
        if (def.u.combo.n <= best_n) {
            continue;
        }

        bool ok = true;

        for (uint8_t k = 0U; k < def.u.combo.n; k++) {
            uint8_t ki = def.u.combo.keys[k];

            if ((ki >= KBD_KEY_MAX) || !_pend_test(ki) || (adv_keys[ki].combo.down == 0U)) {
                ok = false;
                break;
            }
        }
        if (ok) {
            best = (int16_t)i;
            best_n = def.u.combo.n;
            best_def = def;
        }
    }

    if (best < 0) {
        return false;
    }
    return _trigger((uint8_t)best, &best_def, now);
}

/* 按下处理：ADV 映射或 core withhold 的普通键都进入这里。
 * combo 已激活时透传非 ADV 键；否则加入 pending 并尝试触发。 */
bool adv_combo_on_press(uint8_t ki, const rotkc_t *pkc, uint8_t flags, uint32_t now)
{
    combo_ctx_t *p_ctx = &combo_ctx;
    adv_combo_key_t *p_key;
    kadv_def_t def;
    uint32_t code = pkc->code;

    if (ki >= KBD_KEY_MAX) {
        return false;
    }
    /* 复用 per-key union；若该键上一次属于别的 feature，会先清理旧状态。 */
    if (adv_key_prepare(ki, ADV_COMBO) == NULL) {
        return false;
    }
    p_key = &adv_keys[ki].combo;

    if (p_ctx->active >= 0) {
        /* A combo is active: pass this key through and swallow its release. */
        uint32_t pass_code = ((flags & ADV_EVT_F_ADV) != 0U) ? 0U : code;

        p_key->down = 1U;
        p_key->state = C_PASS_HELD;
        p_key->code = pass_code;
        if (pass_code != 0U) {
            rotkc_t kc = { .code = pass_code };
            (void)adv_act_down(&kc, ADV_SRC(ADV_COMBO, 0U));
        }
        return true;
    }

    if ((flags & ADV_EVT_F_ADV) != 0U) {
        uint8_t idx = (uint8_t)pkc->adv.co;

        if (!keyadv_def_get(idx, ADV_COMBO, &def) || !_key_in_def(&def, ki)) {
            return false;
        }
        p_key->down = 1U;
        code = 0U;
    }
    else {
        if (!_key_in_any_combo(ki)) {
            /* Stale ownership map: core withheld a key that no combo owns. */
            p_key->down = 1U;
            p_key->code = code;
            p_key->state = C_PASS_HELD;
            rotkc_t kc = { .code = code };
            (void)adv_act_down(&kc, ADV_SRC(ADV_COMBO, 0U));
            return true;
        }
        p_key->down = 1U;
    }

    if (p_key->state == C_TAP_UP) {
        rotkc_t kc = { .code = p_key->code };
        (void)adv_act_up(&kc, ADV_SRC(ADV_COMBO, 0U));
        p_key->state = C_NONE;
    }
    if (p_key->state != C_NONE) {
        return true;
    }

    p_key->state = C_PENDING;
    p_key->code = code;
    _pend_set(ki);
    if (p_ctx->pend_cnt == 1U) {
        p_ctx->pend_first = now;
    }

    (void)_try_trigger(now);
    return true;
}

/* 抬起处理：pending 键在最后一个键松开时整体回退；已输出的键补 up。 */
void adv_combo_on_release(uint8_t ki, uint32_t now)
{
    combo_ctx_t *p_ctx = &combo_ctx;
    adv_combo_key_t *p_key;

    if (ki >= KBD_KEY_MAX) {
        return;
    }
    p_key = &adv_keys[ki].combo;
    p_key->down = 0U;

    switch (p_key->state) {
        case C_PENDING: {
            bool other_down = false;

            for (uint8_t i = 0U; i < KBD_KEY_MAX; i++) {
                if ((i != ki) && _pend_test(i) && (adv_keys[i].combo.down != 0U)) {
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
            if (p_key->code != 0U) {
                rotkc_t kc = { .code = p_key->code };
                (void)adv_act_up(&kc, ADV_SRC(ADV_COMBO, 0U));
            }
            p_key->state = C_NONE;
            p_key->code = 0U;
            break;
        }

        case C_CONSUMED:
            if (p_ctx->active >= 0) {
                _chord_release(now);
                p_ctx->active = -1;
            }
            p_key->state = C_NONE;
            break;

        case C_TAP_UP:
        case C_NONE:
        default:
            break;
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
    uint32_t term = adv_combo_term_ms();

    if ((p_ctx->pend_cnt != 0U) && ((uint32_t)(now - p_ctx->pend_first) >= term)) {
        _flush_pending(now);
    }

    for (uint8_t ki = 0U; ki < KBD_KEY_MAX; ki++) {
        adv_combo_key_t *p_key = &adv_keys[ki].combo;

        if (p_key->state == C_TAP_UP) {
            if ((int32_t)(now - p_key->tap_up_tick) >= 0) {
                rotkc_t kc = { .code = p_key->code };
                (void)adv_act_up(&kc, ADV_SRC(ADV_COMBO, 0U));
                p_key->state = C_NONE;
                p_key->code = 0U;
            }
            else {
                _next_at(p_key->tap_up_tick, next);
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

    if (p_ctx->pend_cnt != 0U) {
        _next_at(p_ctx->pend_first + term, next);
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
        if (adv_keys[ki].combo.state == C_TAP_UP) {
            return true;
        }
    }
    return false;
}

/* 只有仍有 pending 键时才需要普通键上下文（下一个普通键按下会 flush）。 */
bool adv_combo_need_ctx(void)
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
void adv_combo_cancel_key(uint8_t ki)
{
    combo_ctx_t *p_ctx = &combo_ctx;
    adv_combo_key_t *p_key;
    uint8_t state;

    if (ki >= KBD_KEY_MAX) {
        return;
    }
    p_key = &adv_keys[ki].combo;
    state = p_key->state;
    if ((state == C_FALLBACK_HELD) || (state == C_PASS_HELD) ||
        (state == C_TAP_UP)) {
        if (p_key->code != 0U) {
            rotkc_t kc = { .code = p_key->code };
            (void)adv_act_up(&kc, ADV_SRC(ADV_COMBO, 0U));
        }
    }
    else if (state == C_CONSUMED) {
        if (p_ctx->active >= 0) {
            _chord_up();
            p_ctx->active = -1;
        }
    }
    _pend_clr(ki);
    p_key->state = C_NONE;
    p_key->code = 0U;
    p_key->down = 0U;
}

/* 复位 combo 全局状态；per-key union 由 adv_key_reset_all() 统一清。 */
void adv_combo_reset(void)
{
    combo_ctx_t *p_ctx = &combo_ctx;

    _pend_clear();
    p_ctx->active = -1;
    p_ctx->chord_n = 0U;
    p_ctx->chord_down = 0U;
    p_ctx->chord_oneshot = 0U;
    p_ctx->chord_down_tick = 0U;
    p_ctx->chord_up_tick = 0U;
    memset(p_ctx->chord, 0, sizeof(p_ctx->chord));
}
