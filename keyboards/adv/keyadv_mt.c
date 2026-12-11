/**
 * @Author:
 * @Brief:  Mod Tap, holding down is one function, and clicking is another.
 * @Date:   2024/07/02
 */
#include "keyadv_int.h"

#define M_IDLE     (0U)
#define M_PENDING  (1U)
#define M_HOLD     (2U)
#define M_TAP_UP   (3U)

typedef struct {
    uint8_t  state;
    uint8_t  def_idx;
    uint8_t  flags;
    uint8_t  rsv;
    uint16_t term;
    uint32_t press_tick;
    uint32_t tap_up_tick;
    rotkc_t  tap;
    rotkc_t  hold;
} mt_key_t;

typedef struct {
    mt_key_t key[KBD_KEY_MAX];
} mt_ctx_t;

static mt_ctx_t mt_ctx;

static void _next_at(uint32_t when, uint32_t *next)
{
    if ((*next == 0U) || ((int32_t)(when - *next) < 0)) {
        *next = when;
    }
}

static bool _kbd_modifier(const rotkc_t *pkc)
{
    if (pkc->ty != KCT_KBD) {
        return false;
    }
    uint8_t co = (uint8_t)pkc->kbd.co;
    return (co >= KC_LCTL) && (co <= KC_RGUI);
}

static void _resolve_hold(mt_key_t *p_mt)
{
    if (p_mt->state != M_PENDING) {
        return;
    }
    p_mt->state = M_HOLD;
    (void)adv_act_down(&p_mt->hold, ADV_SRC(ADV_MT, p_mt->def_idx));
}

bool adv_mt_on_press(uint8_t ki, uint8_t idx, uint32_t now)
{
    kadv_def_t def;
    mt_key_t *p_mt;

    if ((ki >= KBD_KEY_MAX) || !keyadv_def_get(idx, ADV_MT, &def)) {
        return false;
    }

    p_mt = &mt_ctx.key[ki];
    if (p_mt->state == M_TAP_UP) {
        (void)adv_act_up(&p_mt->tap, ADV_SRC(ADV_MT, p_mt->def_idx));
        p_mt->state = M_IDLE;
    }
    else if (p_mt->state == M_HOLD) {
        (void)adv_act_up(&p_mt->hold, ADV_SRC(ADV_MT, p_mt->def_idx));
        p_mt->state = M_IDLE;
    }

    p_mt->def_idx = idx;
    p_mt->flags = def.flags;
    p_mt->term = (def.term_ms != 0U) ? def.term_ms : (uint16_t)ADV_MT_TERM_MS;
    p_mt->press_tick = now;
    p_mt->tap = def.u.mt.tap;
    p_mt->hold = def.u.mt.hold;
    p_mt->state = M_PENDING;
    return true;
}

void adv_mt_on_other_key(uint8_t ki, const rotkc_t *pkc, uint32_t now)
{
    (void)now;
    if (_kbd_modifier(pkc)) {
        return;
    }
    for (uint8_t i = 0U; i < KBD_KEY_MAX; i++) {
        mt_key_t *p_mt = &mt_ctx.key[i];

        if ((i == ki) || (p_mt->state != M_PENDING)) {
            continue;
        }
        if ((p_mt->flags & ADV_MT_F_PERMISSIVE_HOLD) != 0U) {
            _resolve_hold(p_mt);
        }
    }
}

void adv_mt_on_release(uint8_t ki, uint32_t now)
{
    mt_key_t *p_mt;

    if (ki >= KBD_KEY_MAX) {
        return;
    }
    p_mt = &mt_ctx.key[ki];

    switch (p_mt->state) {
        case M_PENDING:
            if ((uint32_t)(now - p_mt->press_tick) < p_mt->term) {
                p_mt->state = M_TAP_UP;
                p_mt->tap_up_tick = now + adv_tap_hold_ms();
                (void)adv_act_down(&p_mt->tap, ADV_SRC(ADV_MT, p_mt->def_idx));
            }
            else {
                _resolve_hold(p_mt);
                /* Guarantee the host sees the hold pulse even if adv was late. */
                p_mt->tap = p_mt->hold;
                p_mt->state = M_TAP_UP;
                p_mt->tap_up_tick = now + adv_tap_hold_ms();
            }
            break;

        case M_HOLD:
            (void)adv_act_up(&p_mt->hold, ADV_SRC(ADV_MT, p_mt->def_idx));
            p_mt->state = M_IDLE;
            break;

        case M_TAP_UP:
        case M_IDLE:
        default:
            break;
    }
}

bool adv_mt_tick(uint32_t now, uint32_t *next)
{
    for (uint8_t i = 0U; i < KBD_KEY_MAX; i++) {
        mt_key_t *p_mt = &mt_ctx.key[i];

        if (p_mt->state == M_PENDING) {
            if ((int32_t)(now - (p_mt->press_tick + p_mt->term)) >= 0) {
                _resolve_hold(p_mt);
            }
            else {
                _next_at(p_mt->press_tick + p_mt->term, next);
            }
        }
        else if (p_mt->state == M_TAP_UP) {
            if ((int32_t)(now - p_mt->tap_up_tick) >= 0) {
                (void)adv_act_up(&p_mt->tap, ADV_SRC(ADV_MT, p_mt->def_idx));
                p_mt->state = M_IDLE;
            }
            else {
                _next_at(p_mt->tap_up_tick, next);
            }
        }
    }
    return true;
}

bool adv_mt_busy(void)
{
    for (uint8_t i = 0U; i < KBD_KEY_MAX; i++) {
        if ((mt_ctx.key[i].state == M_PENDING) || (mt_ctx.key[i].state == M_TAP_UP)) {
            return true;
        }
    }
    return false;
}

bool adv_mt_need_ctx(void)
{
    /* Permissive hold decides on the next normal key press, so only that
     * combination needs the normal-key event stream. */
    for (uint8_t i = 0U; i < KBD_KEY_MAX; i++) {
        if ((mt_ctx.key[i].state == M_PENDING) &&
            ((mt_ctx.key[i].flags & ADV_MT_F_PERMISSIVE_HOLD) != 0U)) {
            return true;
        }
    }
    return false;
}

void adv_mt_reset(void)
{
    memset(mt_ctx.key, 0, sizeof(mt_ctx.key));
}
