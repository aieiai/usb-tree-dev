/**
 * @Brief:  SOCD 方向净化（参考 demo adv_socd.c）。
 * @Note:   两个物理键分别映射为 ADV_SOCD 的 A/B 侧（adv.co = idx<<1 | side），
 *          每个槽位保存两侧输出码和判定模式。
 */
#include "keyadv_int.h"

#define ADV_SOCD_SIDE_A    (0U)
#define ADV_SOCD_SIDE_B    (1U)
#define ADV_SOCD_SIDE_NONE (2U)

typedef struct {
    uint8_t  down[2];
    uint8_t  out[2];
    uint8_t  last;
    uint8_t  mode;
    rotkc_t  code[2];
} adv_socd_grp_st_t;

static adv_socd_grp_st_t m_socd[KBD_ADV_SOCD_MAX];

static void _socd_group_reset(uint8_t idx)
{
    memset(&m_socd[idx], 0, sizeof(m_socd[idx]));
    m_socd[idx].last = ADV_SOCD_SIDE_NONE;
    m_socd[idx].mode = ADV_SOCD_MODE_OFF;
}

static void _socd_recalc(adv_socd_grp_st_t *p_grp)
{
    bool a = (p_grp->down[ADV_SOCD_SIDE_A] != 0U);
    bool b = (p_grp->down[ADV_SOCD_SIDE_B] != 0U);
    bool out[2] = {false, false};

    switch (p_grp->mode) {
        case ADV_SOCD_MODE_NEUTRAL:
            out[ADV_SOCD_SIDE_A] = a && !b;
            out[ADV_SOCD_SIDE_B] = b && !a;
            break;

        case ADV_SOCD_MODE_LAST:
            if (a && !b) {
                out[ADV_SOCD_SIDE_A] = true;
            }
            else if (!a && b) {
                out[ADV_SOCD_SIDE_B] = true;
            }
            else if (a && b) {
                out[ADV_SOCD_SIDE_A] = (p_grp->last == ADV_SOCD_SIDE_A);
                out[ADV_SOCD_SIDE_B] = (p_grp->last == ADV_SOCD_SIDE_B);
            }
            break;

        case ADV_SOCD_MODE_A:
            out[ADV_SOCD_SIDE_A] = a;
            out[ADV_SOCD_SIDE_B] = b && !a;
            break;

        case ADV_SOCD_MODE_B:
            out[ADV_SOCD_SIDE_A] = a && !b;
            out[ADV_SOCD_SIDE_B] = b;
            break;

        case ADV_SOCD_MODE_OFF:
        default:
            out[ADV_SOCD_SIDE_A] = a;
            out[ADV_SOCD_SIDE_B] = b;
            break;
    }

    /* 先释放再按下，避免切换方向时两个对向键同时处于按下状态 */
    for (uint8_t side = 0U; side < 2U; side++) {
        if ((p_grp->out[side] != 0U) && !out[side]) {
            if (adv_out_kc_valid(&p_grp->code[side])) {
                adv_vkey_apply(&p_grp->code[side], false);
            }
            p_grp->out[side] = 0U;
        }
    }
    for (uint8_t side = 0U; side < 2U; side++) {
        if ((p_grp->out[side] == 0U) && out[side]) {
            if (adv_out_kc_valid(&p_grp->code[side])) {
                adv_vkey_apply(&p_grp->code[side], true);
            }
            p_grp->out[side] = 1U;
        }
    }
}

void adv_socd_evt(keyadv_sta_t *p_st, const adv_evt_t *evt, const rotkc_t *p_kc, uint32_t now)
{
    uint8_t ki = evt->ki;
    bool pressed = (evt->act == ADV_EVT_DOWN);
    uint32_t phc = evt->phc;
    uint16_t raw = p_kc->adv.co;
    uint8_t idx = (uint8_t)(raw >> 1);
    uint8_t side = (uint8_t)(raw & 1U);
    adv_socd_grp_st_t *p_grp;
    kadv_socd_t slot;

    (void)ki;
    (void)phc;
    (void)now;

    if (idx >= KBD_ADV_SOCD_MAX) {
        return;
    }
    p_st->u.socd.idx = idx;
    p_st->u.socd.side = side;
    p_st->u.socd.active = 1U;
    p_grp = &m_socd[idx];

    if (pressed) {
        if (keyadv_slot_read(ADV_SOCD, idx, &slot)) {
            p_grp->mode = slot.mode;
            p_grp->code[ADV_SOCD_SIDE_A] = slot.code[ADV_SOCD_SIDE_A];
            p_grp->code[ADV_SOCD_SIDE_B] = slot.code[ADV_SOCD_SIDE_B];
        }
        p_grp->down[side] = 1U;
        p_grp->last = side;
    }
    else {
        p_grp->down[side] = 0U;
        if (side == p_grp->last) {
            uint8_t other = (uint8_t)(1U - side);

            p_grp->last = (p_grp->down[other] != 0U) ? other : ADV_SOCD_SIDE_NONE;
        }
    }

    _socd_recalc(p_grp);
}

void adv_socd_to(keyadv_sta_t *p_st, uint8_t ki, uint32_t now)
{
    (void)ki;
    (void)now;
    p_st->deadline = 0U;
}

void adv_socd_clr(keyadv_sta_t *p_st, uint8_t ki)
{
    uint8_t idx = p_st->u.socd.idx;
    adv_socd_grp_st_t *p_grp;

    (void)ki;
    if (idx < KBD_ADV_SOCD_MAX) {
        p_grp = &m_socd[idx];
        for (uint8_t side = 0U; side < 2U; side++) {
            if ((p_grp->out[side] != 0U) && adv_out_kc_valid(&p_grp->code[side])) {
                (void)adv_out_up(&p_grp->code[side]);
            }
        }
        _socd_group_reset(idx);
    }
    memset(&p_st->u, 0, sizeof(p_st->u));
    p_st->phase = 0U;
    p_st->deadline = 0U;
}

void adv_socd_rst(void)
{
    for (uint8_t i = 0U; i < KBD_ADV_SOCD_MAX; i++) {
        adv_socd_grp_st_t *p_grp = &m_socd[i];

        /* panic 后账本已清空，这里仅清除运行状态；初始化时同样安全。 */
        for (uint8_t side = 0U; side < 2U; side++) {
            if ((p_grp->out[side] != 0U) && adv_out_kc_valid(&p_grp->code[side])) {
                (void)adv_out_up(&p_grp->code[side]);
            }
        }
        _socd_group_reset(i);
    }
}
