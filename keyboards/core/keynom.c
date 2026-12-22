/**
 * @Brief:  key normal trigger：普通触发/释放点位计算与 MPT/DKS 触发点覆盖。
 */
#include "keynom.h"
#include "keyevt.h"
#include "keyprop.h"
#include "keymagnet.h"
#include "keymap.h"
#include "keycode.h"
#include "keyadv.h"

/* MPT 最浅级作为按下阈值，释放阈值留 30µm 回差。 */
#define KEYNOM_MPT_RELEASE_HYST_UM (30U)
/* DKS 顶部阈值作为按下/释放阈值，释放比按下浅 100µm（与量产 sk_dks.c 的 -0.1mm 偏移一致）。 */
#define KEYNOM_DKS_TOP_RELEASE_UM  (100U)

static uint16_t s_nom_pv[KBD_KEY_MAX];
static uint16_t s_nom_rv[KBD_KEY_MAX];

/* 重新计算普通触发/释放阈值，再按当前键位映射应用 MPT/DKS 覆盖。 */
void keynom_reload(void)
{
    for (uint8_t ki = 0U; ki < KBD_KEY_MAX; ki++) {
        const keyattr_t *p_attr = &g_obkp.attr[ki];
        keyevt_t *p_evt = &g_keyevt[ki];
        keymag_t *p_mag = &g_keymag[ki];

        s_nom_pv[ki] = _keymag_du2pt(p_evt, p_mag, p_attr->nom.dst_p);
        s_nom_rv[ki] = _keymag_du2pt(p_evt, p_mag, p_attr->nom.dst_r);
    }
    keynom_update_trg();
}

void keynom_init(void)
{
    keynom_reload();
}

/* 按当前有效层的键位映射切换阈值：MPT 取最浅一级、DKS 取顶部阈值，其余键使用普通阈值。 */
void keynom_update_trg(void)
{
    uint8_t layer = keymap_get_effective_layer();

    for (uint8_t ki = 0U; ki < KBD_KEY_MAX; ki++) {
        keyevt_t *p_evt = &g_keyevt[ki];
        keymag_t *p_mag = &g_keymag[ki];
        const rotkc_t *p_lkc = (const rotkc_t *)&_keymap_get_lkc(&g_obm, layer, ki);
        uint16_t press_um = 0U;
        uint16_t release_um = 0U;

        if (p_lkc->ty == KCT_ADV) {
            uint8_t idx = (uint8_t)p_lkc->adv.co;

            if ((p_lkc->adv.sy == ADV_MPT) && (idx < KBD_ADV_MPT_MAX) && keyadv_slot_used(ADV_MPT, idx)) {
                const kadv_mpt_t *p_mpt = &g_oba.mpt[idx];

                for (uint8_t lv = 0U; lv < KBD_ADV_MPT_LEVELS; lv++) {
                    uint16_t depth = p_mpt->depth[lv];

                    if ((depth != 0U) && ((press_um == 0U) || (depth < press_um))) {
                        press_um = depth;
                    }
                }
                if (press_um != 0U) {
                    release_um = (press_um > KEYNOM_MPT_RELEASE_HYST_UM) ?
                                     (uint16_t)(press_um - KEYNOM_MPT_RELEASE_HYST_UM) : 0U;
                }
            }
            else if ((p_lkc->adv.sy == ADV_DKS) && (idx < KBD_ADV_DKS_MAX) && keyadv_slot_used(ADV_DKS, idx)) {
                const kadv_dks_t *p_dks = &g_oba.dks[idx];

                press_um = p_dks->top_depth;
                release_um = (p_dks->top_depth > KEYNOM_DKS_TOP_RELEASE_UM) ?
                                 (uint16_t)(p_dks->top_depth - KEYNOM_DKS_TOP_RELEASE_UM) : 0U;
            }
        }

        if (press_um != 0U) {
            p_evt->thvp = _keymag_du2pt(p_evt, p_mag, (float)press_um);
            p_evt->thvr = _keymag_du2pt(p_evt, p_mag, (float)release_um);
        }
        else {
            p_evt->thvp = s_nom_pv[ki];
            p_evt->thvr = s_nom_rv[ki];
        }
    }
}
