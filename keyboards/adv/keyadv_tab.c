/**
 * @Brief:  g_oba parameter table access, validation and combo ownership map.
 * @Note:   This file has no FreeRTOS dependency so it can be compiled by the
 *          host-side state machine simulation.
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

/* 只接受可输出的 KBD usage：排除 NONE/UNDEFINED/ROLL_OVER/POST_FAIL。 */
static bool _kbd_code_valid(uint32_t code)
{
    rotkc_t kc = { .code = code };
    uint8_t co;

    if (kc.ty != KCT_KBD) {
        return false;
    }
    co = (uint8_t)kc.kbd.co;
    return (co != KC_NONE) && (co != KC_UNDEFINED) &&
           (co != KC_ROLL_OVER) && (co != KC_POST_FAIL);
}

/* 输出码校验：KBD/SYS/CSM 分别检查范围；ADV 输出不允许嵌套。 */
static bool _out_code_valid(uint32_t code)
{
    rotkc_t kc = { .code = code };

    switch (kc.ty) {
        case KCT_KBD:
            return _kbd_code_valid(code);
        case KCT_SYS:
            return _SYS_VALID((uint8_t)kc.sys.co);
        case KCT_CSM:
            return kc.csm.co != 0U;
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

/* 单个定义的结构/范围校验；COMMIT 时对整表逐条调用。 */
static bool _def_valid(const kadv_def_t *p_def)
{
    uint16_t term = p_def->term_ms;

    switch (p_def->ty) {
        case ADV_COMBO: {
            uint8_t n = p_def->u.combo.n;
            uint8_t out_n = p_def->u.combo.out_n;

            if ((n < 2U) || (n > ADV_COMBO_KEY_MAX) ||
                (out_n < 1U) || (out_n > ADV_CHORD_MAX) ||
                !_keys_unique(p_def->u.combo.keys, n)) {
                return false;
            }
            for (uint8_t i = 0U; i < n; i++) {
                if (p_def->u.combo.keys[i] >= KBD_KEY_MAX) {
                    return false;
                }
            }
            for (uint8_t i = 0U; i < out_n; i++) {
                if (!_kbd_code_valid(p_def->u.combo.out[i].code)) {
                    return false;
                }
            }
            return true;
        }

        case ADV_SHORTCUT: {
            uint8_t n = p_def->u.chord.n;

            if ((n < 1U) || (n > ADV_CHORD_MAX)) {
                return false;
            }
            for (uint8_t i = 0U; i < n; i++) {
                if (!_kbd_code_valid(p_def->u.chord.key[i].code)) {
                    return false;
                }
            }
            return true;
        }

        case ADV_REPLACE:
            return _kbd_code_valid(p_def->u.replace.target.code);

        case ADV_MACRO:
            if ((p_def->u.macro.n == 0U) ||
                ((uint32_t)p_def->u.macro.off + p_def->u.macro.n > g_oba.step_cnt)) {
                return false;
            }
            return true;

        case ADV_MT:
            return _kbd_code_valid(p_def->u.mt.tap.code) &&
                   _kbd_code_valid(p_def->u.mt.hold.code) &&
                   ((term == 0U) || ((term >= 10U) && (term <= 1000U)));

        case ADV_TGL:
            return _kbd_code_valid(p_def->u.tgl.code.code) &&
                   ((term == 0U) || ((term >= 10U) && (term <= 1000U)));

        default:
            /* SOCD/RS/DKS are not implemented in this phase; allow the slot
             * to exist as long as the feature mask does not enable it. */
            return p_def->ty < ADV_MAX;
    }
}

/* 整表校验：版本、数量、feature mask、term、定义、步骤池。 */
bool keyadv_oba_valid(void)
{
    if ((g_oba.magic != MAGIC_OBA) || (g_oba.version != OBA_VER) ||
        (memchr(g_oba.name, 0, sizeof(g_oba.name)) == NULL) ||
        (g_oba.def_cnt > ADV_DEF_MAX) || (g_oba.step_cnt > ADV_MACRO_STEP_MAX)) {
        return false;
    }

    if (g_oba.feature_mask & ~((1UL << ADV_MAX) - 1UL)) {
        return false;
    }
    if ((g_oba.combo_term_ms != 0U) &&
        ((g_oba.combo_term_ms < 5U) || (g_oba.combo_term_ms > 200U))) {
        return false;
    }
    if ((g_oba.tap_hold_ms != 0U) &&
        ((g_oba.tap_hold_ms < 2U) || (g_oba.tap_hold_ms > 100U))) {
        return false;
    }

    for (uint8_t i = 0U; i < g_oba.def_cnt; i++) {
        const kadv_def_t *p_def = &g_oba.def[i];

        if (p_def->ty >= ADV_MAX || !_def_valid(p_def)) {
            printf(TAG "bad def %u (ty=%u)\r\n", (unsigned)i, (unsigned)p_def->ty);
            return false;
        }
    }

    for (uint16_t i = 0U; i < g_oba.step_cnt; i++) {
        const kadv_step_t *p_step = &g_oba.step[i];

        if (p_step->op > ADV_STEP_UP) {
            return false;
        }
        if ((p_step->code.code != 0U) && !_out_code_valid(p_step->code.code)) {
            return false;
        }
        if (p_step->delay_ms > 60000U) {
            return false;
        }
    }

    return true;
}

/* 恢复空的默认参数表；不删除 g_oba 的 flash 区。 */
void keyadv_oba_load_defaults(void)
{
    memset(&g_oba, 0, sizeof(g_oba));
    g_oba.magic = MAGIC_OBA;
    g_oba.version = OBA_VER;
    g_oba.def_cnt = 0U;
    g_oba.step_cnt = 0U;
    g_oba.feature_mask = 0U;
    g_oba.combo_term_ms = ADV_COMBO_TERM_MS;
    g_oba.tap_hold_ms = ADV_TAP_HOLD_MS;
    (void)strncpy((char *)g_oba.name, "Advanced", sizeof(g_oba.name) - 1U);
}

/* seqlock 读取定义：读 gen -> 读数据 -> 再读 gen，避免读到半更新条目。 */
bool keyadv_def_read(uint8_t idx, kadv_def_t *out)
{
    if (out == NULL) {
        return false;
    }

    for (uint32_t retry = 0U; retry < 3U; retry++) {
        uint32_t g1 = rotaomc_read_seqcst(g_oba_cfg_gen);

        if ((g1 & 1U) != 0U) {
            continue;
        }
        if (idx >= g_oba.def_cnt) {
            return false;
        }
        memcpy(out, &g_oba.def[idx], sizeof(*out));
        if (g1 == rotaomc_read_seqcst(g_oba_cfg_gen)) {
            return true;
        }
    }
    return false;
}

/* 读取定义并校验 ty；feature 状态机统一通过它取参数。 */
bool keyadv_def_get(uint8_t idx, uint8_t ty, kadv_def_t *out)
{
    if ((ty >= ADV_MAX) || ((g_oba.feature_mask & (1UL << ty)) == 0UL)) {
        return false;
    }
    if (!keyadv_def_read(idx, out)) {
        return false;
    }
    return out->ty == ty;
}

/* seqlock 读取宏步骤。 */
bool keyadv_step_read(uint16_t idx, kadv_step_t *out)
{
    if (out == NULL) {
        return false;
    }

    for (uint32_t retry = 0U; retry < 3U; retry++) {
        uint32_t g1 = rotaomc_read_seqcst(g_oba_cfg_gen);

        if ((g1 & 1U) != 0U) {
            continue;
        }
        if (idx >= g_oba.step_cnt) {
            return false;
        }
        memcpy(out, &g_oba.step[idx], sizeof(*out));
        if (g1 == rotaomc_read_seqcst(g_oba_cfg_gen)) {
            return true;
        }
    }
    return false;
}

/* 重建 combo 物理键 ownership map 和 cfg_active/need_ctx 标志；
 * 双缓冲发布，core 读取时不需要锁。 */
void keyadv_owns_build(void)
{
    tab_ctx_t *p_ctx = &tab_ctx;
    uint8_t next = (uint8_t)(p_ctx->owns_idx ^ 1U);
    kadv_def_t def;
    uint32_t mask = g_oba.feature_mask;
    bool active = (g_oba.def_cnt != 0U) && (mask != 0U);
    bool need_ctx = false;

    if (!active) {
        /* With no enabled advanced-key definition the adv thread has nothing
         * to do; clear ownership before publishing the inactive flags so a
         * stale map can never swallow a normal key. */
        keyadv_owns_clear();
        rotaomc_write(p_ctx->cfg_active, 0U);
        rotaomc_write(p_ctx->cfg_need_ctx, 0U);
        return;
    }

    /* Only COMBO and MT need the normal-key event stream (combo flushing /
     * MT permissive hold). The other features react to their own ADV events. */
    for (uint8_t i = 0U; i < g_oba.def_cnt; i++) {
        if (!keyadv_def_read(i, &def)) {
            continue;
        }
        if ((def.ty == ADV_COMBO) && ((mask & (1UL << ADV_COMBO)) != 0UL)) {
            need_ctx = true;
            break;
        }
        if ((def.ty == ADV_MT) && ((mask & (1UL << ADV_MT)) != 0UL)) {
            need_ctx = true;
            break;
        }
    }

    rotaomc_write(p_ctx->cfg_active, 1U);
    rotaomc_write(p_ctx->cfg_need_ctx, need_ctx ? 1U : 0U);

    memset(p_ctx->owns[next], 0, sizeof(p_ctx->owns[next]));

    if ((mask & (1UL << ADV_COMBO)) != 0UL) {
        for (uint8_t i = 0U; i < g_oba.def_cnt; i++) {
            if (!keyadv_def_read(i, &def) || (def.ty != ADV_COMBO)) {
                continue;
            }
            uint8_t n = def.u.combo.n;

            if (n > ADV_COMBO_KEY_MAX) {
                continue;
            }
            for (uint8_t k = 0U; k < n; k++) {
                uint8_t ki = def.u.combo.keys[k];

                if (ki < KBD_KEY_MAX) {
                    p_ctx->owns[next][ki] = 1U;
                }
            }
        }
    }

    rotaomc_write(p_ctx->owns_pub, p_ctx->owns[next]);
    p_ctx->owns_idx = next;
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

/* 是否存在启用的高级键定义；core 用于跳过无关的普通键事件。 */
bool keyadv_cfg_active(void)
{
    return rotaomc_read(tab_ctx.cfg_active) != 0U;
}

/* 配置中是否存在需要普通键上下文的 feature（COMBO/MT）。 */
bool keyadv_need_ctx(void)
{
    return rotaomc_read(tab_ctx.cfg_need_ctx) != 0U;
}

/* ki 是否被 combo 定义占用；core 据此 withhold 普通键输出。 */
bool keyadv_key_owns(uint8_t ki)
{
    const uint8_t *p_map;

    if (ki >= KBD_KEY_MAX) {
        return false;
    }
    p_map = rotaomc_read(tab_ctx.owns_pub);
    return (p_map != NULL) && (p_map[ki] != 0U);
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
