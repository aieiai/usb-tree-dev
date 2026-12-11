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

typedef struct {
    rep_key_t rep[KBD_KEY_MAX];
} replace_ctx_t;

static replace_ctx_t replace_ctx;

bool adv_replace_on_press(uint8_t ki, uint8_t idx, uint32_t now)
{
    kadv_def_t def;

    (void)now;
    if ((ki >= KBD_KEY_MAX) || !keyadv_def_get(idx, ADV_REPLACE, &def)) {
        return false;
    }

    if (replace_ctx.rep[ki].active != 0U) {
        (void)adv_act_up(&replace_ctx.rep[ki].target, ADV_SRC(ADV_REPLACE, replace_ctx.rep[ki].idx));
    }
    replace_ctx.rep[ki].active = 1U;
    replace_ctx.rep[ki].idx = idx;
    replace_ctx.rep[ki].target = def.u.replace.target;
    (void)adv_act_down(&replace_ctx.rep[ki].target, ADV_SRC(ADV_REPLACE, idx));
    return true;
}

void adv_replace_on_release(uint8_t ki, uint32_t now)
{
    (void)now;
    if ((ki >= KBD_KEY_MAX) || (replace_ctx.rep[ki].active == 0U)) {
        return;
    }
    (void)adv_act_up(&replace_ctx.rep[ki].target, ADV_SRC(ADV_REPLACE, replace_ctx.rep[ki].idx));
    replace_ctx.rep[ki].active = 0U;
}

void adv_replace_reset(void)
{
    memset(replace_ctx.rep, 0, sizeof(replace_ctx.rep));
}
