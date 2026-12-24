/**
 * @Brief:  END：按下保持输出，松开后点按一次附加键
 */
#include "keyadv_int.h"

enum {
    ADV_END_PH_IDLE = 0,
    ADV_END_PH_HOLD,      /* 按下保持 */
    ADV_END_PH_TAP_WAIT,  /* 松开附加键已输出，等待释放 */
};

static void _end_reset(keyadv_sta_t *p_st)
{
    keyadv_sta_end_t *p_end = &p_st->u.end;

    memset(p_end, 0, sizeof(keyadv_sta_end_t));
    p_st->phase = ADV_END_PH_IDLE;
    p_st->deadline = 0U;
}

void adv_end_evt(keyadv_sta_t *p_st, const adv_evt_t *evt, const rotkc_t *pkc, uint32_t now)
{
    uint8_t ki = evt->ki;
    bool pressed = (evt->act == ADV_EVT_DOWN);
    uint32_t phc = evt->phc;
    keyadv_sta_end_t *p_end = &p_st->u.end;
    uint16_t idx = pkc->adv.idx;
    kadv_end_t slot;

    (void)phc;
    if (!keyadv_slot_read(ADV_END, idx, &slot)) {
        return;
    }

    if (pressed) {
        if (p_st->phase != ADV_END_PH_IDLE) {
            adv_end_clr(p_st, ki);
        }
        if (!adv_out_kc_valid(&slot.code) && !adv_out_kc_valid(&slot.release_code)) {
            return;
        }

        p_end->idx = idx;
        p_end->tap_hold_ms = adv_eff_hold_ms(slot.tap_hold_ms);
        p_end->release_code = slot.release_code;
        p_end->code = adv_out_kc_valid(&slot.code) ? slot.code : (rotkc_t){0};
        if (p_end->code.code != 0U) {
            adv_vkey_apply(&p_end->code, true);
        }
        p_st->phase = ADV_END_PH_HOLD;
    }
    else {
        if (p_st->phase == ADV_END_PH_HOLD) {
            if (p_end->code.code != 0U) {
                adv_vkey_apply(&p_end->code, false);
                p_end->code.code = 0U;
            }

            if (adv_out_kc_valid(&p_end->release_code)) {
                p_end->code = p_end->release_code;
                adv_vkey_apply(&p_end->code, true);
                p_st->deadline = now + pdMS_TO_TICKS(p_end->tap_hold_ms);
                p_st->phase = ADV_END_PH_TAP_WAIT;
            }
            else {
                _end_reset(p_st);
            }
        }
    }
}

void adv_end_to(keyadv_sta_t *p_st, uint8_t ki, uint32_t now)
{
    (void)ki;
    (void)now;
    keyadv_sta_end_t *p_end = &p_st->u.end;

    if (p_st->phase == ADV_END_PH_TAP_WAIT) {
        p_st->deadline = 0U;
        if (p_end->code.code != 0U) {
            adv_vkey_apply(&p_end->code, false);
        }
        _end_reset(p_st);
        return;
    }
    p_st->deadline = 0U;
}

void adv_end_clr(keyadv_sta_t *p_st, uint8_t ki)
{
    (void)ki;
    keyadv_sta_end_t *p_end = &p_st->u.end;

    if (p_end->code.code != 0U) {
        (void)adv_out_up(&p_end->code);
    }
    _end_reset(p_st);
}
