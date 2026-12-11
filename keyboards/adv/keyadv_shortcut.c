/**
 * @Brief:  Shortcut：按下一次输出一个和弦（modifiers first）。
 * @Note:   per-key 状态在 adv_keys[].shortcut；按下时按“先 modifier、后普通键”
 *          的顺序输出，抬起时逆序释放，避免 modifier 提前松开。
 */
#include "keyadv_int.h"

/* 判断 KBD usage 是否 modifier（KC_LCTL..KC_RGUI）。 */
static bool _kbd_modifier(uint8_t co)
{
    return (co >= KC_LCTL) && (co <= KC_RGUI);
}

/* 逆序释放本键已输出的所有和弦键，并清 active。 */
static void _release(adv_shortcut_key_t *p_sc)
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

/* 按下：先释放可能残留的旧输出，再按 modifiers-first 顺序输出。 */
bool adv_shortcut_on_press(uint8_t ki, uint8_t idx, uint32_t now)
{
    kadv_def_t def;
    adv_shortcut_key_t *p_sc;

    (void)now;
    if ((ki >= KBD_KEY_MAX) || !keyadv_def_get(idx, ADV_SHORTCUT, &def)) {
        return false;
    }
    if ((def.u.chord.n == 0U) || (def.u.chord.n > ADV_CHORD_MAX)) {
        return false;
    }
    if (adv_key_prepare(ki, ADV_SHORTCUT) == NULL) {
        return false;
    }

    /* union 槽位：本键当前只可能属于 shortcut。 */
    p_sc = &adv_keys[ki].shortcut;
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

/* 抬起：释放本键的和弦输出。 */
void adv_shortcut_on_release(uint8_t ki, uint32_t now)
{
    (void)now;
    if (ki < KBD_KEY_MAX) {
        _release(&adv_keys[ki].shortcut);
    }
}

void adv_shortcut_reset(void)
{
    /* per-key state is reset by adv_key_reset_all(). */
}
