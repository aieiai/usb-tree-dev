/**
 * @Brief:  Advanced-key output application layer.
 */
#include "keyadv_out.h"

#include <string.h>

#include "keyref.h"
#include "keyrpt.h"

#define ADV_OUT_MAX (64U)

/*
 * adv 输出来源账本：
 * keyref 只记录 KBD usage 的总引用数，无法区分“普通键按下的 A”和“高级键输出的 A”。
 * panic 时必须只撤销 adv 自己的贡献，所以这里额外记录 code -> adv 来源数。
 * KBD 的 0->1 / 1->0 边沿仍交给 keyref，避免重复维护报告位。
 */
typedef struct {
    uint32_t code;
    uint8_t  cnt;       /* 仍有几个 adv 来源按住这个 code */
    uint8_t  rsv[3];
} adv_out_t;

typedef struct {
    adv_out_t out[ADV_OUT_MAX];
    uint8_t   out_cnt;
} adv_out_ctx_t;

static adv_out_ctx_t adv_out_ctx;

/* 把一个键码真正写入 keyref/keyrpt；返回需要刷新的报告位。 */
static uint8_t _emit_basic(const rotkc_t *pkc, bool down)
{
    switch (pkc->ty) {
        case KCT_KBD: {
            uint8_t co = (uint8_t)pkc->kbd.co;

            if ((co == KC_NONE) || (co == KC_UNDEFINED)) {
                return 0U;
            }
            if (down) {
                if (keyref_inc(co)) {
                    keyrpt_kbd_add(co);
                    return ADV_DIRTY_KBD;
                }
            }
            else if (keyref_dec(co)) {
                keyrpt_kbd_del(co);
                return ADV_DIRTY_KBD;
            }
            return 0U;
        }

        case KCT_SYS: {
            uint8_t sc = (uint8_t)pkc->sys.co;

            if (!_SYS_VALID(sc)) {
                return 0U;
            }
            if (down) {
                keyrpt_sys_add(sc);
            }
            else {
                keyrpt_sys_del(sc);
            }
            return ADV_DIRTY_SYS;
        }

        case KCT_CSM: {
            uint16_t cc = pkc->csm.co;

            if (cc == 0U) {
                return 0U;
            }
            if (down) {
                keyrpt_csm_add(cc);
            }
            else {
                keyrpt_csm_del(cc);
            }
            return ADV_DIRTY_CSM;
        }

        default:
            return 0U;
    }
}

/* 在账本中查找 code；账本很小（最多 64 项），线性查找足够。 */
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

/* 记录一个 adv 输出源；同一 code 多来源时只增加计数。 */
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
    p_ctx->out_cnt++;
    return true;
}

/* 撤销一个 adv 输出源；left 返回剩余来源数，供 SYS/CSM 判断是否该清报告。 */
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

bool adv_out_down(const rotkc_t *pkc, uint8_t *dirty)
{
    /* 先记来源，再真正输出；账本满时拒绝本次输出，由调用方置 fault。 */
    if (!_out_track_down(pkc->code)) {
        return false;
    }
    if (dirty != NULL) {
        *dirty |= _emit_basic(pkc, true);
    }
    return true;
}

bool adv_out_up(const rotkc_t *pkc, uint8_t *dirty)
{
    uint8_t left = 0U;

    /* 没有账本记录说明是重复 up 或 epoch 已过期，直接忽略。 */
    if (!_out_track_up(pkc->code, &left)) {
        return false;
    }

    /* KBD uses keyref: one up per adv source. SYS/CSM reports can only hold
     * one value, so only the last adv source clears it. */
    if ((pkc->ty == KCT_KBD) || (left == 0U)) {
        if (dirty != NULL) {
            *dirty |= _emit_basic(pkc, false);
        }
    }
    return true;
}

uint8_t adv_out_panic(void)
{
    adv_out_ctx_t *p_ctx = &adv_out_ctx;
    uint8_t dirty = 0U;

    /* 按账本逐个撤销 adv 来源：KBD 需要每个来源各 dec 一次；
     * SYS/CSM 是单值报告，只需要最后一个来源释放时 del。 */
    for (uint8_t i = 0U; i < p_ctx->out_cnt; i++) {
        rotkc_t kc = { .code = p_ctx->out[i].code };

        if (kc.ty == KCT_KBD) {
            for (uint8_t n = 0U; n < p_ctx->out[i].cnt; n++) {
                dirty |= _emit_basic(&kc, false);
            }
        }
        else {
            dirty |= _emit_basic(&kc, false);
        }
    }
    p_ctx->out_cnt = 0U;
    memset(p_ctx->out, 0, sizeof(p_ctx->out));
    return dirty;
}

void adv_out_reset(void)
{
    /* 仅初始化阶段调用；运行中不要用它代替 panic，否则账本清了但输出还在。 */
    memset(&adv_out_ctx, 0, sizeof(adv_out_ctx));
}
