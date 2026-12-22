/**
 * @Brief:  RS（Rappy Snappy）：监测映射为 A/B 侧的两个物理键，输出行程更深的一侧。
 * @Note:   与 demo SOCD 相同的映射方式（adv.co = idx<<1 | side），槽位保存两侧
 *          输出码和同深度判定模式；两键都按下时每 1 ms 轮询一次深度。
 */
#include "keyadv_int.h"
#include "keyevt.h"

#define RS_PAIR_NONE (0xFFU)
/* 深度比较回差（µm），避免两键深度接近时输出来回抖动。 */
#define RS_HYST_UM   (50.0f)

typedef struct {
    uint8_t  used;
    uint8_t  down[2];
    uint8_t  out;      /* 0：无输出；1：输出 side0；2：输出 side1 */
    uint8_t  last;     /* 最近按下的一侧 0/1 */
    uint8_t  mode;
    uint8_t  keys[2];
    rotkc_t  code[2];
} adv_rs_grp_st_t;

static adv_rs_grp_st_t m_rs[KBD_ADV_RS_MAX];

static void _rs_group_reset(uint8_t idx)
{
    memset(&m_rs[idx], 0, sizeof(m_rs[idx]));
    m_rs[idx].last = RS_PAIR_NONE;
}

static float _rs_depth(uint8_t ki)
{
    float dst;
    keyevt_t *p_evt = &g_keyevt[ki];

    if (ki >= KBD_KEY_MAX) {
        return 0.0f;
    }
    dst = p_evt->d;
    return (dst > 0.0f) ? dst : 0.0f;
}

/* 计算应当输出的一侧：0 无输出，1 side0，2 side1。 */
static uint8_t _rs_want(const adv_rs_grp_st_t *p_grp)
{
    if ((p_grp->down[0] != 0U) && (p_grp->down[1] != 0U)) {
        float d0 = _rs_depth(p_grp->keys[0]);
        float d1 = _rs_depth(p_grp->keys[1]);

        if (d0 > (d1 + RS_HYST_UM)) {
            return 1U;
        }
        if (d1 > (d0 + RS_HYST_UM)) {
            return 2U;
        }
        switch (p_grp->mode) {
            case ADV_SOCD_MODE_A:
                return 1U;
            case ADV_SOCD_MODE_B:
                return 2U;
            case ADV_SOCD_MODE_NEUTRAL:
                return 0U;
            case ADV_SOCD_MODE_LAST:
            case ADV_SOCD_MODE_OFF:
            default:
                return (p_grp->last == 0U) ? 1U : 2U;
        }
    }
    if (p_grp->down[0] != 0U) {
        return 1U;
    }
    if (p_grp->down[1] != 0U) {
        return 2U;
    }
    return 0U;
}

static void _rs_recalc(adv_rs_grp_st_t *p_grp)
{
    uint8_t want = _rs_want(p_grp);

    if (want == p_grp->out) {
        return;
    }
    if (p_grp->out != 0U) {
        if (adv_out_kc_valid(&p_grp->code[p_grp->out - 1U])) {
            adv_vkey_apply(&p_grp->code[p_grp->out - 1U], false);
        }
        p_grp->out = 0U;
    }
    if (want != 0U) {
        if (adv_out_kc_valid(&p_grp->code[want - 1U])) {
            adv_vkey_apply(&p_grp->code[want - 1U], true);
        }
        p_grp->out = want;
    }
}

void adv_rs_evt(keyadv_sta_t *p_st, const adv_evt_t *evt, const rotkc_t *p_kc, uint32_t now)
{
    uint8_t ki = evt->ki;
    bool pressed = (evt->act == ADV_EVT_DOWN);
    uint32_t phc = evt->phc;
    uint16_t raw = p_kc->adv.co;
    uint8_t idx = (uint8_t)(raw >> 1);
    uint8_t side = (uint8_t)(raw & 1U);
    adv_rs_grp_st_t *p_grp;
    kadv_rs_t slot;

    (void)phc;

    if (idx >= KBD_ADV_RS_MAX) {
        return;
    }
    p_st->u.rs.idx = idx;
    p_st->u.rs.side = side;
    p_st->u.rs.active = 1U;
    p_grp = &m_rs[idx];

    if (pressed) {
        if (keyadv_slot_read(ADV_RS, idx, &slot)) {
            p_grp->used = 1U;
            p_grp->mode = slot.mode;
            p_grp->code[0] = slot.code[0];
            p_grp->code[1] = slot.code[1];
        }
        p_grp->keys[side] = ki;
        p_grp->down[side] = 1U;
        p_grp->last = side;
        _rs_recalc(p_grp);
    }
    else {
        p_grp->down[side] = 0U;
        if ((p_grp->down[0] == 0U) && (p_grp->down[1] == 0U)) {
            if ((p_grp->out != 0U) && adv_out_kc_valid(&p_grp->code[p_grp->out - 1U])) {
                adv_vkey_apply(&p_grp->code[p_grp->out - 1U], false);
            }
            _rs_group_reset(idx);
            p_st->u.rs.active = 0U;
            p_st->deadline = 0U;
            return;
        }
        _rs_recalc(p_grp);
    }

    if ((p_grp->down[0] != 0U) && (p_grp->down[1] != 0U)) {
        p_st->deadline = now + 1U;
    }
    else {
        p_st->deadline = 0U;
    }
}

void adv_rs_to(keyadv_sta_t *p_st, uint8_t ki, uint32_t now)
{
    uint8_t idx = p_st->u.rs.idx;
    adv_rs_grp_st_t *p_grp;

    (void)ki;
    if (idx >= KBD_ADV_RS_MAX) {
        p_st->deadline = 0U;
        return;
    }
    p_grp = &m_rs[idx];
    if ((p_grp->used != 0U) && (p_grp->down[0] != 0U) && (p_grp->down[1] != 0U)) {
        _rs_recalc(p_grp);
        p_st->deadline = now + 1U;
    }
    else {
        p_st->deadline = 0U;
    }
}

void adv_rs_clr(keyadv_sta_t *p_st, uint8_t ki)
{
    uint8_t idx = p_st->u.rs.idx;
    adv_rs_grp_st_t *p_grp;

    (void)ki;
    if (idx < KBD_ADV_RS_MAX) {
        p_grp = &m_rs[idx];
        if ((p_grp->out != 0U) && adv_out_kc_valid(&p_grp->code[p_grp->out - 1U])) {
            (void)adv_out_up(&p_grp->code[p_grp->out - 1U]);
        }
        _rs_group_reset(idx);
    }
    memset(&p_st->u, 0, sizeof(p_st->u));
    p_st->phase = 0U;
    p_st->deadline = 0U;
}

void adv_rs_rst(void)
{
    for (uint8_t i = 0U; i < KBD_ADV_RS_MAX; i++) {
        adv_rs_grp_st_t *p_grp = &m_rs[i];

        if ((p_grp->out != 0U) && adv_out_kc_valid(&p_grp->code[p_grp->out - 1U])) {
            (void)adv_out_up(&p_grp->code[p_grp->out - 1U]);
        }
        _rs_group_reset(i);
    }
}
