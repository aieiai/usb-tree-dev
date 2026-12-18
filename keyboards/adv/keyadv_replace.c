/**
 * @Brief:  Replace：把一个物理键一对一替换为目标键码。
 * @Note:   per-key 状态在 keyadv_sta[].u.replace；抬起时释放按下时保存的目标码，
 *          避免中途改配置后释放到新目标。
 */
#include "keyadv_int.h"

/* 按下：保存目标码并输出 down。 */
bool adv_replace_on_press(uint8_t ki, const rotkc_t *pkc, uint32_t now)
{
    uint8_t idx;
    kadv_replace_t slot;
    keyadv_sta_replace_t *p_replace;

    (void)now;
    if ((ki >= KBD_KEY_MAX) || (pkc == NULL)) {
        return false;
    }
    idx = (uint8_t)pkc->adv.co;
    if ((idx >= KBD_ADV_REPLACE_MAX) || !keyadv_slot_read(ADV_REPLACE, idx, &slot)) {
        return false;
    }

    p_replace = &keyadv_sta[ki].u.replace;
    if (p_replace->active != 0U) {
        (void)adv_out_up(&p_replace->target);
    }
    p_replace->active = 1U;
    p_replace->idx = idx;
    p_replace->target = slot.target;
    (void)adv_out_down(&p_replace->target);
    return true;
}

/* 抬起：用保存的目标码补 up。 */
void adv_replace_on_release(uint8_t ki, uint32_t now)
{
    keyadv_sta_replace_t *p_replace;

    (void)now;
    if (ki >= KBD_KEY_MAX) {
        return;
    }
    p_replace = &keyadv_sta[ki].u.replace;
    if (p_replace->active == 0U) {
        return;
    }
    (void)adv_out_up(&p_replace->target);
    p_replace->active = 0U;
}

void adv_replace_clear(keyadv_sta_t *p_st, uint8_t ki)
{
    keyadv_sta_replace_t *p_replace = &p_st->u.replace;

    if (ki < KBD_KEY_MAX) {
        if (p_replace->active != 0U) {
            (void)adv_out_up(&p_replace->target);
        }
        memset(&p_st->u, 0, sizeof(p_st->u));
        p_st->phase = 0U;
        p_st->deadline = 0U;
    }
}

void adv_replace_reset(void)
{
    /* per-key state is reset by keyadv.c. */
}
