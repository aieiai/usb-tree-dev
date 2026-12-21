/**
 * @Brief:  Shortcut：按下一次输出一个和弦（modifiers first）。
 * @Note:   per-key 状态在 keyadv_sta[].u.shortcut；按下时按“先 modifier、后普通键”
 *          的顺序输出，抬起时逆序释放，避免 modifier 提前松开。
 */
#include "keyadv_int.h"

/* 判断键码是否为 KBD modifier（KC_LCTL..KC_RGUI）。 */
static bool _kbd_modifier(const rotkc_t *pkc)
{
    uint8_t co;

    if ((pkc == NULL) || (pkc->ty != KCT_KBD)) {
        return false;
    }
    co = (uint8_t)pkc->kbd.co;
    return (co >= KC_LCTL) && (co <= KC_RGUI);
}

/* 逆序释放本键已输出的所有和弦键，并清 active。 */
static void _release(keyadv_sta_shortcut_t *p_shortcut, bool immediate)
{
    for (uint8_t i = p_shortcut->n; i > 0U; i--) {
        if (immediate) {
            (void)adv_out_up(&p_shortcut->down[i - 1U]);
        }
        else {
            adv_vkey_apply(&p_shortcut->down[i - 1U], false);
        }
    }
    p_shortcut->active = 0U;
    p_shortcut->n = 0U;
}

/* 按下：先释放可能残留的旧输出，再按 modifiers-first 顺序输出。 */
static bool adv_shortcut_on_press(uint8_t ki, const rotkc_t *pkc, uint32_t now)
{
    uint8_t idx;
    kadv_shortcut_t slot;
    keyadv_sta_shortcut_t *p_shortcut;

    (void)now;
    if ((ki >= KBD_KEY_MAX) || (pkc == NULL)) {
        return false;
    }
    idx = (uint8_t)pkc->adv.co;
    if ((idx >= KBD_ADV_SHORTCUT_MAX) || !keyadv_slot_read(ADV_SHORTCUT, idx, &slot)) {
        return false;
    }
    if ((slot.n == 0U) || (slot.n > ADV_CHORD_MAX)) {
        return false;
    }

    p_shortcut = &keyadv_sta[ki].u.shortcut;
    _release(p_shortcut, true);

    p_shortcut->n = 0U;
    p_shortcut->idx = idx;
    for (uint8_t i = 0U; i < slot.n; i++) {
        if (_kbd_modifier(&slot.key[i])) {
            p_shortcut->down[p_shortcut->n++] = slot.key[i];
        }
    }
    for (uint8_t i = 0U; i < slot.n; i++) {
        if (!_kbd_modifier(&slot.key[i])) {
            p_shortcut->down[p_shortcut->n++] = slot.key[i];
        }
    }

    p_shortcut->active = 1U;
    for (uint8_t i = 0U; i < p_shortcut->n; i++) {
        (void)adv_out_down(&p_shortcut->down[i]);
    }
    return true;
}

/* 抬起：释放本键的和弦输出。 */
static void adv_shortcut_on_release(uint8_t ki, uint32_t now)
{
    (void)now;
    if (ki < KBD_KEY_MAX) {
        _release(&keyadv_sta[ki].u.shortcut, false);
    }
}

/* 统一事件入口。 */
void adv_shortcut_evt(keyadv_sta_t *p_st, const adv_evt_t *evt, const rotkc_t *pkc, uint32_t now)
{
    (void)p_st;
    if (evt->act == ADV_EVT_DOWN) {
        (void)adv_shortcut_on_press(evt->ki, pkc, now);
    }
    else {
        adv_shortcut_on_release(evt->ki, now);
    }
}

void adv_shortcut_clr(keyadv_sta_t *p_st, uint8_t ki)
{
    if (ki >= KBD_KEY_MAX) {
        return;
    }
    _release(&p_st->u.shortcut, true);
    memset(&p_st->u, 0, sizeof(p_st->u));
    p_st->phase = 0U;
    p_st->deadline = 0U;
}

void adv_shortcut_rst(void)
{
    /* per-key state is reset by keyadv.c. */
}
