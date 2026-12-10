/**
 * @Author:
 * @Brief:  Replace.
 * @Date:   2024/07/02
 */
#include "keyadv_int.h"

typedef struct {
    uint8_t active;
    uint8_t idx;
    rotkc_t target;
} rep_key_t;

static rep_key_t s_rep[KBD_KEY_MAX];

bool adv_replace_on_press(uint8_t ki, uint8_t idx, uint32_t now)
{
    kadv_def_t def;

    (void)now;
    if ((ki >= KBD_KEY_MAX) || !keyadv_def_get(idx, ADV_REPLACE, &def)) {
        return false;
    }

    if (s_rep[ki].active != 0U) {
        (void)adv_act_up(&s_rep[ki].target, ADV_SRC(ADV_REPLACE, s_rep[ki].idx));
    }
    s_rep[ki].active = 1U;
    s_rep[ki].idx = idx;
    s_rep[ki].target = def.u.replace.target;
    (void)adv_act_down(&s_rep[ki].target, ADV_SRC(ADV_REPLACE, idx));
    return true;
}

void adv_replace_on_release(uint8_t ki, uint32_t now)
{
    (void)now;
    if ((ki >= KBD_KEY_MAX) || (s_rep[ki].active == 0U)) {
        return;
    }
    (void)adv_act_up(&s_rep[ki].target, ADV_SRC(ADV_REPLACE, s_rep[ki].idx));
    s_rep[ki].active = 0U;
}

void adv_replace_reset(void)
{
    memset(s_rep, 0, sizeof(s_rep));
}
