/**
 * @Author:
 * @Brief:  Combo.
 * @Date:   2024/07/02
 */
#include "keyadv_int.h"

#define C_NONE          (0U)
#define C_PENDING       (1U)
#define C_FALLBACK_HELD (2U)
#define C_PASS_HELD     (3U)
#define C_CONSUMED      (4U)
#define C_TAP_UP        (5U)

#define PEND_WORDS ((KBD_KEY_MAX + 31U) / 32U)

typedef struct {
    uint8_t  state[KBD_KEY_MAX];
    uint32_t code[KBD_KEY_MAX];
    uint8_t  down[KBD_KEY_MAX];
    uint32_t tap_up_tick[KBD_KEY_MAX];

    uint32_t pend[PEND_WORDS];
    uint8_t  pend_cnt;
    uint32_t pend_first;

    int16_t  active;
    uint8_t  chord_n;
    uint8_t  chord_down;
    uint8_t  chord_oneshot;
    uint32_t chord_down_tick;
    uint32_t chord_up_tick;
    rotkc_t  chord[ADV_CHORD_MAX];
} combo_ctx_t;

static combo_ctx_t combo_ctx;

static void _chord_up(void);

static void _next_at(uint32_t when, uint32_t *next)
{
    if ((*next == 0U) || ((int32_t)(when - *next) < 0)) {
        *next = when;
    }
}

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

static void _chord_down(const kadv_def_t *p_def, uint32_t now)
{
    uint8_t n = p_def->u.combo.out_n;

    /* A previous chord may still be waiting for its minimum-hold release.
     * Flush it before overwriting the chord state, otherwise its codes could
     * stay logically pressed forever. */
    if ((combo_ctx.chord_down != 0U) || (combo_ctx.chord_up_tick != 0U)) {
        combo_ctx.chord_up_tick = 0U;
        _chord_up();
    }

    if (n > ADV_CHORD_MAX) {
        n = ADV_CHORD_MAX;
    }
    combo_ctx.chord_n = n;
    combo_ctx.chord_down = 1U;
    combo_ctx.chord_oneshot = (p_def->flags & ADV_COMBO_F_ONESHOT) != 0U;
    combo_ctx.chord_down_tick = now;
    combo_ctx.chord_up_tick = 0U;

    for (uint8_t i = 0U; i < n; i++) {
        combo_ctx.chord[i] = p_def->u.combo.out[i];
        (void)adv_act_down(&combo_ctx.chord[i], ADV_SRC(ADV_COMBO, combo_ctx.active));
    }

    if (combo_ctx.chord_oneshot) {
        combo_ctx.chord_up_tick = now + adv_tap_hold_ms();
    }
}

static void _chord_up(void)
{
    if (combo_ctx.chord_down == 0U) {
        combo_ctx.chord_up_tick = 0U;
        return;
    }
    for (uint8_t i = combo_ctx.chord_n; i > 0U; i--) {
        (void)adv_act_up(&combo_ctx.chord[i - 1U], ADV_SRC(ADV_COMBO, combo_ctx.active));
    }
    combo_ctx.chord_down = 0U;
    combo_ctx.chord_up_tick = 0U;
}

static void _chord_release(uint32_t now)
{
    if (combo_ctx.chord_down == 0U) {
        combo_ctx.chord_up_tick = 0U;
        return;
    }
    if ((uint32_t)(now - combo_ctx.chord_down_tick) < adv_tap_hold_ms()) {
        combo_ctx.chord_up_tick = combo_ctx.chord_down_tick + adv_tap_hold_ms();
    }
    else {
        _chord_up();
    }
}

static void _flush_one(uint8_t ki, uint32_t now)
{
    uint8_t state = combo_ctx.state[ki];
    uint32_t code = combo_ctx.code[ki];

    _pend_clr(ki);
    if ((state != C_PENDING) || (code == 0U)) {
        combo_ctx.state[ki] = C_NONE;
        return;
    }

    rotkc_t kc = { .code = code };

    (void)adv_act_down(&kc, ADV_SRC(ADV_COMBO, 0U));
    if (combo_ctx.down[ki] != 0U) {
        combo_ctx.state[ki] = C_FALLBACK_HELD;
    }
    else {
        combo_ctx.state[ki] = C_TAP_UP;
        combo_ctx.tap_up_tick[ki] = now + adv_tap_hold_ms();
    }
}

static void _flush_pending(uint32_t now)
{
    for (uint8_t ki = 0U; ki < KBD_KEY_MAX; ki++) {
        if (_pend_test(ki)) {
            _flush_one(ki, now);
        }
    }
    _pend_clear();
}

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
            combo_ctx.state[ki] = C_CONSUMED;
        }
    }

    combo_ctx.active = (int16_t)idx;
    _chord_down(p_def, now);
    return true;
}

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

            if ((ki >= KBD_KEY_MAX) || !_pend_test(ki) || (combo_ctx.down[ki] == 0U)) {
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

bool adv_combo_on_press(uint8_t ki, const rotkc_t *pkc, uint8_t flags, uint32_t now)
{
    kadv_def_t def;
    uint32_t code = pkc->code;

    if (ki >= KBD_KEY_MAX) {
        return false;
    }

    if (combo_ctx.active >= 0) {
        /* A combo is active: pass this key through and swallow its release. */
        uint32_t pass_code = ((flags & ADV_EVT_F_ADV) != 0U) ? 0U : code;

        combo_ctx.down[ki] = 1U;
        combo_ctx.state[ki] = C_PASS_HELD;
        combo_ctx.code[ki] = pass_code;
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
        combo_ctx.down[ki] = 1U;
        code = 0U;
    }
    else {
        if (!_key_in_any_combo(ki)) {
            /* Stale ownership map: core withheld a key that no combo owns. */
            combo_ctx.down[ki] = 1U;
            combo_ctx.code[ki] = code;
            combo_ctx.state[ki] = C_PASS_HELD;
            rotkc_t kc = { .code = code };
            (void)adv_act_down(&kc, ADV_SRC(ADV_COMBO, 0U));
            return true;
        }
        combo_ctx.down[ki] = 1U;
    }

    if (combo_ctx.state[ki] == C_TAP_UP) {
        rotkc_t kc = { .code = combo_ctx.code[ki] };
        (void)adv_act_up(&kc, ADV_SRC(ADV_COMBO, 0U));
        combo_ctx.state[ki] = C_NONE;
    }
    if (combo_ctx.state[ki] != C_NONE) {
        return true;
    }

    combo_ctx.state[ki] = C_PENDING;
    combo_ctx.code[ki] = code;
    _pend_set(ki);
    if (combo_ctx.pend_cnt == 1U) {
        combo_ctx.pend_first = now;
    }

    (void)_try_trigger(now);
    return true;
}

void adv_combo_on_release(uint8_t ki, uint32_t now)
{
    if (ki >= KBD_KEY_MAX) {
        return;
    }
    combo_ctx.down[ki] = 0U;

    switch (combo_ctx.state[ki]) {
        case C_PENDING: {
            bool other_down = false;

            for (uint8_t i = 0U; i < KBD_KEY_MAX; i++) {
                if ((i != ki) && _pend_test(i) && (combo_ctx.down[i] != 0U)) {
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
            if (combo_ctx.code[ki] != 0U) {
                rotkc_t kc = { .code = combo_ctx.code[ki] };
                (void)adv_act_up(&kc, ADV_SRC(ADV_COMBO, 0U));
            }
            combo_ctx.state[ki] = C_NONE;
            combo_ctx.code[ki] = 0U;
            break;
        }

        case C_CONSUMED:
            if (combo_ctx.active >= 0) {
                _chord_release(now);
                combo_ctx.active = -1;
            }
            combo_ctx.state[ki] = C_NONE;
            combo_ctx.code[ki] = 0U;
            break;

        case C_TAP_UP:
        case C_NONE:
        default:
            break;
    }
}

void adv_combo_flush(uint32_t now)
{
    if (combo_ctx.pend_cnt != 0U) {
        _flush_pending(now);
    }
}

bool adv_combo_tick(uint32_t now, uint32_t *next)
{
    uint32_t term = adv_combo_term_ms();

    if ((combo_ctx.pend_cnt != 0U) && ((uint32_t)(now - combo_ctx.pend_first) >= term)) {
        _flush_pending(now);
    }

    for (uint8_t ki = 0U; ki < KBD_KEY_MAX; ki++) {
        if (combo_ctx.state[ki] == C_TAP_UP) {
            if ((int32_t)(now - combo_ctx.tap_up_tick[ki]) >= 0) {
                rotkc_t kc = { .code = combo_ctx.code[ki] };
                (void)adv_act_up(&kc, ADV_SRC(ADV_COMBO, 0U));
                combo_ctx.state[ki] = C_NONE;
                combo_ctx.code[ki] = 0U;
            }
            else {
                _next_at(combo_ctx.tap_up_tick[ki], next);
            }
        }
    }

    if (combo_ctx.chord_up_tick != 0U) {
        if ((int32_t)(now - combo_ctx.chord_up_tick) >= 0) {
            _chord_up();
            combo_ctx.active = -1;
        }
        else {
            _next_at(combo_ctx.chord_up_tick, next);
        }
    }

    if (combo_ctx.pend_cnt != 0U) {
        _next_at(combo_ctx.pend_first + term, next);
    }

    return true;
}

bool adv_combo_busy(void)
{
    if ((combo_ctx.pend_cnt != 0U) || (combo_ctx.chord_up_tick != 0U)) {
        return true;
    }
    for (uint8_t ki = 0U; ki < KBD_KEY_MAX; ki++) {
        if (combo_ctx.state[ki] == C_TAP_UP) {
            return true;
        }
    }
    return false;
}

bool adv_combo_need_ctx(void)
{
    /* Normal key events are only needed while a combo is still undecided:
     * any other key press flushes the pending participants immediately. */
    return combo_ctx.pend_cnt != 0U;
}

void adv_combo_reset(void)
{
    memset(combo_ctx.state, 0, sizeof(combo_ctx.state));
    memset(combo_ctx.code, 0, sizeof(combo_ctx.code));
    memset(combo_ctx.down, 0, sizeof(combo_ctx.down));
    memset(combo_ctx.tap_up_tick, 0, sizeof(combo_ctx.tap_up_tick));
    _pend_clear();
    combo_ctx.active = -1;
    combo_ctx.chord_n = 0U;
    combo_ctx.chord_down = 0U;
    combo_ctx.chord_oneshot = 0U;
    combo_ctx.chord_down_tick = 0U;
    combo_ctx.chord_up_tick = 0U;
    memset(combo_ctx.chord, 0, sizeof(combo_ctx.chord));
}
