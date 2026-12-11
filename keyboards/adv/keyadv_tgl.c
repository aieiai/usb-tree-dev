/**
 * @Brief:  Toggle：短按切换常驻，长按按普通键。
 * @Note:   per-key 状态在 adv_keys[].tgl；on[]/busy[] 按定义槽位保存在 tgl_ctx。
 *          常驻状态不持久化，掉电/复位后清零，避免上电卡键。
 */
#include "keyadv_int.h"

#define TGL_BUSY_NONE (0xFFU)

/* TGL 全局状态：on 是每个定义槽位的常驻开关，busy 记录当前占用键。 */
typedef struct {
    uint8_t on[ADV_DEF_MAX];
    uint8_t busy[ADV_DEF_MAX];
} tgl_ctx_t;

static tgl_ctx_t tgl_ctx;

/* 按下：记录按下时刻和 was_on；未常驻时先输出 down。 */
bool adv_tgl_on_press(uint8_t ki, uint8_t idx, uint32_t now)
{
    kadv_def_t def;
    adv_tgl_key_t *p_key;
    tgl_ctx_t *p_ctx = &tgl_ctx;

    if ((ki >= KBD_KEY_MAX) || (idx >= ADV_DEF_MAX) ||
        !keyadv_def_get(idx, ADV_TGL, &def)) {
        return false;
    }
    if (p_ctx->busy[idx] != TGL_BUSY_NONE) {
        return false;
    }
    if (adv_key_prepare(ki, ADV_TGL) == NULL) {
        return false;
    }

    /* union 槽位；on[] 常驻状态仍按定义槽位保存在 tgl_ctx。 */
    p_key = &adv_keys[ki].tgl;
    p_key->active = 1U;
    p_key->was_on = p_ctx->on[idx];
    p_key->idx = idx;
    p_key->term = (def.term_ms != 0U) ? def.term_ms : (uint16_t)ADV_TGL_TERM_MS;
    p_key->press_tick = now;
    p_key->code = def.u.tgl.code;
    p_ctx->busy[idx] = ki;

    if (p_key->was_on == 0U) {
        (void)adv_act_down(&p_key->code, ADV_SRC(ADV_TGL, idx));
    }
    return true;
}

/* 抬起：短按切换 on；长按只在未常驻时释放 down。 */
void adv_tgl_on_release(uint8_t ki, uint32_t now)
{
    adv_tgl_key_t *p_key;
    tgl_ctx_t *p_ctx = &tgl_ctx;

    if (ki >= KBD_KEY_MAX) {
        return;
    }
    p_key = &adv_keys[ki].tgl;
    if (p_key->active == 0U) {
        return;
    }

    bool short_press = (uint32_t)(now - p_key->press_tick) < p_key->term;

    if (short_press) {
        if (p_key->was_on != 0U) {
            (void)adv_act_up(&p_key->code, ADV_SRC(ADV_TGL, p_key->idx));
            p_ctx->on[p_key->idx] = 0U;
        }
        else {
            p_ctx->on[p_key->idx] = 1U;
        }
    }
    else {
        if (p_key->was_on == 0U) {
            (void)adv_act_up(&p_key->code, ADV_SRC(ADV_TGL, p_key->idx));
        }
    }

    p_ctx->busy[p_key->idx] = TGL_BUSY_NONE;
    p_key->active = 0U;
}

/* 复位 on/busy；per-key union 由 adv_key_reset_all() 清。 */
void adv_tgl_reset(void)
{
    tgl_ctx_t *p_ctx = &tgl_ctx;
    memset(p_ctx->on, 0, sizeof(p_ctx->on));
    memset(p_ctx->busy, TGL_BUSY_NONE, sizeof(p_ctx->busy));
}
