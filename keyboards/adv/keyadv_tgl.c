/**
 * @Author:
 * @Brief:  Toggle, clicking is for continuous triggering, while long pressing is for normal triggering.
 * @Date:   2024/07/02
 */
#include "keyadv_int.h"

#define TGL_BUSY_NONE (0xFFU)

typedef struct {
    uint8_t  active;
    uint8_t  was_on;
    uint8_t  idx;
    uint8_t  rsv;
    uint16_t term;
    uint32_t press_tick;
    rotkc_t  code;
} tgl_key_t;

static tgl_key_t s_key[KBD_KEY_MAX];
static uint8_t s_on[ADV_DEF_MAX];
static uint8_t s_busy[ADV_DEF_MAX];

bool adv_tgl_on_press(uint8_t ki, uint8_t idx, uint32_t now)
{
    kadv_def_t def;
    tgl_key_t *p_key;

    if ((ki >= KBD_KEY_MAX) || (idx >= ADV_DEF_MAX) ||
        !keyadv_def_get(idx, ADV_TGL, &def)) {
        return false;
    }
    if (s_busy[idx] != TGL_BUSY_NONE) {
        return false;
    }

    p_key = &s_key[ki];
    p_key->active = 1U;
    p_key->was_on = s_on[idx];
    p_key->idx = idx;
    p_key->term = (def.term_ms != 0U) ? def.term_ms : (uint16_t)ADV_TGL_TERM_MS;
    p_key->press_tick = now;
    p_key->code = def.u.tgl.code;
    s_busy[idx] = ki;

    if (p_key->was_on == 0U) {
        (void)adv_act_down(&p_key->code, ADV_SRC(ADV_TGL, idx));
    }
    return true;
}

void adv_tgl_on_release(uint8_t ki, uint32_t now)
{
    tgl_key_t *p_key;

    if (ki >= KBD_KEY_MAX) {
        return;
    }
    p_key = &s_key[ki];
    if (p_key->active == 0U) {
        return;
    }

    bool short_press = (uint32_t)(now - p_key->press_tick) < p_key->term;

    if (short_press) {
        if (p_key->was_on != 0U) {
            (void)adv_act_up(&p_key->code, ADV_SRC(ADV_TGL, p_key->idx));
            s_on[p_key->idx] = 0U;
        }
        else {
            s_on[p_key->idx] = 1U;
        }
    }
    else {
        if (p_key->was_on == 0U) {
            (void)adv_act_up(&p_key->code, ADV_SRC(ADV_TGL, p_key->idx));
        }
    }

    s_busy[p_key->idx] = TGL_BUSY_NONE;
    p_key->active = 0U;
}

void adv_tgl_reset(void)
{
    memset(s_key, 0, sizeof(s_key));
    memset(s_on, 0, sizeof(s_on));
    memset(s_busy, TGL_BUSY_NONE, sizeof(s_busy));
}
