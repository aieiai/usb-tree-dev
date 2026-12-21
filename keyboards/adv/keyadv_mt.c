/**
 * @Brief:  Mod Tap：按住出 hold，点按出 tap（参考 demo adv_mt.c）。
 */
#include "keyadv_int.h"
#include "keyevt.h"

enum {
    ADV_MT_PH_IDLE = 0,
    ADV_MT_PH_PENDING,      /* 按下后等待 tapping term */
    ADV_MT_PH_HOLD,         /* hold 码已输出 */
    ADV_MT_PH_TAP_WAIT,     /* tap 码已输出，等待最小保持时间后释放 */
};

static void _mt_reset(keyadv_sta_t *p_st)
{
    keyadv_sta_mt_t *p_mt = &p_st->u.mt;
    memset(p_mt, 0, sizeof(keyadv_sta_mt_t));
    p_st->phase = ADV_MT_PH_IDLE;
    p_st->deadline = 0U;
}

void adv_mt_evt(keyadv_sta_t *p_st, const adv_evt_t *evt, const rotkc_t *p_kc, uint32_t now)
{
    uint8_t ki = evt->ki;
    bool pressed = (evt->act == ADV_EVT_DOWN);
    uint32_t phc = evt->phc;
    keyadv_sta_mt_t *p_mt = &p_st->u.mt;
    uint8_t idx = (uint8_t)p_kc->adv.co;
    kadv_mt_t slot;
    uint32_t held_frames;

    (void)ki;
    if ((idx >= KBD_ADV_MT_MAX) || !keyadv_slot_read(ADV_MT, idx, &slot)) {
        return;
    }

    if (pressed) {
        if (p_st->phase != ADV_MT_PH_IDLE) {
            if (p_mt->code.code != 0U) {
                adv_vkey_apply(&p_mt->code, false);
            }
            _mt_reset(p_st);
        }

        if (!adv_out_kc_valid(&slot.tap_code) && !adv_out_kc_valid(&slot.hold_code)) {
            return;
        }

        p_mt->idx = idx;
        p_mt->flags = slot.flags;
        p_mt->tap_code = slot.tap_code;
        p_mt->hold_code = slot.hold_code;
        p_mt->start_phc = phc;
        p_mt->term_frames = adv_term_frames(slot.tap_ms);
        p_st->deadline = now + adv_frames_to_ticks(p_mt->term_frames);
        p_st->phase = ADV_MT_PH_PENDING;
    }
    else {
        held_frames = (phc >= p_mt->start_phc) ? (phc - p_mt->start_phc) : 0U;

        if (p_st->phase == ADV_MT_PH_PENDING) {
            p_st->deadline = 0U;
            p_st->phase = ADV_MT_PH_IDLE;

            if (held_frames >= p_mt->term_frames) {
                /* 超时处理没来得及执行时，按 hold 处理并立即释放 */
                if (adv_out_kc_valid(&p_mt->hold_code)) {
                    p_mt->code = p_mt->hold_code;
                    adv_vkey_apply(&p_mt->code, true);
                    adv_vkey_apply(&p_mt->code, false);
                }
                _mt_reset(p_st);
            }
            else if (adv_out_kc_valid(&p_mt->tap_code)) {
                p_mt->code = p_mt->tap_code;
                adv_vkey_apply(&p_mt->code, true);
                p_st->deadline = now + pdMS_TO_TICKS(adv_tap_hold_ms());
                p_st->phase = ADV_MT_PH_TAP_WAIT;
            }
        }
        else if (p_st->phase == ADV_MT_PH_HOLD) {
            if (p_mt->code.code != 0U) {
                adv_vkey_apply(&p_mt->code, false);
            }
            _mt_reset(p_st);
        }
        else if (p_st->phase == ADV_MT_PH_TAP_WAIT) {
            /* 连续快速点击时保持 tap 输出，只顺延释放时间 */
            p_st->deadline = now + pdMS_TO_TICKS(adv_tap_hold_ms());
        }
    }
}

void adv_mt_to(keyadv_sta_t *p_st, uint8_t ki, uint32_t now)
{
    keyadv_sta_mt_t *p_mt = &p_st->u.mt;
    uint32_t elapsed;

    if (p_st->phase == ADV_MT_PH_PENDING) {
        /* 已释放的键交给释放事件按 evt.phc 判定，避免 phc 归零误判 */
        if (!adv_key_still_down(ki)) {
            p_st->deadline = now + adv_frames_to_ticks(p_mt->term_frames);
            return;
        }

        elapsed = g_keyevt[ki].phc - p_mt->start_phc;
        if (elapsed < p_mt->term_frames) {
            p_st->deadline = now + adv_frames_to_ticks(p_mt->term_frames - elapsed);
            return;
        }

        p_st->deadline = 0U;
        if (adv_out_kc_valid(&p_mt->hold_code)) {
            p_mt->code = p_mt->hold_code;
            adv_vkey_apply(&p_mt->code, true);
        }
        p_st->phase = ADV_MT_PH_HOLD;
        return;
    }

    if (p_st->phase == ADV_MT_PH_TAP_WAIT) {
        p_st->deadline = 0U;
        if (p_mt->code.code != 0U) {
            adv_vkey_apply(&p_mt->code, false);
        }
        _mt_reset(p_st);
        return;
    }

    p_st->deadline = 0U;
}

void adv_mt_clr(keyadv_sta_t *p_st, uint8_t ki)
{
    (void)ki;
    keyadv_sta_mt_t *p_mt = &p_st->u.mt;
    if (p_mt->code.code != 0U) {
        (void)adv_out_up(&p_mt->code);
    }
    _mt_reset(p_st);
}
