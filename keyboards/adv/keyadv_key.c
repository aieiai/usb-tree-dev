/**
 * @Brief:  高级键 per-physical-key 运行时状态存储。
 * @Note:   union 的成员选择见 keyadv_key.h；本文件只负责槽位生命周期，
 *          不包含任何 feature 判定逻辑。
 */
#include "keyadv_int.h"

#include <string.h>

keyadv_sta_t adv_keys[KBD_KEY_MAX];
uint8_t adv_key_type[KBD_KEY_MAX];

/**
 * @Brief:  在复用 union 槽位前，清理旧 feature 可能遗留的输出。
 * @Note:   只有 combo/MT 会在 key release 后继续保留状态（tap-up/hold），
 *          如果同一物理键在定时器到期前被换到别的 feature，必须先把旧输出
 *          抬起，否则 union 被覆盖后会留下卡键。
 */
static void _key_cancel_old(uint8_t ki)
{
    switch (adv_key_type[ki]) {
        case ADV_COMBO:
            adv_combo_cancel_key(ki);
            break;
        case ADV_MT:
            adv_mt_cancel_key(ki);
            break;
        case ADV_SOCD:
            adv_socd_cancel_key(ki);
            break;
        case ADV_RS:
            adv_rs_cancel_key(ki);
            break;
        default:
            break;
    }
}

keyadv_sta_t *adv_key_prepare(uint8_t ki, uint8_t type)
{
    keyadv_sta_t *p_key;

    if (ki >= KBD_KEY_MAX) {
        return NULL;
    }
    p_key = &adv_keys[ki];
    if (adv_key_type[ki] != type) {
        _key_cancel_old(ki);
        memset(p_key, 0, sizeof(*p_key));
        adv_key_type[ki] = type;
    }
    return p_key;
}

void adv_key_reset_all(void)
{
    memset(adv_keys, 0, sizeof(adv_keys));
    memset(adv_key_type, 0xFF, sizeof(adv_key_type));
}
