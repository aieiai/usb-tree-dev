/**
 * @Author:
 * @Brief:  Shortcut.
 * @Date:   2024/07/02
 */
#include "keyadv_int.h"

typedef struct {
    uint8_t active;
    uint8_t n;
    uint8_t idx;
    uint8_t rsv;
    rotkc_t down[ADV_CHORD_MAX];
} sc_key_t;

typedef struct {
    sc_key_t sc[KBD_KEY_MAX];
} shortcut_ctx_t;

static shortcut_ctx_t shortcut_ctx;

static bool _kbd_modifier(uint8_t co)
{
    return (co >= KC_LCTL) && (co <= KC_RGUI);
}

static void _release(sc_key_t *p_sc)
{
    if (p_sc->active == 0U) {
        return;
    }
    for (uint8_t i = p_sc->n; i > 0U; i--) {
        (void)adv_act_up(&p_sc->down[i - 1U], ADV_SRC(ADV_SHORTCUT, p_sc->idx));
    }
    p_sc->active = 0U;
    p_sc->n = 0U;
}

bool adv_shortcut_on_press(uint8_t ki, uint8_t idx, uint32_t now)
{
    kadv_def_t def;
    sc_key_t *p_sc;

    (void)now;
    if ((ki >= KBD_KEY_MAX) || !keyadv_def_get(idx, ADV_SHORTCUT, &def)) {
        return false;
    }
    if ((def.u.chord.n == 0U) || (def.u.chord.n > ADV_CHORD_MAX)) {
        return false;
    }

    p_sc = &shortcut_ctx.sc[ki];
    _release(p_sc);

    p_sc->n = 0U;
    p_sc->idx = idx;
    for (uint8_t i = 0U; i < def.u.chord.n; i++) {
        if (_kbd_modifier((uint8_t)def.u.chord.key[i].kbd.co)) {
            p_sc->down[p_sc->n++] = def.u.chord.key[i];
        }
    }
    for (uint8_t i = 0U; i < def.u.chord.n; i++) {
        if (!_kbd_modifier((uint8_t)def.u.chord.key[i].kbd.co)) {
            p_sc->down[p_sc->n++] = def.u.chord.key[i];
        }
    }

    p_sc->active = 1U;
    for (uint8_t i = 0U; i < p_sc->n; i++) {
        (void)adv_act_down(&p_sc->down[i], ADV_SRC(ADV_SHORTCUT, idx));
    }
    return true;
}

void adv_shortcut_on_release(uint8_t ki, uint32_t now)
{
    (void)now;
    if (ki < KBD_KEY_MAX) {
        _release(&shortcut_ctx.sc[ki]);
    }
}

void adv_shortcut_reset(void)
{
    memset(shortcut_ctx.sc, 0, sizeof(shortcut_ctx.sc));
}
