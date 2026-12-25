/**
 * @Brief:  g_oba 共享记录区访问、校验与 combo 所有权位图。
 * @Note:   所有高级键共用 OBA 的 0x1000 字节变长记录区（无按类型槽位上限），
 *          宏步骤单独存放，本文件不依赖 FreeRTOS。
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

static kadv_rec_t *_rec_at(uint32_t off)
{
    return (kadv_rec_t *)&g_oba.data[off];
}

static kadv_payload_t *_payload_of(kadv_rec_t *p_rec)
{
    return (kadv_payload_t *)(p_rec + 1);
}

static kadv_rec_t *_find_raw(uint8_t ty, uint16_t idx)
{
    oba_t *p_oba = &g_oba;
    uint32_t off = 0U;

    if ((_slot_size(ty) == 0U) || (idx > (uint16_t)ADV_IDX_MAX)) {
        return NULL;
    }
    while ((off + (uint32_t)sizeof(kadv_rec_t)) <= p_oba->used) {
        kadv_rec_t *p_rec = _rec_at(off);
        uint32_t size = (uint32_t)sizeof(kadv_rec_t) + p_rec->len;

        if (((size & 3U) != 0U) || ((off + size) > p_oba->used)) {
            break;
        }
        if ((p_rec->sty == ty) && (p_rec->idx == idx)) {
            return p_rec;
        }
        off += size;
    }
    return NULL;
}

kadv_payload_t *keyadv_item_find(uint8_t ty, uint16_t idx)
{
    kadv_rec_t *p_rec = _find_raw(ty, idx);

    return (p_rec != NULL) ? _payload_of(p_rec) : NULL;
}

kadv_payload_t *keyadv_item_ensure(uint8_t ty, uint16_t idx)
{
    oba_t *p_oba = &g_oba;
    uint16_t size = _slot_size(ty);
    kadv_rec_t *p_rec;
    uint16_t need;

    if (size == 0U) {
        return NULL;
    }
    p_rec = _find_raw(ty, idx);
    if (p_rec != NULL) {
        return _payload_of(p_rec);
    }
    if (idx > (uint16_t)ADV_IDX_MAX) {
        return NULL;
    }
    need = (uint16_t)(sizeof(kadv_rec_t) + size);
    if (((uint32_t)p_oba->used + need) > sizeof(p_oba->data)) {
        return NULL;
    }

    p_rec = _rec_at(p_oba->used);
    p_rec->sty = ty;
    p_rec->rsv = 0U;
    p_rec->idx = idx;
    p_rec->len = size;
    p_rec->rsv2 = 0U;
    memset(p_rec + 1, 0, size);
    p_oba->used = (uint16_t)(p_oba->used + need);
    return _payload_of(p_rec);
}

bool keyadv_item_remove(uint8_t ty, uint16_t idx)
{
    oba_t *p_oba = &g_oba;
    kadv_rec_t *p_rec = _find_raw(ty, idx);
    uint32_t off;
    uint32_t size;
    uint32_t tail;

    if (p_rec == NULL) {
        return false;
    }
    off = (uint32_t)((uint8_t *)p_rec - p_oba->data);
    size = (uint32_t)sizeof(kadv_rec_t) + p_rec->len;
    tail = (uint32_t)p_oba->used - (off + size);
    if (tail != 0U) {
        memmove(p_oba->data + off, p_oba->data + off + size, tail);
    }
    memset(p_oba->data + off + tail, 0, size);
    p_oba->used = (uint16_t)(p_oba->used - size);
    return true;
}

void keyadv_item_remove_type(uint8_t ty)
{
    oba_t *p_oba = &g_oba;
    uint32_t r = 0U;
    uint32_t w = 0U;
    uint32_t used = p_oba->used;
    bool changed = false;

    if (ty >= ADV_MAX) {
        return;
    }
    while ((r + (uint32_t)sizeof(kadv_rec_t)) <= used) {
        kadv_rec_t *p_rec = _rec_at(r);
        uint32_t size = (uint32_t)sizeof(kadv_rec_t) + p_rec->len;

        if (((size & 3U) != 0U) || ((r + size) > used)) {
            break;
        }
        if (p_rec->sty != ty) {
            if (w != r) {
                memmove(p_oba->data + w, p_oba->data + r, size);
            }
            w += size;
        }
        else {
            changed = true;
        }
        r += size;
    }
    if (r != w) {
        memset(p_oba->data + w, 0, used - w);
        p_oba->used = (uint16_t)w;
    }
    else if (changed) {
        memset(p_oba->data + w, 0, used - w);
        p_oba->used = (uint16_t)w;
    }
}

bool keyadv_slot_used(uint8_t ty, uint16_t idx)
{
    return _find_raw(ty, idx) != NULL;
}

/* seqlock 读取一个记录；配置正在写入时重试，未启用/越界返回 false。 */
bool keyadv_slot_read(uint8_t ty, uint16_t idx, void *out)
{
    uint16_t size = _slot_size(ty);

    if ((out == NULL) || (size == 0U) || (idx > (uint16_t)ADV_IDX_MAX)) {
        return false;
    }
    for (uint32_t retry = 0U; retry < 3U; retry++) {
        uint32_t g1 = rotaomc_read_seqcst(g_oba_cfg_gen);
        kadv_rec_t *p_rec;

        if ((g1 & 1U) != 0U) {
            continue;
        }
        p_rec = _find_raw(ty, idx);
        if (p_rec != NULL) {
            memcpy(out, _payload_of(p_rec), size);
        }
        if (g1 == rotaomc_read_seqcst(g_oba_cfg_gen)) {
            return (p_rec != NULL);
        }
    }
    return false;
}

/* 宏描述符与步骤在同一个 seqlock 版本内复制，供播放路径使用。 */
bool keyadv_macro_read(uint16_t idx, kadv_macro_t *p_def, kadv_step_t *steps, uint16_t max_steps)
{
    if ((p_def == NULL) || (idx > (uint16_t)ADV_IDX_MAX)) {
        return false;
    }
    for (uint32_t retry = 0U; retry < 3U; retry++) {
        uint32_t g1 = rotaomc_read_seqcst(g_oba_cfg_gen);
        kadv_rec_t *p_rec;
        kadv_macro_t def;
        uint16_t cnt;

        if ((g1 & 1U) != 0U) {
            continue;
        }
        p_rec = _find_raw(ADV_MACRO, idx);
        if (p_rec != NULL) {
            memcpy(&def, _payload_of(p_rec), sizeof(def));
            if ((steps != NULL) && (max_steps != 0U)) {
                memset(steps, 0, (size_t)max_steps * sizeof(*steps));
                cnt = (def.n < max_steps) ? def.n : max_steps;
                if ((cnt != 0U) && !keyadv_macro_steps_read(def.id, 0U, steps, cnt)) {
                    p_rec = NULL;
                }
            }
        }
        if (g1 == rotaomc_read_seqcst(g_oba_cfg_gen)) {
            if (p_rec == NULL) {
                return false;
            }
            *p_def = def;
            return true;
        }
    }
    return false;
}

/* 读取某个宏的单个步骤（seqlock 保护），供多实例并行播放按需读取。 */
bool keyadv_macro_step_read(uint16_t idx, uint16_t step, kadv_step_t *out)
{
    if ((out == NULL) || (idx > (uint16_t)ADV_IDX_MAX) ||
        (step >= KBD_ADV_MACRO_STEP_MAX)) {
        return false;
    }
    for (uint32_t retry = 0U; retry < 3U; retry++) {
        uint32_t g1 = rotaomc_read_seqcst(g_oba_cfg_gen);
        kadv_rec_t *p_rec;
        kadv_macro_t def;
        bool ok = false;

        if ((g1 & 1U) != 0U) {
            continue;
        }
        memset(out, 0, sizeof(*out));
        p_rec = _find_raw(ADV_MACRO, idx);
        if (p_rec != NULL) {
            memcpy(&def, _payload_of(p_rec), sizeof(def));
            if (step < def.n) {
                ok = keyadv_macro_steps_read(def.id, step, out, 1U);
            }
            else {
                ok = true; /* 超出描述符步数的位置按空步骤处理 */
            }
        }
        if (g1 == rotaomc_read_seqcst(g_oba_cfg_gen)) {
            return ok;
        }
    }
    return false;
}

/* 记录区顺序迭代：cursor 为字节偏移，每次返回该类型下一条记录并推进。 */
bool keyadv_slot_iter(uint8_t ty, uint16_t *cursor, uint16_t *p_idx, void *out)
{
    oba_t *p_oba = &g_oba;
    uint16_t size = _slot_size(ty);

    if ((cursor == NULL) || (size == 0U) || ((out == NULL) && (p_idx == NULL))) {
        return false;
    }
    for (uint32_t retry = 0U; retry < 3U; retry++) {
        uint32_t g1 = rotaomc_read_seqcst(g_oba_cfg_gen);
        uint32_t used = p_oba->used;
        uint32_t off = *cursor;
        bool found = false;
        uint16_t found_idx = 0U;

        if ((g1 & 1U) != 0U) {
            continue;
        }
        if (off > used) {
            off = used;
        }
        while ((off + (uint32_t)sizeof(kadv_rec_t)) <= used) {
            kadv_rec_t *p_rec = _rec_at(off);
            uint32_t rec_size = (uint32_t)sizeof(kadv_rec_t) + p_rec->len;

            if (((rec_size & 3U) != 0U) || ((off + rec_size) > used)) {
                break;
            }
            if (p_rec->sty == ty) {
                if (out != NULL) {
                    memcpy(out, _payload_of(p_rec), size);
                }
                found_idx = p_rec->idx;
                off += rec_size;
                found = true;
                break;
            }
            off += rec_size;
        }
        if (g1 == rotaomc_read_seqcst(g_oba_cfg_gen)) {
            *cursor = (uint16_t)off;
            if (found) {
                if (p_idx != NULL) {
                    *p_idx = found_idx;
                }
                return true;
            }
            return false;
        }
    }
    return false;
}

/* 协议枚举：返回 idx >= start 的最小定义，按 idx 升序。 */
bool keyadv_slot_next_ge(uint8_t ty, uint16_t start, uint16_t *p_idx, void *out)
{
    oba_t *p_oba = &g_oba;
    uint16_t size = _slot_size(ty);

    if ((size == 0U) || ((out == NULL) && (p_idx == NULL))) {
        return false;
    }
    for (uint32_t retry = 0U; retry < 3U; retry++) {
        uint32_t g1 = rotaomc_read_seqcst(g_oba_cfg_gen);
        uint32_t used = p_oba->used;
        uint32_t off = 0U;
        bool found = false;
        uint16_t best = 0U;
        kadv_rec_t *p_best = NULL;

        if ((g1 & 1U) != 0U) {
            continue;
        }
        while ((off + (uint32_t)sizeof(kadv_rec_t)) <= used) {
            kadv_rec_t *p_rec = _rec_at(off);
            uint32_t rec_size = (uint32_t)sizeof(kadv_rec_t) + p_rec->len;

            if (((rec_size & 3U) != 0U) || ((off + rec_size) > used)) {
                break;
            }
            if ((p_rec->sty == ty) && (p_rec->idx >= start) &&
                (!found || (p_rec->idx < best))) {
                found = true;
                best = p_rec->idx;
                p_best = p_rec;
            }
            off += rec_size;
        }
        if (found && (out != NULL)) {
            memcpy(out, _payload_of(p_best), size);
        }
        if (g1 == rotaomc_read_seqcst(g_oba_cfg_gen)) {
            if (!found) {
                return false;
            }
            if (p_idx != NULL) {
                *p_idx = best;
            }
            return true;
        }
    }
    return false;
}

bool keyadv_combo_owner(uint8_t ki, uint16_t *p_idx)
{
    uint32_t off = 0U;
    uint32_t used = g_oba.used;

    while ((off + (uint32_t)sizeof(kadv_rec_t)) <= used) {
        kadv_rec_t *p_rec = _rec_at(off);
        uint32_t size = (uint32_t)sizeof(kadv_rec_t) + p_rec->len;

        if (((size & 3U) != 0U) || ((off + size) > used)) {
            break;
        }
        if (p_rec->sty == ADV_COMBO) {
            const kadv_combo_t *p_combo = (const kadv_combo_t *)_payload_of(p_rec);

            for (uint8_t i = 0U; (i < p_combo->n) && (i < ADV_COMBO_KEY_MAX); i++) {
                if (p_combo->keys[i] == ki) {
                    if (p_idx != NULL) {
                        *p_idx = p_rec->idx;
                    }
                    return true;
                }
            }
        }
        off += size;
    }
    return false;
}

void keyadv_slot_counts(uint16_t counts[ADV_MAX])
{
    uint32_t off = 0U;
    uint32_t used = g_oba.used;

    if (counts == NULL) {
        return;
    }
    memset(counts, 0, sizeof(uint16_t) * ADV_MAX);
    while ((off + (uint32_t)sizeof(kadv_rec_t)) <= used) {
        kadv_rec_t *p_rec = _rec_at(off);
        uint32_t rec_size = (uint32_t)sizeof(kadv_rec_t) + p_rec->len;

        if (((rec_size & 3U) != 0U) || ((off + rec_size) > used)) {
            break;
        }
        if (p_rec->sty < ADV_MAX) {
            counts[p_rec->sty]++;
        }
        off += rec_size;
    }
}

uint16_t keyadv_used_bytes(void)
{
    return g_oba.used;
}

uint16_t keyadv_total_bytes(void)
{
    return (uint16_t)ADV_OBA_SIZE;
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

static bool _term_valid(uint16_t ms)
{
    return (ms == 0U) || ((ms >= 5U) && (ms <= 200U));
}

static bool _hold_valid(uint16_t ms)
{
    return (ms == 0U) || ((ms >= 2U) && (ms <= 100U));
}

static bool _tap_ms_valid(uint16_t ms)
{
    return (ms == 0U) || ((ms >= 10U) && (ms <= 1000U));
}

static bool _mt_valid(const kadv_mt_t *p)
{
    return _out_code_valid(p->tap_code.code) &&
           _out_code_valid(p->hold_code.code) &&
           _tap_ms_valid(p->tap_ms) && _hold_valid(p->tap_hold_ms);
}

static bool _tgl_valid(const kadv_tgl_t *p)
{
    return _out_code_valid(p->code.code) && _tap_ms_valid(p->tap_ms);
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
           (p->release_code.code == 0U || valid1) && _hold_valid(p->tap_hold_ms);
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
        !_keys_unique(p->keys, p->n) ||
        !_term_valid(p->term_ms) || !_hold_valid(p->tap_hold_ms)) {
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

static bool _macro_valid(const kadv_macro_t *p, uint16_t idx)
{
    kadv_step_t steps[8];

    if ((p->id != idx) || (p->n == 0U) || (p->n > KBD_ADV_MACRO_STEP_MAX) ||
        !_hold_valid(p->tap_hold_ms)) {
        return false;
    }
    /* 分块读取校验，避免在校验线程栈上分配 100 步的临时数组。 */
    for (uint16_t start = 0U; start < p->n; ) {
        uint16_t left = (uint16_t)(p->n - start);
        uint16_t cnt = (left > 8U) ? 8U : left;

        memset(steps, 0, sizeof(steps));
        if (!keyadv_macro_steps_read(p->id, start, steps, cnt)) {
            return false;
        }
        for (uint16_t i = 0U; i < cnt; i++) {
            const kadv_step_t *s = &steps[i];

            if (s->op > ADV_STEP_UP) {
                return false;
            }
            if ((s->code.code != 0U) && !_out_code_valid(s->code.code)) {
                return false;
            }
            if (s->delay > 60000U) {
                return false;
            }
        }
        start = (uint16_t)(start + cnt);
    }
    return true;
}

static bool _slot_valid(uint8_t ty, uint16_t idx, const void *p)
{
    switch (ty) {
        case ADV_COMBO:    return _combo_valid((const kadv_combo_t *)p);
        case ADV_SHORTCUT: return _shortcut_valid((const kadv_shortcut_t *)p);
        case ADV_REPLACE:  return _replace_valid((const kadv_replace_t *)p);
        case ADV_MACRO:    return _macro_valid((const kadv_macro_t *)p, idx);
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

static bool _header_valid(void)
{
    const oba_t *p_oba = &g_oba;

    if ((p_oba->magic != MAGIC_OBA) || (p_oba->version != OBA_VER) ||
        (memchr(p_oba->name, 0, sizeof(p_oba->name)) == NULL)) {
        return false;
    }
    if ((p_oba->used > sizeof(p_oba->data)) || ((p_oba->used & 3U) != 0U)) {
        return false;
    }
    return true;
}

/* 在 [0, end) 已扫描记录中是否已有同类型同 idx。 */
static bool _dup_before(uint8_t ty, uint16_t idx, uint32_t end)
{
    uint32_t off = 0U;

    while ((off + (uint32_t)sizeof(kadv_rec_t)) <= end) {
        const kadv_rec_t *p_rec = _rec_at(off);
        uint32_t size = (uint32_t)sizeof(kadv_rec_t) + p_rec->len;

        if (((size & 3U) != 0U) || ((off + size) > end)) {
            break;
        }
        if ((p_rec->sty == ty) && (p_rec->idx == idx)) {
            return true;
        }
        off += size;
    }
    return false;
}

/* 整表校验：头部、变长记录边界/标签/内容与唯一性。 */
bool keyadv_table_valid(void)
{
    oba_t *p_oba = &g_oba;
    uint32_t off = 0U;

    if (!_header_valid()) {
        return false;
    }
    while (off < p_oba->used) {
        const kadv_rec_t *p_rec;
        uint32_t size;
        uint8_t ty;
        uint16_t idx;

        if ((off + (uint32_t)sizeof(kadv_rec_t)) > p_oba->used) {
            printf(TAG "truncated record at %u\r\n", (unsigned)off);
            return false;
        }
        p_rec = _rec_at(off);
        ty = p_rec->sty;
        idx = p_rec->idx;
        if (ty >= ADV_MAX) {
            printf(TAG "bad item ty=%u\r\n", (unsigned)ty);
            return false;
        }
        if (p_rec->len != _slot_size(ty)) {
            printf(TAG "bad item len ty=%u len=%u\r\n", (unsigned)ty, (unsigned)p_rec->len);
            return false;
        }
        size = (uint32_t)sizeof(kadv_rec_t) + p_rec->len;
        if (((size & 3U) != 0U) || ((off + size) > p_oba->used)) {
            printf(TAG "bad item range ty=%u idx=%u\r\n", (unsigned)ty, (unsigned)idx);
            return false;
        }
        if (idx > (uint16_t)ADV_IDX_MAX) {
            printf(TAG "bad item idx ty=%u idx=%u\r\n", (unsigned)ty, (unsigned)idx);
            return false;
        }
        if (_dup_before(ty, idx, off)) {
            printf(TAG "dup item ty=%u idx=%u\r\n", (unsigned)ty, (unsigned)idx);
            return false;
        }
        if (!_slot_valid(ty, idx, _payload_of((kadv_rec_t *)p_rec))) {
            printf(TAG "bad slot ty=%u idx=%u\r\n", (unsigned)ty, (unsigned)idx);
            return false;
        }
        off += size;
    }
    return (off == p_oba->used);
}

/* 修复头部合法但记录区损坏的表：保留有效且不重复的记录并压缩。 */
bool keyadv_table_repair(bool *p_changed)
{
    oba_t *p_oba = &g_oba;
    uint32_t r = 0U;
    uint32_t w = 0U;
    uint32_t used;
    bool changed = false;

    if (!_header_valid()) {
        return false;
    }
    used = p_oba->used;
    while (r < used) {
        kadv_rec_t *p_rec;
        uint32_t size;
        uint8_t ty;
        uint16_t idx;
        bool ok;

        if ((r + (uint32_t)sizeof(kadv_rec_t)) > used) {
            changed = true;
            break;
        }
        p_rec = _rec_at(r);
        ty = p_rec->sty;
        idx = p_rec->idx;
        if ((ty >= ADV_MAX) || (p_rec->len != _slot_size(ty))) {
            changed = true;
            break;
        }
        size = (uint32_t)sizeof(kadv_rec_t) + p_rec->len;
        if (((size & 3U) != 0U) || ((r + size) > used)) {
            changed = true;
            break;
        }
        ok = (idx <= (uint16_t)ADV_IDX_MAX) &&
             !_dup_before(ty, idx, w) &&
             _slot_valid(ty, idx, _payload_of(p_rec));
        if (ok) {
            if (w != r) {
                memmove(&p_oba->data[w], &p_oba->data[r], size);
            }
            w += size;
        }
        else {
            printf(TAG "drop item ty=%u idx=%u\r\n", (unsigned)ty, (unsigned)idx);
            changed = true;
        }
        r += size;
    }
    if (w < used) {
        memset(&p_oba->data[w], 0, used - w);
        p_oba->used = (uint16_t)w;
        changed = true;
    }
    if (p_changed != NULL) {
        *p_changed = changed;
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
    p_oba->used = 0U;
    (void)strncpy((char *)p_oba->name, "Advanced", sizeof(p_oba->name) - 1U);
}

/* 重建被 core 抑制的物理键 ownership map；只有 combo 参与键需要抑制。 */
void keyadv_owns_build(void)
{
    tab_ctx_t *p_ctx = &tab_ctx;
    const oba_t *p_oba = &g_oba;
    uint8_t next = (uint8_t)(p_ctx->owns_idx ^ 1U);
    kadv_combo_t combo;
    kadv_mt_t mt;
    uint16_t cursor = 0U;
    uint16_t mt_cursor = 0U;
    bool active = (p_oba->used != 0U);
    bool need_ctx = false;

    if (!active) {
        keyadv_owns_clear();
        return;
    }

    memset(p_ctx->owns[next], 0, sizeof(p_ctx->owns[next]));
    while (keyadv_slot_iter(ADV_COMBO, &cursor, NULL, &combo)) {
        if (combo.n > ADV_COMBO_KEY_MAX) {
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
    /* MT 开启 permissive hold 时需要普通键按下事件流，用于其它键触发 hold。 */
    while (!need_ctx && keyadv_slot_iter(ADV_MT, &mt_cursor, NULL, &mt)) {
        if ((mt.flags & ADV_MT_F_PERMISSIVE_HOLD) != 0U) {
            need_ctx = true;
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

/* 是否存在启用的高级键定义。 */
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
