#include "keymagnet.h"
#include "keyaxis.h"
#include "keyprop.h"
#include "keyevt.h"
#include "kbd_config.h"
#include "db.h"

#define TAG "keymagnet: "
#define KEYMAG_TOP_DFT  (KBD_MVOL2ADC(1000))  /* 33% of the ADC range */
#define KEYMAG_BOT_DFT  (KBD_MVOL2ADC(100)) /* 100mV */
#define KEYMAG_DIF_DFT  ((uint16_t)KBD_MVOL2ADC(300)) /* 300mV */

obmag_t g_obmag;
keymag_t g_keymag[KBD_KEY_MAX];

/**
 * @brief:  Convert the point location to the distance from the top of the key to the bottom.
 * @param:  The index of the key.
 * @param:  The point location to convert.
 * @return: The distance from the top of the key to the bottom in um.
 *
 *          The distance is calculated by the following formula.
 *          distance = (point - b) / k
 *          where b is the y-intercept of the line and k is the slope of the line.
 *          The line is defined by the key's attribute, such as the top and bottom values.
 */
// float keymag_pt2du(uint8_t ki, uint16_t point)
// {
//     keymag_t *p_mag = &g_keymag[ki];
//     const keyaxis_para_t *p_axis = (g_keyevt[ki].axis != NULL) ? (const keyaxis_para_t *)g_keyevt[ki].axis : keyaxis_get_para((kaxis_ty)g_obkp.attr[ki].axis.ty);
//     return (p_axis->t2h_dst - (p_mag->k / ((float)point - p_mag->b)));
// }

/**
 * @brief:  Convert the distance from the top of the key to the bottom to the point location.
 * @param:  The index of the key.
 * @param:  The distance from the top of the key to the bottom in um.
 * @return: The point location.
 *
 *          The point location is calculated by the following formula.
 *          point = (distance * k) + b
 *          where b is the y-intercept of the line and k is the slope of the line.
 *          The line is defined by the key's attribute, such as the top and bottom values.
 */
// uint16_t keymag_du2pt(uint8_t ki, float dist_um)
// {
//     keymag_t *p_mag = &g_keymag[ki];
//     const keyaxis_para_t *p_axis = (g_keyevt[ki].axis != NULL) ? (const keyaxis_para_t *)g_keyevt[ki].axis : keyaxis_get_para((kaxis_ty)g_obkp.attr[ki].axis.ty);
//     return (uint16_t)((p_mag->k / (p_axis->t2h_dst - dist_um)) + p_mag->b);
// }

// /**
//  * @brief: Same conversion as _keymag_pt2du_lmt(), for values that are not the
//  *         current event value (for example the unfiltered sensor sample).
//  */
// float keymag_pt2du_lmt(uint8_t ki, uint16_t point)
// {
//     keymag_t *p_mag = &g_keymag[ki];
//     const keyaxis_para_t *p_axis = (g_keyevt[ki].axis != NULL) ? (const keyaxis_para_t *)g_keyevt[ki].axis : keyaxis_get_para((kaxis_ty)g_obkp.attr[ki].axis.ty);
//     float dst = p_axis->t2h_dst - (p_mag->k / ((float)point - p_mag->b));

//     return (dst > (KAXIS_STROKE_MAX * 1.1f)) ? (KEYMAG_BOT_DFT) : dst;
// }

/**
 * @brief:  Update the coefficient that calculates the distance between key.
 * @param:  The index of the key.
 * @return: None
 */
void keymag_update_factor(uint8_t ki)
{
    keymag_t *p_mag = &g_keymag[ki];
    keymag_lmt_t *p_lmt = &g_obmag.cal.lmt[ki];
    const keyaxis_para_t *p_axis = (g_keyevt[ki].axis != NULL) ? (const keyaxis_para_t *)g_keyevt[ki].axis : keyaxis_get_para((kaxis_ty)g_obkp.attr[ki].axis.ty);

    float topv  = p_lmt->top;
    float botv  = p_lmt->bot;
    float t2hdm = p_axis->t2h_dst / 1000.0f;
    float b2hdm = p_axis->b2h_dst / 1000.0f;
    float t2bv  = topv - botv;
    float k     = (KBD_ADC_MVEF / (float)(0x01 << KBD_ADC_BIT) * t2bv) / ((1.0f / t2hdm) - (1.0f / b2hdm));
    float b     = (KBD_ADC_MVEF / (float)(0x01 << KBD_ADC_BIT) * topv) - (k / t2hdm);
    p_mag->k    = (1000.0f * 1000.0f / (KBD_ADC_MVEF * 1000.0f) * (float)(0x01 << KBD_ADC_BIT)) * k;
    p_mag->b    = (1000.0f * (float)(0x01 << KBD_ADC_BIT) / (KBD_ADC_MVEF * 1000.0f)) * b;
}

bool keymag_lmt_valid(const keymag_lmt_t *p_lmt)
{
    return (p_lmt->max > p_lmt->min) && ((p_lmt->max - p_lmt->min) >= KEYMAG_DIF_DFT);
}

static bool _keymag_cal_valid(const keymag_cal_t *p_cal)
{
    if ((p_cal->magic != MAGIC_OBMAG) || (p_cal->version != OBMAG_VER)) {
        return false;
    }
    for (uint8_t ki = 0U; ki < KBD_KEY_MAX; ki++) {
        if (!keymag_lmt_valid(&p_cal->lmt[ki])) {
            return false;
        }
    }
    return true;
}

static void _keymag_cal_defaults(keymag_cal_t *p_cal, const char *name)
{
    memset(p_cal, 0, sizeof(*p_cal));
    p_cal->magic = MAGIC_OBMAG;
    p_cal->version = OBMAG_VER;
    (void)strncpy((char *)p_cal->name, name, sizeof(p_cal->name) - 1U);

    for (uint8_t ki = 0U; ki < KBD_KEY_MAX; ki++) {
        p_cal->lmt[ki].top = KEYMAG_TOP_DFT;
        p_cal->lmt[ki].bot = KEYMAG_BOT_DFT;
    }
}

static void _keymag_load_defaults(void)
{
    _keymag_cal_defaults(&g_obmag.cal, "Magnet");
    _keymag_cal_defaults(&g_obmag.cal_bak, "Magnet");
}

rotsta_t obmag_db_register(void)
{
    rotsta_t result = rotsta_success;

    result = db_register(DB_ITEM_OBMAG, &g_obmag, (uint32_t)sizeof(g_obmag));
    if (result != rotsta_success) {
        printf(TAG "obmag register failed: 0x%08x\r\n", (unsigned)result);
        return result;
    }

    if (!_keymag_cal_valid(&g_obmag.cal)) {
        printf(TAG "cal invalid (magic=0x%08x ver=%u), write defaults\r\n", (unsigned)g_obmag.cal.magic, (unsigned)g_obmag.cal.version);
        _keymag_load_defaults();
        result = db_update(DB_ITEM_OBMAG, DB_SAVE_TY_NOW);
        if (result != rotsta_success) {
            printf(TAG "cal default save failed: 0x%08x\r\n", (unsigned)result);
        }
    }
    else if (!_keymag_cal_valid(&g_obmag.cal_bak)) {
        printf(TAG "backup cal invalid, restore from cal\r\n");
        g_obmag.cal_bak = g_obmag.cal;
        result = db_update(DB_ITEM_OBMAG, DB_SAVE_TY_NOW);
        if (result != rotsta_success) {
            printf(TAG "backup cal save failed: 0x%08x\r\n", (unsigned)result);
        }
    }
    return result;
}

rotsta_t keymag_init(void)
{
    rotsta_t result = rotsta_success;
    for (uint8_t ki = 0; ki < KBD_KEY_MAX; ki++) {
        keymag_update_factor(ki);
    }
    keyevt_reload();
    return result;
}
