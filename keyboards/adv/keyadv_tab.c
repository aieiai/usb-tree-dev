/**
 * @Brief:  g_oba 参数表访问、校验与 combo 所有权位图。
 * @Note:   每个高级键类型拥有独立固定槽位（参考 demo 的 oba_t 布局），
 *          本文件不依赖 FreeRTOS。
 */
#include "keyadv_int.h"
#include "rotatomic.h"

#define TAG "adv_tab: "

oba_t g_oba;

volatile uint32_t g_oba_cfg_gen;

typedef struct {
    uint8_t  owns[2][KBD_KEY_MAX];
    uint8_t *volatile owns_pub;
    uint8_t  owns_idx;
    volatile uint8_t cfg_active;
    volatile uint8_t cfg_need_ctx;
} tab_ctx_t;

static tab_ctx_t tab_ctx;

/* 每类高级键的槽位数量上限。 */
static const uint8_t s_slot_max[ADV_MAX] = {
    [ADV_COMBO]    = KBD_ADV_COMBO_MAX,
    [ADV_SHORTCUT] = KBD_ADV_SHORTCUT_MAX,
    [ADV_REPLACE]  = KBD_ADV_REPLACE_MAX,
    [ADV_MACRO]    = KBD_ADV_MACRO_MAX,
    [ADV_MT]       = KBD_ADV_MT_MAX,
    [ADV_TGL]      = KBD_ADV_TGL_MAX,
    [ADV_SOCD]     = KBD_ADV_SOCD_MAX,
    [ADV_RS]       = KBD_ADV_RS_MAX,
    [ADV_MPT]      = KBD_ADV_MPT_MAX,
    [ADV_END]      = KBD_ADV_END_MAX,
    [ADV_DKS]      = KBD_ADV_DKS_MAX,
};

uint8_t keyadv_slot_max(uint8_t ty)
{
    return (ty < ADV_MAX) ? s_slot_max[ty] : 0U;
}

static void *_slot_addr(oba_t *p_oba, uint8_t ty, uint8_t idx)
{
    switch (ty) {
        case ADV_COMBO:    return &p_oba->combo[idx];
        case ADV_SHORTCUT: return &p_oba->shortcut[idx];
        case ADV_REPLACE:  return &p_oba->replace[idx];
        case ADV_MACRO:    return &p_oba->macro[idx];
        case ADV_MT:       return &p_oba->mt[idx];
        case ADV_TGL:      return &p_oba->tgl[idx];
        case ADV_SOCD:     return &p_oba->socd[idx];
        case ADV_RS:       return &p_oba->rs[idx];
        case ADV_MPT:      return &p_oba->mpt[idx];
        case ADV_END:      return &p_oba->end[idx];
        case ADV_DKS:      return &p_oba->dks[idx];
        default:           return NULL;
    }
}

static uint16_t _slot_size(uint8_t ty)
{
    switch (ty) {
        case ADV_COMBO:    return (uint16_t)sizeof(kadv_combo_t);
        case ADV_SHORTCUT: return (uint16_t)sizeof(kadv_shortcut_t);
        case ADV_REPLACE:  return (uint16_t)sizeof(kadv_replace_t);
        case ADV_MACRO:    return (uint16_t)sizeof(kadv_macro_t);
        case ADV_MT:       return (uint16_t)sizeof(kadv_mt_t);
        case ADV_TGL:      return (uint16_t)sizeof(kadv_tgl_t);
        case ADV_SOCD:     return (uint16_t)sizeof(kadv_socd_t);
        case ADV_RS:       return (uint16_t)sizeof(kadv_rs_t);
        case ADV_MPT:      return (uint16_t)sizeof(kadv_mpt_t);
        case ADV_END:      return (uint16_t)sizeof(kadv_end_t);
        case ADV_DKS:      return (uint16_t)sizeof(kadv_dks_t);
        default:           return 0U;
    }
}

bool keyadv_slot_used(uint8_t ty, uint8_t idx)
{
    const oba_t *p_oba = &g_oba;
    uint8_t max = keyadv_slot_max(ty);

    if ((idx >= max) || (max == 0U)) {
        return false;
    }
    return (p_oba->used_mask[ty] & (uint16_t)(1U << idx)) != 0U;
}

/* seqlock 读取一个槽位；配置正在写入时重试，未启用/越界返回 false。 */
bool keyadv_slot_read(uint8_t ty, uint8_t idx, void *out)
{
    oba_t *p_oba = &g_oba;
    uint8_t max = keyadv_slot_max(ty);
    uint16_t size = _slot_size(ty);

    if ((out == NULL) || (max == 0U) || (idx >= max) || (size == 0U)) {
        return false;
    }

    for (uint32_t retry = 0U; retry < 3U; retry++) {
        uint32_t g1 = rotaomc_read_seqcst(g_oba_cfg_gen);

        if ((g1 & 1U) != 0U) {
            continue;
        }
        if ((p_oba->used_mask[ty] & (uint16_t)(1U << idx)) == 0U) {
            return false;
        }
        memcpy(out, _slot_addr(p_oba, ty, idx), size);
        if (g1 == rotaomc_read_seqcst(g_oba_cfg_gen)) {
            return true;
        }
    }
    return false;
}

/* 只接受可输出的基本键码：KBD/SYS/CSM/MS。 */
static bool _out_code_valid(uint32_t code)
{
    rotkc_t kc = { .code = code };

    switch (kc.ty) {
        case KCT_KBD: {
            uint8_t co = (uint8_t)kc.kbd.co;

            return (co != KC_NONE) && (co != KC_UNDEFINED) &&
                   (co != KC_ROLL_OVER) && (co != KC_POST_FAIL);
        }
        case KCT_SYS:
            return _SYS_VALID((uint8_t)kc.sys.co);
        case KCT_CSM:
            return kc.csm.co != 0U;
        case KCT_MS: {
            uint8_t sy = (uint8_t)kc.ms.sy;

            if (sy == MS_BTN) {
                return (kc.ms.co != 0U) && ((kc.ms.co & ~0xFFU) == 0U);
            }
            return (sy >= MS_XP) && (sy <= MS_WN);
        }
        default:
            return false;
    }
}

/* combo 的物理键列表不能重复。 */
static bool _keys_unique(const uint8_t *keys, uint8_t n)
{
    for (uint8_t i = 0U; i < n; i++) {
        for (uint8_t j = (uint8_t)(i + 1U); j < n; j++) {
            if (keys[i] == keys[j]) {
                return false;
            }
        }
    }
    return true;
}

static bool _mt_valid(const kadv_mt_t *p)
{
    return _out_code_valid(p->tap_code.code) &&
           _out_code_valid(p->hold_code.code) &&
           ((p->tap_ms == 0U) || ((p->tap_ms >= 10U) && (p->tap_ms <= 1000U)));
}

static bool _tgl_valid(const kadv_tgl_t *p)
{
    return _out_code_valid(p->code.code) &&
           ((p->tap_ms == 0U) || ((p->tap_ms >= 10U) && (p->tap_ms <= 1000U)));
}

static bool _mpt_valid(const kadv_mpt_t *p)
{
    bool any = false;

    for (uint8_t i = 0U; i < KBD_ADV_MPT_LEVELS; i++) {
        if (p->depth[i] == 0U) {
            continue;
        }
        if ((p->depth[i] > 10000U) || !_out_code_valid(p->code[i].code)) {
            return false;
        }
        any = true;
    }
    return any;
}

static bool _end_valid(const kadv_end_t *p)
{
    bool valid0 = _out_code_valid(p->code.code);
    bool valid1 = _out_code_valid(p->release_code.code);

    return (valid0 || valid1) && (p->code.code == 0U || valid0) &&
           (p->release_code.code == 0U || valid1);
}

/* DKS：顶部/底部阈值合法，最多 8 个完整键码且至少有一个绑定了动作事件。 */
static bool _dks_valid(const kadv_dks_t *p)
{
    bool any = false;

    if ((p->top_depth < 100U) || (p->top_depth > 3900U) ||
        (p->bot_depth < 200U) || (p->bot_depth > 4000U) ||
        (p->bot_depth < (uint16_t)(p->top_depth + 100U))) {
        return false;
    }
    for (uint8_t i = 0U; i < KBD_ADV_DKS_KEY_MAX; i++) {
        if (p->key_code[i].code == 0U) {
            if (p->key_event[i].buffer != 0U) {
                return false;
            }
            continue;
        }
        if (!_out_code_valid(p->key_code[i].code)) {
            return false;
        }
        if (p->key_event[i].buffer != 0U) {
            any = true;
        }
    }
    return any;
}

static bool _socd_valid(const kadv_socd_t *p)
{
    return (p->mode < ADV_SOCD_MODE_MAX) &&
           _out_code_valid(p->code[0].code) &&
           _out_code_valid(p->code[1].code);
}

static bool _rs_valid(const kadv_rs_t *p)
{
    return (p->mode < ADV_RS_MODE_MAX) &&
           _out_code_valid(p->code[0].code) &&
           _out_code_valid(p->code[1].code);
}

static bool _combo_valid(const kadv_combo_t *p)
{
    if ((p->n < 2U) || (p->n > ADV_COMBO_KEY_MAX) ||
        (p->out_n < 1U) || (p->out_n > ADV_CHORD_MAX) ||
        !_keys_unique(p->keys, p->n)) {
        return false;
    }
    for (uint8_t i = 0U; i < p->n; i++) {
        if (p->keys[i] >= KBD_KEY_MAX) {
            return false;
        }
    }
    for (uint8_t i = 0U; i < p->out_n; i++) {
        if (!_out_code_valid(p->out[i].code)) {
            return false;
        }
    }
    return true;
}

static bool _shortcut_valid(const kadv_shortcut_t *p)
{
    if ((p->n < 1U) || (p->n > ADV_CHORD_MAX)) {
        return false;
    }
    for (uint8_t i = 0U; i < p->n; i++) {
        if (!_out_code_valid(p->key[i].code)) {
            return false;
        }
    }
    return true;
}

static bool _replace_valid(const kadv_replace_t *p)
{
    return _out_code_valid(p->target.code);
}

static bool _macro_valid(const kadv_macro_t *p)
{
    if ((p->n == 0U) || (p->n > KBD_ADV_MACRO_STEP_MAX)) {
        return false;
    }
    for (uint8_t i = 0U; i < p->n; i++) {
        const kadv_step_t *s = &p->step[i];

        if (s->op > ADV_STEP_UP) {
            return false;
        }
        if ((s->code.code != 0U) && !_out_code_valid(s->code.code)) {
            return false;
        }
        if (s->delay_ms > 60000U) {
            return false;
        }
    }
    return true;
}

static bool _slot_valid(uint8_t ty, const void *p)
{
    switch (ty) {
        case ADV_COMBO:    return _combo_valid((const kadv_combo_t *)p);
        case ADV_SHORTCUT: return _shortcut_valid((const kadv_shortcut_t *)p);
        case ADV_REPLACE:  return _replace_valid((const kadv_replace_t *)p);
        case ADV_MACRO:    return _macro_valid((const kadv_macro_t *)p);
        case ADV_MT:       return _mt_valid((const kadv_mt_t *)p);
        case ADV_TGL:      return _tgl_valid((const kadv_tgl_t *)p);
        case ADV_SOCD:     return _socd_valid((const kadv_socd_t *)p);
        case ADV_RS:       return _rs_valid((const kadv_rs_t *)p);
        case ADV_MPT:      return _mpt_valid((const kadv_mpt_t *)p);
        case ADV_END:      return _end_valid((const kadv_end_t *)p);
        case ADV_DKS:      return _dks_valid((const kadv_dks_t *)p);
        default:           return false;
    }
}

/* 整表校验：头部、used_mask 与所有已启用槽位。 */
bool keyadv_table_valid(void)
{
    oba_t *p_oba = &g_oba;

    if ((p_oba->magic != MAGIC_OBA) || (p_oba->version != OBA_VER) ||
        (memchr(p_oba->name, 0, sizeof(p_oba->name)) == NULL)) {
        return false;
    }
    if ((p_oba->combo_term_ms != 0U) &&
        ((p_oba->combo_term_ms < 5U) || (p_oba->combo_term_ms > 200U))) {
        return false;
    }
    if ((p_oba->tap_hold_ms != 0U) &&
        ((p_oba->tap_hold_ms < 2U) || (p_oba->tap_hold_ms > 100U))) {
        return false;
    }

    for (uint8_t ty = 0U; ty < ADV_MAX; ty++) {
        uint8_t max = s_slot_max[ty];

        if ((p_oba->used_mask[ty] & (uint16_t)~((1U << max) - 1U)) != 0U) {
            return false;
        }
        for (uint8_t i = 0U; i < max; i++) {
            if ((p_oba->used_mask[ty] & (uint16_t)(1U << i)) == 0U) {
                continue;
            }
            if (!_slot_valid(ty, _slot_addr(p_oba, ty, i))) {
                printf(TAG "bad slot ty=%u idx=%u\r\n", (unsigned)ty, (unsigned)i);
                return false;
            }
        }
    }
    return true;
}

/* 恢复空默认参数表；不删除 flash 区。 */
void keyadv_load_defaults(void)
{
    oba_t *p_oba = &g_oba;

    memset(p_oba, 0, sizeof(*p_oba));
    p_oba->magic = MAGIC_OBA;
    p_oba->version = OBA_VER;
    p_oba->combo_term_ms = ADV_COMBO_TERM_MS;
    p_oba->tap_hold_ms = ADV_TAP_HOLD_MS;
    (void)strncpy((char *)p_oba->name, "Advanced", sizeof(p_oba->name) - 1U);
}

/* 重建被 core 抑制的物理键 ownership map；只有 combo 参与键需要抑制，
 * SOCD/RS 改为映射键后不再占用普通键。值存 ADV_COMBO+1，0 表示不抑制。 */
void keyadv_owns_build(void)
{
    tab_ctx_t *p_ctx = &tab_ctx;
    const oba_t *p_oba = &g_oba;
    uint8_t next = (uint8_t)(p_ctx->owns_idx ^ 1U);
    kadv_combo_t combo;
    bool active = false;
    bool need_ctx = false;

    for (uint8_t ty = 0U; ty < ADV_MAX; ty++) {
        if (p_oba->used_mask[ty] != 0U) {
            active = true;
            break;
        }
    }

    if (!active) {
        keyadv_owns_clear();
        return;
    }

    memset(p_ctx->owns[next], 0, sizeof(p_ctx->owns[next]));
    for (uint8_t i = 0U; i < KBD_ADV_COMBO_MAX; i++) {
        if (!keyadv_slot_read(ADV_COMBO, i, &combo) || (combo.n > ADV_COMBO_KEY_MAX)) {
            continue;
        }
        need_ctx = true;
        for (uint8_t k = 0U; k < combo.n; k++) {
            uint8_t ki = combo.keys[k];

            if (ki < KBD_KEY_MAX) {
                p_ctx->owns[next][ki] = (uint8_t)(ADV_COMBO + 1U);
            }
        }
    }

    rotaomc_write(p_ctx->owns_pub, p_ctx->owns[next]);
    p_ctx->owns_idx = next;
    rotaomc_write(p_ctx->cfg_active, 1U);
    rotaomc_write(p_ctx->cfg_need_ctx, need_ctx ? 1U : 0U);
}

/* 清空 ownership map 和配置标志。 */
void keyadv_owns_clear(void)
{
    tab_ctx_t *p_ctx = &tab_ctx;

    memset(p_ctx->owns, 0, sizeof(p_ctx->owns));
    p_ctx->owns_idx = 0U;
    rotaomc_write(p_ctx->owns_pub, p_ctx->owns[0]);
    rotaomc_write(p_ctx->cfg_need_ctx, 0U);
    rotaomc_write(p_ctx->cfg_active, 0U);
}

/* 是否存在启用的高级键槽位。 */
bool keyadv_cfg_active(void)
{
    return rotaomc_read(tab_ctx.cfg_active) != 0U;
}

/* 配置中是否存在需要普通键上下文的 combo。 */
bool keyadv_need_ctx(void)
{
    return rotaomc_read(tab_ctx.cfg_need_ctx) != 0U;
}

/* ki 是否被 combo 规则占用；core 据此 withhold 普通键输出。 */
bool keyadv_key_owns(uint8_t ki)
{
    const uint8_t *p_map;

    if (ki >= KBD_KEY_MAX) {
        return false;
    }
    p_map = rotaomc_read(tab_ctx.owns_pub);
    return (p_map != NULL) && (p_map[ki] != 0U);
}

/* 返回 ki 归属的 ADV_*；0xFF 表示当前不被任何规则占用。 */
uint8_t keyadv_key_owner(uint8_t ki)
{
    const uint8_t *p_map;

    if (ki >= KBD_KEY_MAX) {
        return 0xFFU;
    }
    p_map = rotaomc_read(tab_ctx.owns_pub);
    if ((p_map == NULL) || (p_map[ki] == 0U)) {
        return 0xFFU;
    }
    return (uint8_t)(p_map[ki] - 1U);
}

/* seqlock 写开始：gen 变为奇数。 */
void keyadv_cfg_begin(void)
{
    uint32_t gen = rotaomc_read_seqcst(g_oba_cfg_gen);

    rotaomc_write_seqcst(g_oba_cfg_gen, gen + 1U);
}

/* seqlock 写结束：gen 变回偶数，读者可重试成功。 */
void keyadv_cfg_end(void)
{
    uint32_t gen = rotaomc_read_seqcst(g_oba_cfg_gen);

    rotaomc_write_seqcst(g_oba_cfg_gen, gen + 1U);
}
