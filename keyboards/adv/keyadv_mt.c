/**
 * @Brief:  Mod Tap：按住出 hold，点按出 tap
 */
#include "keyadv_int.h"
#include "keyevt.h"

enum {
    ADV_MT_PH_IDLE = 0,
    ADV_MT_PH_PENDING,      /* 按下后等待 tapping term */
    ADV_MT_PH_HOLD,         /* hold 码已输出 */
    ADV_MT_PH_TAP_WAIT,     /* tap 码已输出，等待最小保持时间后释放 */
};

/* 开启 permissive hold 且处于 PENDING 的 MT 键位图：按字遍历，只处理实际置位的键。 */
#define MT_PERM_WORDS ((KBD_KEY_MAX + 31U) / 32U)
typedef struct {
    uint32_t mask[MT_PERM_WORDS];
    uint8_t  cnt;
} mt_perm_t;

static mt_perm_t mt_perm;

static void _mt_perm_remove(uint8_t ki)
{
    uint32_t bit = 1UL << (ki & 31U);
    uint32_t *p_word = &mt_perm.mask[ki >> 5];

    if ((*p_word & bit) != 0U) {
        *p_word &= ~bit;
        if (mt_perm.cnt > 0U) {
            mt_perm.cnt--;
        }
    }
}

static void _mt_perm_add(uint8_t ki)
{
    uint32_t bit = 1UL << (ki & 31U);
    uint32_t *p_word = &mt_perm.mask[ki >> 5];

    if ((*p_word & bit) == 0U) {
        *p_word |= bit;
        mt_perm.cnt++;
    }
}

/* 判断键码是否为 KBD modifier（KC_LCTL..KC_RGUI）。 */
static bool _mt_is_modifier(const rotkc_t *pkc)
{
    uint8_t co;

    if ((pkc == NULL) || (pkc->ty != KCT_KBD)) {
        return false;
    }
    co = (uint8_t)pkc->kbd.co;
    return (co >= KC_LCTL) && (co <= KC_RGUI);
}

static void _mt_reset(keyadv_sta_t *p_st, uint8_t ki)
{
    keyadv_sta_mt_t *p_mt = &p_st->u.mt;

    _mt_perm_remove(ki);
    memset(p_mt, 0, sizeof(keyadv_sta_mt_t));
    p_st->phase = ADV_MT_PH_IDLE;
    p_st->deadline = 0U;
}

void adv_mt_evt(keyadv_sta_t *p_st, const adv_evt_t *evt, const rotkc_t *pkc, uint32_t now)
{
    uint8_t ki = evt->ki;
    bool pressed = (evt->act == ADV_EVT_DOWN);
    uint32_t phc = evt->phc;
    keyadv_sta_mt_t *p_mt = &p_st->u.mt;
    uint16_t idx = pkc->adv.idx;
    kadv_mt_t slot;
    uint32_t held_frames;

    (void)ki;
    if (!keyadv_slot_read(ADV_MT, idx, &slot)) {
        return;
    }

    if (pressed) {
        if (p_st->phase != ADV_MT_PH_IDLE) {
            if (p_mt->code.code != 0U) {
                adv_vkey_apply(&p_mt->code, false);
            }
            _mt_reset(p_st, ki);
        }

        if (!adv_out_kc_valid(&slot.tap_code) && !adv_out_kc_valid(&slot.hold_code)) {
            return;
        }

        p_mt->idx = idx;
        p_mt->flags = slot.flags;
        p_mt->tap_code = slot.tap_code;
        p_mt->hold_code = slot.hold_code;
        p_mt->tap_hold_ms = adv_eff_hold_ms(slot.tap_hold_ms);
        p_mt->start_phc = phc;
        p_mt->term_frames = adv_term_frames(adv_eff_tap_ms(slot.tap_ms));
        p_st->deadline = now + adv_frames_to_ticks(p_mt->term_frames);
        p_st->phase = ADV_MT_PH_PENDING;
        if ((slot.flags & ADV_MT_F_PERMISSIVE_HOLD) != 0U) {
            _mt_perm_add(ki);
        }
    }
    else {
        held_frames = (phc >= p_mt->start_phc) ? (phc - p_mt->start_phc) : 0U;

        if (p_st->phase == ADV_MT_PH_PENDING) {
            p_st->deadline = 0U;
            p_st->phase = ADV_MT_PH_IDLE;
            _mt_perm_remove(ki);

            if (held_frames >= p_mt->term_frames) {
                /* 超时处理没来得及执行时，按 hold 处理并立即释放 */
                if (adv_out_kc_valid(&p_mt->hold_code)) {
                    p_mt->code = p_mt->hold_code;
                    adv_vkey_apply(&p_mt->code, true);
                    adv_vkey_apply(&p_mt->code, false);
                }
                _mt_reset(p_st, ki);
            }
            else if (adv_out_kc_valid(&p_mt->tap_code)) {
                p_mt->code = p_mt->tap_code;
                adv_vkey_apply(&p_mt->code, true);
                p_st->deadline = now + pdMS_TO_TICKS(p_mt->tap_hold_ms);
                p_st->phase = ADV_MT_PH_TAP_WAIT;
            }
        }
        else if (p_st->phase == ADV_MT_PH_HOLD) {
            if (p_mt->code.code != 0U) {
                adv_vkey_apply(&p_mt->code, false);
            }
            _mt_reset(p_st, ki);
        }
        else if (p_st->phase == ADV_MT_PH_TAP_WAIT) {
            /* 连续快速点击时保持 tap 输出，只顺延释放时间 */
            p_st->deadline = now + pdMS_TO_TICKS(p_mt->tap_hold_ms);
        }
    }
}

void adv_mt_to(keyadv_sta_t *p_st, uint8_t ki, uint32_t now)
{
    keyadv_sta_mt_t *p_mt = &p_st->u.mt;
    uint32_t elapsed;

    if (p_st->phase == ADV_MT_PH_PENDING) {
        /* 已释放的键交给释放事件按 evt.phc 判定，避免 phc 归零误判 */
        if (!adv_key_still_down(ki)) {
            p_st->deadline = now + adv_frames_to_ticks(p_mt->term_frames);
            return;
        }

        elapsed = g_keyevt[ki].phc - p_mt->start_phc;
        if (elapsed < p_mt->term_frames) {
            p_st->deadline = now + adv_frames_to_ticks(p_mt->term_frames - elapsed);
            return;
        }

        p_st->deadline = 0U;
        _mt_perm_remove(ki);
        if (adv_out_kc_valid(&p_mt->hold_code)) {
            p_mt->code = p_mt->hold_code;
            adv_vkey_apply(&p_mt->code, true);
        }
        p_st->phase = ADV_MT_PH_HOLD;
        return;
    }

    if (p_st->phase == ADV_MT_PH_TAP_WAIT) {
        p_st->deadline = 0U;
        if (p_mt->code.code != 0U) {
            adv_vkey_apply(&p_mt->code, false);
        }
        _mt_reset(p_st, ki);
        return;
    }

    p_st->deadline = 0U;
}

void adv_mt_clr(keyadv_sta_t *p_st, uint8_t ki)
{
    keyadv_sta_mt_t *p_mt = &p_st->u.mt;
    if (p_mt->code.code != 0U) {
        (void)adv_out_up(&p_mt->code);
    }
    _mt_reset(p_st, ki);
}

void adv_mt_rst(void)
{
    mt_perm.cnt = 0U;
    memset(mt_perm.mask, 0, sizeof(mt_perm.mask));
}

/* 其它键按下：开启 permissive hold 的 pending MT 立即解析为 hold。
 * 修饰键不触发；MT 键自身的按下也不触发其它键判定。
 * 按位图只遍历实际处于 pending 的 MT 键。 */
void adv_mt_other_key(uint8_t other_ki, const rotkc_t *pkc, uint32_t now)
{
    (void)now;
    if (_mt_is_modifier(pkc) || (mt_perm.cnt == 0U)) {
        return;
    }
    for (uint8_t wi = 0U; wi < MT_PERM_WORDS; wi++) {
        uint32_t bits = mt_perm.mask[wi];

        while (bits != 0U) {
            uint8_t bit = (uint8_t)__builtin_ctz(bits);
            uint8_t ki = (uint8_t)((wi << 5) + bit);
            keyadv_sta_t *p_st = &keyadv_sta[ki];
            keyadv_sta_mt_t *p_mt;

            bits &= bits - 1U;
            if (ki == other_ki) {
                continue;
            }
            if ((p_st->sty != ADV_MT) || (p_st->phase != ADV_MT_PH_PENDING)) {
                /* 状态已变化的残留位，顺手清掉 */
                _mt_perm_remove(ki);
                continue;
            }
            p_mt = &p_st->u.mt;
            p_st->deadline = 0U;
            if (adv_out_kc_valid(&p_mt->hold_code)) {
                p_mt->code = p_mt->hold_code;
                adv_vkey_apply(&p_mt->code, true);
            }
            p_st->phase = ADV_MT_PH_HOLD;
            _mt_perm_remove(ki);
        }
    }
}

/* 是否存在开启 permissive hold 且仍在 pending 的 MT（决定是否需要普通键事件流）。 */
bool adv_mt_ctx(void)
{
    return mt_perm.cnt != 0U;
}
