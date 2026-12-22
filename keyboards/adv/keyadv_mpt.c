/**
 * @Brief:  MPT：磁轴多段触发（参考 demo adv_mpt.c）。
 * @Note:   按下期间每 1 ms 轮询行程深度，按各级 depth 触发对应键码；
 *          释放方向带 30µm 回差，避免深度临界抖动。
 */
#include "keyadv_int.h"
#include "keyevt.h"

#define ADV_MPT_RELEASE_HYST_UM (30)

enum {
    ADV_MPT_PH_IDLE = 0,
    ADV_MPT_PH_ACTIVE,
};

static void _mpt_reset(keyadv_sta_t *p_st)
{
    keyadv_sta_mpt_t *p_mpt = &p_st->u.mpt;
    
    memset(p_mpt, 0, sizeof(keyadv_sta_mpt_t));
    p_st->phase = ADV_MPT_PH_IDLE;
    p_st->deadline = 0U;
}

/* 轮询当前行程，按当前深度同步各级按键的按下/释放状态。 */
static void _mpt_poll(keyadv_sta_t *p_st, uint8_t ki)
{
    keyadv_sta_mpt_t *p_mpt = &p_st->u.mpt;
    keyevt_t *p_evt = &g_keyevt[ki];
    float df = p_evt->d;
    int32_t depth = (df > 0.0f) ? (int32_t)(df + 0.5f) : 0;

    for (uint8_t i = 0U; i < KBD_ADV_MPT_LEVELS; i++) {
        uint8_t bit = (uint8_t)(1U << i);
        uint16_t level = p_mpt->depth[i];

        if ((level == 0U) || !adv_out_kc_valid(&p_mpt->code[i])) {
            continue;
        }
        if (depth >= (int32_t)level) {
            if ((p_mpt->mask & bit) == 0U) {
                p_mpt->mask |= bit;
                (void)adv_out_down(&p_mpt->code[i]);
            }
        }
        else if ((depth == 0) || ((depth + ADV_MPT_RELEASE_HYST_UM) <= (int32_t)level)) {
            if ((p_mpt->mask & bit) != 0U) {
                p_mpt->mask &= (uint8_t)~bit;
                (void)adv_out_up(&p_mpt->code[i]);
            }
        }
    }
}

static void _mpt_release_mask(keyadv_sta_t *p_st)
{
    keyadv_sta_mpt_t *p_mpt = &p_st->u.mpt;

    for (uint8_t i = 0U; i < KBD_ADV_MPT_LEVELS; i++) {
        if ((p_mpt->mask & (1U << i)) != 0U) {
            (void)adv_out_up(&p_mpt->code[i]);
        }
    }
}

void adv_mpt_evt(keyadv_sta_t *p_st, const adv_evt_t *evt, const rotkc_t *p_kc, uint32_t now)
{
    uint8_t ki = evt->ki;
    bool pressed = (evt->act == ADV_EVT_DOWN);
    uint32_t phc = evt->phc;
    keyadv_sta_mpt_t *p_mpt = &p_st->u.mpt;
    uint8_t idx = (uint8_t)p_kc->adv.co;
    kadv_mpt_t slot;
    bool enabled = false;

    (void)phc;
    if ((idx >= KBD_ADV_MPT_MAX) || !keyadv_slot_read(ADV_MPT, idx, &slot)) {
        return;
    }

    for (uint8_t i = 0U; i < KBD_ADV_MPT_LEVELS; i++) {
        if ((slot.depth[i] != 0U) && adv_out_kc_valid(&slot.code[i])) {
            enabled = true;
            break;
        }
    }

    if (pressed) {
        if (p_st->phase != ADV_MPT_PH_IDLE) {
            adv_mpt_clr(p_st, ki);
        }
        if (!enabled) {
            return;
        }

        p_mpt->idx = idx;
        p_mpt->mask = 0U;
        for (uint8_t i = 0U; i < KBD_ADV_MPT_LEVELS; i++) {
            p_mpt->depth[i] = slot.depth[i];
            p_mpt->code[i] = slot.code[i];
        }
        p_st->deadline = now + 1U;
        p_st->phase = ADV_MPT_PH_ACTIVE;
        _mpt_poll(p_st, ki);
    }
    else {
        if (p_st->phase == ADV_MPT_PH_ACTIVE) {
            _mpt_poll(p_st, ki);
            if (p_mpt->mask == 0U) {
                _mpt_reset(p_st);
            }
            else {
                p_st->deadline = now + 1U;
            }
        }
    }
}

void adv_mpt_to(keyadv_sta_t *p_st, uint8_t ki, uint32_t now)
{
    keyadv_sta_mpt_t *p_mpt = &p_st->u.mpt;
    if (p_st->phase == ADV_MPT_PH_ACTIVE) {
        _mpt_poll(p_st, ki);
        if ((p_mpt->mask == 0U) && !adv_key_still_down(ki)) {
            _mpt_reset(p_st);
        }
        else {
            p_st->deadline = now + 1U;
        }
        return;
    }
    p_st->deadline = 0U;
}

void adv_mpt_clr(keyadv_sta_t *p_st, uint8_t ki)
{
    (void)ki;
    _mpt_release_mask(p_st);
    _mpt_reset(p_st);
}
