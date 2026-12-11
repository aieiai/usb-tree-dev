/**
 * @Brief:  Replace：把一个物理键一对一替换为目标 KBD 键码。
 * @Note:   per-key 状态在 adv_keys[].replace；抬起时释放按下时保存的目标码，
 *          避免中途改配置后释放到新目标。
 */
#include "keyadv_int.h"

/* 按下：保存目标码并输出 down；同一键重复按下只补一次 up/down。 */
bool adv_replace_on_press(uint8_t ki, uint8_t idx, uint32_t now)
{
    kadv_def_t def;
    adv_replace_key_t *p_rep;

    (void)now;
    if ((ki >= KBD_KEY_MAX) || !keyadv_def_get(idx, ADV_REPLACE, &def)) {
        return false;
    }
    if (adv_key_prepare(ki, ADV_REPLACE) == NULL) {
        return false;
    }
    /* union 槽位：本键当前只可能属于 replace。 */
    p_rep = &adv_keys[ki].replace;

    if (p_rep->active != 0U) {
        (void)adv_act_up(&p_rep->target, ADV_SRC(ADV_REPLACE, p_rep->idx));
    }
    p_rep->active = 1U;
    p_rep->idx = idx;
    p_rep->target = def.u.replace.target;
    (void)adv_act_down(&p_rep->target, ADV_SRC(ADV_REPLACE, idx));
    return true;
}

/* 抬起：用保存的目标码补 up。 */
void adv_replace_on_release(uint8_t ki, uint32_t now)
{
    adv_replace_key_t *p_rep;

    (void)now;
    if (ki >= KBD_KEY_MAX) {
        return;
    }
    p_rep = &adv_keys[ki].replace;
    if (p_rep->active == 0U) {
        return;
    }
    (void)adv_act_up(&p_rep->target, ADV_SRC(ADV_REPLACE, p_rep->idx));
    p_rep->active = 0U;
}

void adv_replace_reset(void)
{
    /* per-key state is reset by adv_key_reset_all(). */
}
