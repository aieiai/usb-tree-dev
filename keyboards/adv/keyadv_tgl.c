/**
 * @Brief:  TGL：短按切换常驻，长按按普通按键（参考 demo adv_tgl.c）。
 * @Note:   常驻状态 latched 保存在逐键状态中，不参与掉电保存。
 */
#include "keyadv_int.h"
#include "keyevt.h"

enum {
    ADV_TGL_PH_IDLE = 0,
    ADV_TGL_PH_PENDING,     /* 按下后等待 tapping term */
    ADV_TGL_PH_MOMENTARY,   /* 长按按普通按键输出 */
};

static void _tgl_reset(keyadv_sta_t *p_st)
{
    memset(&p_st->u.tgl, 0, sizeof(p_st->u.tgl));
    p_st->phase = ADV_TGL_PH_IDLE;
    p_st->deadline = 0U;
}

void adv_tgl_evt(keyadv_sta_t *p_st, const adv_evt_t *evt, const rotkc_t *p_kc, uint32_t now)
{
    uint8_t ki = evt->ki;
    bool pressed = (evt->act == ADV_EVT_DOWN);
    uint32_t phc = evt->phc;
    uint8_t idx = (uint8_t)p_kc->adv.co;
    kadv_tgl_t slot;
    uint32_t held_frames;

    (void)ki;
    if ((idx >= KBD_ADV_TGL_MAX) || !keyadv_slot_read(ADV_TGL, idx, &slot)) {
        return;
    }

    if (pressed) {
        if (p_st->phase == ADV_TGL_PH_MOMENTARY) {
            if (p_st->u.tgl.code.code != 0U) {
                adv_vkey_apply(&p_st->u.tgl.code, false);
            }
            p_st->u.tgl.code.code = 0U;
        }

        if (!adv_out_kc_valid(&slot.code)) {
            return;
        }

        p_st->u.tgl.idx = idx;
        p_st->u.tgl.tap_code = slot.code;
        p_st->u.tgl.start_phc = phc;
        p_st->u.tgl.term_frames = adv_term_frames(slot.tap_ms);
        p_st->deadline = now + adv_frames_to_ticks(p_st->u.tgl.term_frames);
        p_st->phase = ADV_TGL_PH_PENDING;
    }
    else {
        held_frames = (phc >= p_st->u.tgl.start_phc) ? (phc - p_st->u.tgl.start_phc) : 0U;

        if (p_st->phase == ADV_TGL_PH_PENDING) {
            p_st->deadline = 0U;
            p_st->phase = ADV_TGL_PH_IDLE;

            if (held_frames >= p_st->u.tgl.term_frames) {
                /* 长按：按普通按键处理，锁存状态一并清除 */
                if (p_st->u.tgl.code.code == 0U) {
                    p_st->u.tgl.code = p_st->u.tgl.tap_code;
                    if (adv_out_kc_valid(&p_st->u.tgl.code)) {
                        adv_vkey_apply(&p_st->u.tgl.code, true);
                    }
                }
                if (p_st->u.tgl.code.code != 0U) {
                    adv_vkey_apply(&p_st->u.tgl.code, false);
                }
                p_st->u.tgl.code.code = 0U;
                p_st->u.tgl.latched = 0U;
            }
            else if (p_st->u.tgl.latched != 0U) {
                if (p_st->u.tgl.code.code != 0U) {
                    adv_vkey_apply(&p_st->u.tgl.code, false);
                }
                p_st->u.tgl.code.code = 0U;
                p_st->u.tgl.latched = 0U;
            }
            else {
                p_st->u.tgl.code = p_st->u.tgl.tap_code;
                adv_vkey_apply(&p_st->u.tgl.code, true);
                p_st->u.tgl.latched = 1U;
            }
        }
        else if (p_st->phase == ADV_TGL_PH_MOMENTARY) {
            if (p_st->u.tgl.code.code != 0U) {
                adv_vkey_apply(&p_st->u.tgl.code, false);
            }
            p_st->u.tgl.code.code = 0U;
            p_st->u.tgl.latched = 0U;
            p_st->deadline = 0U;
            p_st->phase = ADV_TGL_PH_IDLE;
        }
    }
}

void adv_tgl_to(keyadv_sta_t *p_st, uint8_t ki, uint32_t now)
{
    uint32_t elapsed;

    if (p_st->phase == ADV_TGL_PH_PENDING) {
        if (!adv_key_still_down(ki)) {
            p_st->deadline = now + adv_frames_to_ticks(p_st->u.tgl.term_frames);
            return;
        }

        elapsed = g_keyevt[ki].phc - p_st->u.tgl.start_phc;
        if (elapsed < p_st->u.tgl.term_frames) {
            p_st->deadline = now + adv_frames_to_ticks(p_st->u.tgl.term_frames - elapsed);
            return;
        }

        p_st->deadline = 0U;
        if (p_st->u.tgl.code.code == 0U) {
            p_st->u.tgl.code = p_st->u.tgl.tap_code;
            if (adv_out_kc_valid(&p_st->u.tgl.code)) {
                adv_vkey_apply(&p_st->u.tgl.code, true);
            }
        }
        p_st->phase = ADV_TGL_PH_MOMENTARY;
        return;
    }

    p_st->deadline = 0U;
}

void adv_tgl_clr(keyadv_sta_t *p_st, uint8_t ki)
{
    (void)ki;
    if (p_st->u.tgl.code.code != 0U) {
        (void)adv_out_up(&p_st->u.tgl.code);
    }
    _tgl_reset(p_st);
}
