/**
 * @Author:
 * @Brief:  Macro.
 * @Date:   2024/07/02
 */
#include "keyadv_int.h"

#define MACRO_HELD_MAX (16U)

typedef struct {
    rotkc_t code;
    uint8_t cnt;
    uint8_t rsv;
} macro_held_t;

typedef struct {
    uint8_t  active;
    uint8_t  waiting_tap;
    uint8_t  stop_on_release;
    uint8_t  key;
    uint8_t  def_idx;
    uint8_t  rsv;
    uint16_t step_idx;
    uint16_t step_cnt;
    uint32_t next_tick;
    uint32_t tap_up_tick;
    rotkc_t  tap_code;
    macro_held_t held[MACRO_HELD_MAX];
    uint8_t  held_cnt;
    uint8_t  rsv2[3];
    kadv_step_t steps[ADV_MACRO_STEP_MAX];
} macro_t;

static macro_t s_macro;

static void _next_at(uint32_t when, uint32_t *next)
{
    if ((*next == 0U) || ((int32_t)(when - *next) < 0)) {
        *next = when;
    }
}

static macro_held_t *_held_find(uint32_t code)
{
    for (uint8_t i = 0U; i < s_macro.held_cnt; i++) {
        if (s_macro.held[i].code.code == code) {
            return &s_macro.held[i];
        }
    }
    return NULL;
}

static bool _held_add(uint32_t code)
{
    macro_held_t *p_held = _held_find(code);

    if (p_held != NULL) {
        if (p_held->cnt < 0xFFU) {
            p_held->cnt++;
        }
        return true;
    }
    if (s_macro.held_cnt >= MACRO_HELD_MAX) {
        return false;
    }
    s_macro.held[s_macro.held_cnt].code.code = code;
    s_macro.held[s_macro.held_cnt].cnt = 1U;
    s_macro.held_cnt++;
    return true;
}

static bool _held_del(uint32_t code, uint8_t *left)
{
    macro_held_t *p_held = _held_find(code);

    if ((p_held == NULL) || (p_held->cnt == 0U)) {
        return false;
    }
    p_held->cnt--;
    if (left != NULL) {
        *left = p_held->cnt;
    }
    if (p_held->cnt == 0U) {
        s_macro.held_cnt--;
        *p_held = s_macro.held[s_macro.held_cnt];
        memset(&s_macro.held[s_macro.held_cnt], 0, sizeof(s_macro.held[0]));
    }
    return true;
}

static void _emit_down(const rotkc_t *pkc)
{
    if ((pkc->code == 0U) || !_held_add(pkc->code)) {
        return;
    }
    (void)adv_act_down(pkc, ADV_SRC(ADV_MACRO, s_macro.def_idx));
}

static void _emit_up(const rotkc_t *pkc)
{
    uint8_t left = 0U;

    if (!_held_del(pkc->code, &left)) {
        return;
    }
    if ((pkc->ty == KCT_KBD) || (left == 0U)) {
        (void)adv_act_up(pkc, ADV_SRC(ADV_MACRO, s_macro.def_idx));
    }
}

static void _release_all(void)
{
    while (s_macro.held_cnt != 0U) {
        rotkc_t kc = s_macro.held[s_macro.held_cnt - 1U].code;
        uint8_t cnt = s_macro.held[s_macro.held_cnt - 1U].cnt;

        s_macro.held_cnt--;
        memset(&s_macro.held[s_macro.held_cnt], 0, sizeof(s_macro.held[0]));

        if (kc.ty == KCT_KBD) {
            for (uint8_t i = 0U; i < cnt; i++) {
                (void)adv_act_up(&kc, ADV_SRC(ADV_MACRO, s_macro.def_idx));
            }
        }
        else {
            (void)adv_act_up(&kc, ADV_SRC(ADV_MACRO, s_macro.def_idx));
        }
    }
}

static void _finish(void)
{
    _release_all();
    s_macro.active = 0U;
    s_macro.waiting_tap = 0U;
    s_macro.step_idx = 0U;
    s_macro.step_cnt = 0U;
}

static void _advance(uint32_t now)
{
    s_macro.step_idx++;
    if (s_macro.step_idx >= s_macro.step_cnt) {
        _finish();
        return;
    }

    uint16_t delay = s_macro.steps[s_macro.step_idx].delay_ms;
    uint16_t min_delay = adv_tap_hold_ms();

    /* Keep at least one report interval between steps so a DOWN/UP pair is not
     * collapsed by the host into "never pressed". */
    if (delay < min_delay) {
        delay = min_delay;
    }
    s_macro.next_tick = now + delay;
}

bool adv_macro_on_press(uint8_t ki, uint8_t idx, uint32_t now)
{
    kadv_def_t def;

    if ((ki >= KBD_KEY_MAX) || !keyadv_def_get(idx, ADV_MACRO, &def)) {
        return false;
    }
    if ((def.u.macro.n == 0U) || (def.u.macro.n > ADV_MACRO_STEP_MAX) ||
        ((uint32_t)def.u.macro.off + def.u.macro.n > g_oba.step_cnt)) {
        return false;
    }

    if (s_macro.active != 0U) {
        _finish();
    }

    for (uint16_t i = 0U; i < def.u.macro.n; i++) {
        if (!keyadv_step_read((uint16_t)(def.u.macro.off + i), &s_macro.steps[i])) {
            return false;
        }
    }

    s_macro.active = 1U;
    s_macro.waiting_tap = 0U;
    s_macro.stop_on_release = (def.flags & ADV_MACRO_F_STOP_ON_RELEASE) != 0U;
    s_macro.key = ki;
    s_macro.def_idx = idx;
    s_macro.step_idx = 0U;
    s_macro.step_cnt = def.u.macro.n;
    s_macro.next_tick = now + s_macro.steps[0].delay_ms;
    s_macro.tap_up_tick = 0U;
    s_macro.held_cnt = 0U;
    memset(s_macro.held, 0, sizeof(s_macro.held));
    return true;
}

void adv_macro_on_release(uint8_t ki, uint32_t now)
{
    (void)now;
    if ((s_macro.active != 0U) && (s_macro.stop_on_release != 0U) && (s_macro.key == ki)) {
        _finish();
    }
}

bool adv_macro_tick(uint32_t now, uint32_t *next)
{
    uint8_t processed = 0U;

    if (s_macro.active == 0U) {
        return false;
    }

    if (s_macro.waiting_tap != 0U) {
        if ((int32_t)(now - s_macro.tap_up_tick) >= 0) {
            _emit_up(&s_macro.tap_code);
            s_macro.waiting_tap = 0U;
            _advance(s_macro.tap_up_tick);
        }
        else {
            _next_at(s_macro.tap_up_tick, next);
        }
    }

    while ((s_macro.active != 0U) && (s_macro.waiting_tap == 0U) &&
           ((int32_t)(now - s_macro.next_tick) >= 0) && (processed < 8U)) {
        const kadv_step_t *p_step = &s_macro.steps[s_macro.step_idx];

        processed++;

        switch (p_step->op) {
            case ADV_STEP_DOWN:
                _emit_down(&p_step->code);
                _advance(now);
                break;

            case ADV_STEP_UP:
                _emit_up(&p_step->code);
                _advance(now);
                break;

            case ADV_STEP_TAP:
                _emit_down(&p_step->code);
                s_macro.tap_code = p_step->code;
                s_macro.tap_up_tick = now + adv_tap_hold_ms();
                s_macro.waiting_tap = 1U;
                break;

            default:
                _advance(now);
                break;
        }
    }

    if (s_macro.active != 0U) {
        if (s_macro.waiting_tap != 0U) {
            _next_at(s_macro.tap_up_tick, next);
        }
        else {
            _next_at(s_macro.next_tick, next);
        }
    }

    return true;
}

bool adv_macro_busy(void)
{
    return s_macro.active != 0U;
}

void adv_macro_reset(void)
{
    memset(&s_macro, 0, sizeof(s_macro));
}
