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

static uint8_t  s_state[KBD_KEY_MAX];
static uint32_t s_code[KBD_KEY_MAX];
static uint8_t  s_down[KBD_KEY_MAX];
static uint32_t s_tap_up_tick[KBD_KEY_MAX];

static uint32_t s_pend[PEND_WORDS];
static uint8_t  s_pend_cnt;
static uint32_t s_pend_first;

static int16_t  s_active;
static uint8_t  s_chord_n;
static uint8_t  s_chord_down;
static uint8_t  s_chord_oneshot;
static uint32_t s_chord_down_tick;
static uint32_t s_chord_up_tick;
static rotkc_t  s_chord[ADV_CHORD_MAX];

static void _chord_up(void);

static void _next_at(uint32_t when, uint32_t *next)
{
    if ((*next == 0U) || ((int32_t)(when - *next) < 0)) {
        *next = when;
    }
}

static bool _pend_test(uint8_t ki)
{
    return (s_pend[ki >> 5] & (1UL << (ki & 31U))) != 0UL;
}

static void _pend_set(uint8_t ki)
{
    if (!_pend_test(ki)) {
        s_pend[ki >> 5] |= (1UL << (ki & 31U));
        s_pend_cnt++;
    }
}

static void _pend_clr(uint8_t ki)
{
    if (_pend_test(ki)) {
        s_pend[ki >> 5] &= ~(1UL << (ki & 31U));
        if (s_pend_cnt > 0U) {
            s_pend_cnt--;
        }
    }
}

static void _pend_clear(void)
{
    memset(s_pend, 0, sizeof(s_pend));
    s_pend_cnt = 0U;
    s_pend_first = 0U;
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
    if ((s_chord_down != 0U) || (s_chord_up_tick != 0U)) {
        s_chord_up_tick = 0U;
        _chord_up();
    }

    if (n > ADV_CHORD_MAX) {
        n = ADV_CHORD_MAX;
    }
    s_chord_n = n;
    s_chord_down = 1U;
    s_chord_oneshot = (p_def->flags & ADV_COMBO_F_ONESHOT) != 0U;
    s_chord_down_tick = now;
    s_chord_up_tick = 0U;

    for (uint8_t i = 0U; i < n; i++) {
        s_chord[i] = p_def->u.combo.out[i];
        (void)adv_act_down(&s_chord[i], ADV_SRC(ADV_COMBO, s_active));
    }

    if (s_chord_oneshot) {
        s_chord_up_tick = now + adv_tap_hold_ms();
    }
}

static void _chord_up(void)
{
    if (s_chord_down == 0U) {
        s_chord_up_tick = 0U;
        return;
    }
    for (uint8_t i = s_chord_n; i > 0U; i--) {
        (void)adv_act_up(&s_chord[i - 1U], ADV_SRC(ADV_COMBO, s_active));
    }
    s_chord_down = 0U;
    s_chord_up_tick = 0U;
}

static void _chord_release(uint32_t now)
{
    if (s_chord_down == 0U) {
        s_chord_up_tick = 0U;
        return;
    }
    if ((uint32_t)(now - s_chord_down_tick) < adv_tap_hold_ms()) {
        s_chord_up_tick = s_chord_down_tick + adv_tap_hold_ms();
    }
    else {
        _chord_up();
    }
}

static void _flush_one(uint8_t ki, uint32_t now)
{
    uint8_t state = s_state[ki];
    uint32_t code = s_code[ki];

    _pend_clr(ki);
    if ((state != C_PENDING) || (code == 0U)) {
        s_state[ki] = C_NONE;
        return;
    }

    rotkc_t kc = { .code = code };

    (void)adv_act_down(&kc, ADV_SRC(ADV_COMBO, 0U));
    if (s_down[ki] != 0U) {
        s_state[ki] = C_FALLBACK_HELD;
    }
    else {
        s_state[ki] = C_TAP_UP;
        s_tap_up_tick[ki] = now + adv_tap_hold_ms();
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
            s_state[ki] = C_CONSUMED;
        }
    }

    s_active = (int16_t)idx;
    _chord_down(p_def, now);
    return true;
}

static bool _try_trigger(uint32_t now)
{
    int16_t best = -1;
    uint8_t best_n = 0U;
    kadv_def_t best_def = {0};
    uint32_t term = adv_combo_term_ms();

    if ((s_active >= 0) || (s_pend_cnt == 0U)) {
        return false;
    }
    if ((uint32_t)(now - s_pend_first) >= term) {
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

            if ((ki >= KBD_KEY_MAX) || !_pend_test(ki) || (s_down[ki] == 0U)) {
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

    if (s_active >= 0) {
        /* A combo is active: pass this key through and swallow its release. */
        uint32_t pass_code = ((flags & ADV_EVT_F_ADV) != 0U) ? 0U : code;

        s_down[ki] = 1U;
        s_state[ki] = C_PASS_HELD;
        s_code[ki] = pass_code;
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
        s_down[ki] = 1U;
        code = 0U;
    }
    else {
        if (!_key_in_any_combo(ki)) {
            /* Stale ownership map: core withheld a key that no combo owns. */
            s_down[ki] = 1U;
            s_code[ki] = code;
            s_state[ki] = C_PASS_HELD;
            rotkc_t kc = { .code = code };
            (void)adv_act_down(&kc, ADV_SRC(ADV_COMBO, 0U));
            return true;
        }
        s_down[ki] = 1U;
    }

    if (s_state[ki] == C_TAP_UP) {
        rotkc_t kc = { .code = s_code[ki] };
        (void)adv_act_up(&kc, ADV_SRC(ADV_COMBO, 0U));
        s_state[ki] = C_NONE;
    }
    if (s_state[ki] != C_NONE) {
        return true;
    }

    s_state[ki] = C_PENDING;
    s_code[ki] = code;
    _pend_set(ki);
    if (s_pend_cnt == 1U) {
        s_pend_first = now;
    }

    (void)_try_trigger(now);
    return true;
}

void adv_combo_on_release(uint8_t ki, uint32_t now)
{
    if (ki >= KBD_KEY_MAX) {
        return;
    }
    s_down[ki] = 0U;

    switch (s_state[ki]) {
        case C_PENDING: {
            bool other_down = false;

            for (uint8_t i = 0U; i < KBD_KEY_MAX; i++) {
                if ((i != ki) && _pend_test(i) && (s_down[i] != 0U)) {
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
            if (s_code[ki] != 0U) {
                rotkc_t kc = { .code = s_code[ki] };
                (void)adv_act_up(&kc, ADV_SRC(ADV_COMBO, 0U));
            }
            s_state[ki] = C_NONE;
            s_code[ki] = 0U;
            break;
        }

        case C_CONSUMED:
            if (s_active >= 0) {
                _chord_release(now);
                s_active = -1;
            }
            s_state[ki] = C_NONE;
            s_code[ki] = 0U;
            break;

        case C_TAP_UP:
        case C_NONE:
        default:
            break;
    }
}

void adv_combo_flush(uint32_t now)
{
    if (s_pend_cnt != 0U) {
        _flush_pending(now);
    }
}

bool adv_combo_tick(uint32_t now, uint32_t *next)
{
    uint32_t term = adv_combo_term_ms();

    if ((s_pend_cnt != 0U) && ((uint32_t)(now - s_pend_first) >= term)) {
        _flush_pending(now);
    }

    for (uint8_t ki = 0U; ki < KBD_KEY_MAX; ki++) {
        if (s_state[ki] == C_TAP_UP) {
            if ((int32_t)(now - s_tap_up_tick[ki]) >= 0) {
                rotkc_t kc = { .code = s_code[ki] };
                (void)adv_act_up(&kc, ADV_SRC(ADV_COMBO, 0U));
                s_state[ki] = C_NONE;
                s_code[ki] = 0U;
            }
            else {
                _next_at(s_tap_up_tick[ki], next);
            }
        }
    }

    if (s_chord_up_tick != 0U) {
        if ((int32_t)(now - s_chord_up_tick) >= 0) {
            _chord_up();
            s_active = -1;
        }
        else {
            _next_at(s_chord_up_tick, next);
        }
    }

    if (s_pend_cnt != 0U) {
        _next_at(s_pend_first + term, next);
    }

    return true;
}

bool adv_combo_busy(void)
{
    if ((s_pend_cnt != 0U) || (s_chord_up_tick != 0U)) {
        return true;
    }
    for (uint8_t ki = 0U; ki < KBD_KEY_MAX; ki++) {
        if (s_state[ki] == C_TAP_UP) {
            return true;
        }
    }
    return false;
}

bool adv_combo_need_ctx(void)
{
    /* Normal key events are only needed while a combo is still undecided:
     * any other key press flushes the pending participants immediately. */
    return s_pend_cnt != 0U;
}

void adv_combo_reset(void)
{
    memset(s_state, 0, sizeof(s_state));
    memset(s_code, 0, sizeof(s_code));
    memset(s_down, 0, sizeof(s_down));
    memset(s_tap_up_tick, 0, sizeof(s_tap_up_tick));
    _pend_clear();
    s_active = -1;
    s_chord_n = 0U;
    s_chord_down = 0U;
    s_chord_oneshot = 0U;
    s_chord_down_tick = 0U;
    s_chord_up_tick = 0U;
    memset(s_chord, 0, sizeof(s_chord));
}
