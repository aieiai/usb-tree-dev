/**
 * @Brief:  Advanced-key direct output layer.
 * @Note:   adv 线程通过本层直接更新 keyref/keyrpt/keymouse；core 每帧只读取
 *          dirty 标记并刷新报告。所有跨线程修改都在临界区内完成。
 */
#include "keyadv_out.h"

#include <string.h>

#include "FreeRTOS.h"
#include "task.h"

#include "keyref.h"
#include "keyrpt.h"
#include "keymouse.h"

#define ADV_OUT_MAX (64U)

/* adv 输出来源账本：记录每个 code 被几个 adv 来源按住，panic 时逐个撤销。 */
typedef struct {
    uint32_t code;
    uint8_t  cnt;
    uint8_t  rsv[3];
} adv_out_t;

typedef struct {
    adv_out_t out[ADV_OUT_MAX];
    uint8_t   out_cnt;
} adv_out_ctx_t;

static adv_out_ctx_t adv_out_ctx;
static volatile uint8_t s_adv_dirty;

/* 安静地输出一个基本键码；调用方必须已进入临界区。 */
static uint8_t _emit_locked(const rotkc_t *pkc, bool down)
{
    uint8_t dirty = 0U;

    switch (pkc->ty) {
        case KCT_KBD: {
            uint8_t co = (uint8_t)pkc->kbd.co;

            if ((co == KC_NONE) || (co == KC_UNDEFINED)) {
                break;
            }
            if (down) {
                if (keyref_inc(co)) {
                    keyrpt_kbd_add(co);
                    dirty |= ADV_DIRTY_KBD;
                }
            }
            else if (keyref_dec(co)) {
                keyrpt_kbd_del(co);
                dirty |= ADV_DIRTY_KBD;
            }
            break;
        }

        case KCT_SYS: {
            uint8_t sc = (uint8_t)pkc->sys.co;

            if (!_SYS_VALID(sc)) {
                break;
            }
            if (down) {
                keyrpt_sys_add(sc);
            }
            else {
                keyrpt_sys_del(sc);
            }
            dirty |= ADV_DIRTY_SYS;
            break;
        }

        case KCT_CSM: {
            uint16_t cc = pkc->csm.co;

            if (cc == 0U) {
                break;
            }
            if (down) {
                keyrpt_csm_add(cc);
            }
            else {
                keyrpt_csm_del(cc);
            }
            dirty |= ADV_DIRTY_CSM;
            break;
        }

        case KCT_MS:
            if (down) {
                keymouse_press(0xFFU, pkc);
            }
            else {
                keymouse_release(0xFFU, pkc);
            }
            break;

        default:
            break;
    }

    s_adv_dirty |= dirty;
    return dirty;
}

static adv_out_t *_out_find(uint32_t code)
{
    adv_out_ctx_t *p_ctx = &adv_out_ctx;

    for (uint8_t i = 0U; i < p_ctx->out_cnt; i++) {
        if (p_ctx->out[i].code == code) {
            return &p_ctx->out[i];
        }
    }
    return NULL;
}

static bool _out_track_down(uint32_t code)
{
    adv_out_ctx_t *p_ctx = &adv_out_ctx;
    adv_out_t *p_out = _out_find(code);

    if (p_out != NULL) {
        if (p_out->cnt < 0xFFU) {
            p_out->cnt++;
        }
        return true;
    }
    if (p_ctx->out_cnt >= ADV_OUT_MAX) {
        return false;
    }
    p_ctx->out[p_ctx->out_cnt].code = code;
    p_ctx->out[p_ctx->out_cnt].cnt = 1U;
    memset(p_ctx->out[p_ctx->out_cnt].rsv, 0, sizeof(p_ctx->out[p_ctx->out_cnt].rsv));
    p_ctx->out_cnt++;
    return true;
}

static bool _out_track_up(uint32_t code, uint8_t *left)
{
    adv_out_ctx_t *p_ctx = &adv_out_ctx;
    adv_out_t *p_out = _out_find(code);

    if ((p_out == NULL) || (p_out->cnt == 0U)) {
        return false;
    }
    p_out->cnt--;
    if (left != NULL) {
        *left = p_out->cnt;
    }
    if (p_out->cnt == 0U) {
        p_ctx->out_cnt--;
        *p_out = p_ctx->out[p_ctx->out_cnt];
        memset(&p_ctx->out[p_ctx->out_cnt], 0, sizeof(p_ctx->out[p_ctx->out_cnt]));
    }
    return true;
}

bool adv_out_kc_valid(const rotkc_t *pkc)
{
    if ((pkc == NULL) || (pkc->code == 0U)) {
        return false;
    }

    switch (pkc->ty) {
        case KCT_KBD: {
            uint8_t co = (uint8_t)pkc->kbd.co;

            return (co != KC_NONE) && (co != KC_UNDEFINED) &&
                   (co != KC_ROLL_OVER) && (co != KC_POST_FAIL);
        }

        case KCT_SYS:
            return _SYS_VALID((uint8_t)pkc->sys.co);

        case KCT_CSM:
            return pkc->csm.co != 0U;

        case KCT_MS: {
            uint8_t sy = (uint8_t)pkc->ms.sy;

            if (sy == MS_BTN) {
                return (pkc->ms.co != 0U) && ((pkc->ms.co & ~0xFFU) == 0U);
            }
            return (sy >= MS_XP) && (sy <= MS_WN);
        }

        default:
            return false;
    }
}

bool adv_out_down(const rotkc_t *pkc)
{
    bool ok;

    if (!adv_out_kc_valid(pkc)) {
        return false;
    }

    taskENTER_CRITICAL();
    ok = _out_track_down(pkc->code);
    if (ok) {
        (void)_emit_locked(pkc, true);
    }
    taskEXIT_CRITICAL();
    return ok;
}

bool adv_out_up(const rotkc_t *pkc)
{
    uint8_t left = 0U;
    bool tracked;

    if ((pkc == NULL) || (pkc->code == 0U)) {
        return false;
    }

    taskENTER_CRITICAL();
    tracked = _out_track_up(pkc->code, &left);
    if (tracked) {
        /* KBD/MS 自身有引用计数，每个来源各释放一次；SYS/CSM 是单值报告，
         * 只在最后一个来源释放时清除。 */
        if ((pkc->ty == KCT_KBD) || (pkc->ty == KCT_MS) || (left == 0U)) {
            (void)_emit_locked(pkc, false);
        }
    }
    taskEXIT_CRITICAL();
    return tracked;
}

void adv_vkey_apply(const rotkc_t *pkc, bool pressed)
{
    if (!adv_out_kc_valid(pkc)) {
        return;
    }
    if (pressed) {
        (void)adv_out_down(pkc);
    }
    else {
        (void)adv_out_up(pkc);
    }
    vTaskDelay(pdMS_TO_TICKS(1U));
}

uint8_t adv_out_panic(void)
{
    adv_out_ctx_t *p_ctx = &adv_out_ctx;
    uint8_t dirty = 0U;

    taskENTER_CRITICAL();
    for (uint8_t i = 0U; i < p_ctx->out_cnt; i++) {
        rotkc_t kc = { .code = p_ctx->out[i].code };

        if ((kc.ty == KCT_KBD) || (kc.ty == KCT_MS)) {
            for (uint8_t n = 0U; n < p_ctx->out[i].cnt; n++) {
                dirty |= _emit_locked(&kc, false);
            }
        }
        else {
            dirty |= _emit_locked(&kc, false);
        }
    }
    p_ctx->out_cnt = 0U;
    memset(p_ctx->out, 0, sizeof(p_ctx->out));
    s_adv_dirty |= dirty;
    taskEXIT_CRITICAL();
    return dirty;
}

uint8_t adv_out_take_dirty(void)
{
    uint8_t dirty = s_adv_dirty;

    s_adv_dirty = 0U;
    return dirty;
}

void adv_out_reset(void)
{
    taskENTER_CRITICAL();
    memset(&adv_out_ctx, 0, sizeof(adv_out_ctx));
    s_adv_dirty = 0U;
    taskEXIT_CRITICAL();
}
