/**
 * @Brief:  SOCD 方向净化
 * @Note:   两个物理键分别映射为 ADV_SOCD 的 A/B 侧（adv.co = idx<<1 | side），
 *          每个槽位保存两侧输出码和判定模式；运行期按 idx 动态查找活动组。
 */
#include "keyadv_int.h"

#define ADV_SOCD_SIDE_A    (0U)
#define ADV_SOCD_SIDE_B    (1U)
#define ADV_SOCD_SIDE_NONE (2U)

typedef struct {
    rotkc_t  code[2];
    uint8_t  down[2];
    uint8_t  out[2];
    uint16_t idx;
    uint8_t  used;
    uint8_t  last;
    uint8_t  mode;
} adv_socd_grp_st_t;

/* 同时处于按下状态的方向组数量不可能超过物理键数。 */
static adv_socd_grp_st_t m_socd[KBD_KEY_MAX];

static void _socd_group_reset(adv_socd_grp_st_t *p_grp)
{
    memset(p_grp, 0, sizeof(*p_grp));
    p_grp->last = ADV_SOCD_SIDE_NONE;
    p_grp->mode = ADV_SOCD_MODE_OFF;
}

static adv_socd_grp_st_t *_socd_find(uint16_t idx)
{
    for (uint8_t i = 0U; i < KBD_KEY_MAX; i++) {
        if ((m_socd[i].used != 0U) && (m_socd[i].idx == idx)) {
            return &m_socd[i];
        }
    }
    return NULL;
}

static adv_socd_grp_st_t *_socd_get(uint16_t idx)
{
    adv_socd_grp_st_t *p_grp = _socd_find(idx);

    if (p_grp != NULL) {
        return p_grp;
    }
    for (uint8_t i = 0U; i < KBD_KEY_MAX; i++) {
        if (m_socd[i].used == 0U) {
            p_grp = &m_socd[i];
            _socd_group_reset(p_grp);
            p_grp->used = 1U;
            p_grp->idx = idx;
            return p_grp;
        }
    }
    return NULL;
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

void adv_socd_evt(keyadv_sta_t *p_st, const adv_evt_t *evt, const rotkc_t *pkc, uint32_t now)
{
    bool pressed = (evt->act == ADV_EVT_DOWN);
    uint16_t raw = pkc->adv.idx;
    uint16_t idx = (uint16_t)(raw >> 1);
    uint8_t side = (uint8_t)(raw & 1U);
    adv_socd_grp_st_t *p_grp;
    kadv_socd_t slot;

    (void)now;
    p_st->u.socd.idx = idx;
    p_st->u.socd.side = side;
    p_st->u.socd.active = 1U;

    if (pressed) {
        p_grp = _socd_get(idx);
        if (p_grp == NULL) {
            return;
        }
        if (keyadv_slot_read(ADV_SOCD, idx, &slot)) {
            p_grp->mode = slot.mode;
            p_grp->code[ADV_SOCD_SIDE_A] = slot.code[ADV_SOCD_SIDE_A];
            p_grp->code[ADV_SOCD_SIDE_B] = slot.code[ADV_SOCD_SIDE_B];
        }
        p_grp->down[side] = 1U;
        p_grp->last = side;
    }
    else {
        p_grp = _socd_find(idx);
        if (p_grp == NULL) {
            p_st->u.socd.active = 0U;
            return;
        }
        p_grp->down[side] = 0U;
        if (side == p_grp->last) {
            uint8_t other = (uint8_t)(1U - side);

            p_grp->last = (p_grp->down[other] != 0U) ? other : ADV_SOCD_SIDE_NONE;
        }
    }

    _socd_recalc(p_grp);
    if ((p_grp->down[0] == 0U) && (p_grp->down[1] == 0U)) {
        _socd_group_reset(p_grp);
        p_st->u.socd.active = 0U;
    }
}

void adv_socd_to(keyadv_sta_t *p_st, uint8_t ki, uint32_t now)
{
    (void)ki;
    (void)now;
    p_st->deadline = 0U;
}

void adv_socd_clr(keyadv_sta_t *p_st, uint8_t ki)
{
    uint16_t idx = p_st->u.socd.idx;
    adv_socd_grp_st_t *p_grp = _socd_find(idx);

    (void)ki;
    if (p_grp != NULL) {
        for (uint8_t side = 0U; side < 2U; side++) {
            if ((p_grp->out[side] != 0U) && adv_out_kc_valid(&p_grp->code[side])) {
                (void)adv_out_up(&p_grp->code[side]);
            }
        }
        _socd_group_reset(p_grp);
    }
    memset(&p_st->u, 0, sizeof(p_st->u));
    p_st->phase = 0U;
    p_st->deadline = 0U;
}

void adv_socd_rst(void)
{
    for (uint8_t i = 0U; i < KBD_KEY_MAX; i++) {
        adv_socd_grp_st_t *p_grp = &m_socd[i];

        if (p_grp->used == 0U) {
            continue;
        }
        for (uint8_t side = 0U; side < 2U; side++) {
            if ((p_grp->out[side] != 0U) && adv_out_kc_valid(&p_grp->code[side])) {
                (void)adv_out_up(&p_grp->code[side]);
            }
        }
        _socd_group_reset(p_grp);
    }
}
