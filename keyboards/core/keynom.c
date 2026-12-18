/**
 * @Brief:  key normal trigger：普通触发/释放点位计算与 MPT 触发点覆盖。
 */
#include "keynom.h"
#include "keyevt.h"
#include "keyprop.h"
#include "keymagnet.h"
#include "keymap.h"
#include "keycode.h"
#include "keyadv.h"

/* MPT 物理键以最浅一级深度作为按下阈值；抬起阈值留出回差避免边界抖动。 */
#define KEYNOM_MPT_RELEASE_HYST_UM (30.0f)

static uint16_t s_nom_pv[KBD_KEY_MAX];
static uint16_t s_nom_rv[KBD_KEY_MAX];

/* 重新计算普通触发/释放阈值，再按当前键位映射应用 MPT 覆盖。 */
void keynom_reload(void)
{
    for (uint8_t ki = 0U; ki < KBD_KEY_MAX; ki++) {
        const keyattr_t *p_attr = &g_obkp.attr[ki];

        s_nom_pv[ki] = keymag_du2pt(ki, p_attr->nom.dst_p);
        s_nom_rv[ki] = keymag_du2pt(ki, p_attr->nom.dst_r);
    }
    keynom_update_trg();
}

void keynom_init(void)
{
    keynom_reload();
}

/* 按当前有效层的键位映射切换阈值：MPT 键以配置中最浅一级深度触发，其余键使用普通阈值。 */
void keynom_update_trg(void)
{
    uint8_t layer = keymap_get_effective_layer();

    for (uint8_t ki = 0U; ki < KBD_KEY_MAX; ki++) {
        keyevt_t *p_evt = &g_keyevt[ki];
        const rotkc_t *p_lkc = (const rotkc_t *)&_keymap_get_lkc(&g_obm, layer, ki);
        uint16_t first_um = 0U;

        if ((p_lkc->ty == KCT_ADV) && (p_lkc->adv.sy == ADV_MPT)) {
            uint8_t idx = (uint8_t)p_lkc->adv.co;

            if ((idx < KBD_ADV_MPT_MAX) && keyadv_slot_used(ADV_MPT, idx)) {
                const kadv_mpt_t *p_mpt = &g_oba.mpt[idx];

                for (uint8_t lv = 0U; lv < KBD_ADV_MPT_LEVELS; lv++) {
                    uint16_t depth = p_mpt->depth[lv];

                    if ((depth != 0U) && ((first_um == 0U) || (depth < first_um))) {
                        first_um = depth;
                    }
                }
            }
        }

        if (first_um != 0U) {
            float dist = (float)first_um;
            float rls = (dist > KEYNOM_MPT_RELEASE_HYST_UM) ? (dist - KEYNOM_MPT_RELEASE_HYST_UM) : 0.0f;

            p_evt->pv = keymag_du2pt(ki, dist);
            p_evt->rv = keymag_du2pt(ki, rls);
        }
        else {
            p_evt->pv = s_nom_pv[ki];
            p_evt->rv = s_nom_rv[ki];
        }
    }
}
