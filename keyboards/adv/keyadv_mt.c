/**
 * @Brief:  Mod Tap：按住出 hold，点按出 tap。
 * @Note:   per-key 状态在 adv_keys[].mt。判定窗口内收到普通键按下时，
 *          若为 permissive hold 则立即转 hold；否则等 term 到期。
 */
#include "keyadv_int.h"

/* MT 每键状态机。 */
#define M_IDLE     (0U)
#define M_PENDING  (1U)
#define M_HOLD     (2U)
#define M_TAP_UP   (3U)

/* 更新 next 为更早的 deadline；0 表示未设置。 */
static void _next_at(uint32_t when, uint32_t *next)
{
    if ((*next == 0U) || ((int32_t)(when - *next) < 0)) {
        *next = when;
    }
}

/* 判断一个键码是否为 KBD modifier；modifier 不触发 permissive hold。 */
static bool _kbd_modifier(const rotkc_t *pkc)
{
    if (pkc->ty != KCT_KBD) {
        return false;
    }
    uint8_t co = (uint8_t)pkc->kbd.co;
    return (co >= KC_LCTL) && (co <= KC_RGUI);
}

/* 从 PENDING 转为 HOLD：输出 hold 并记录状态。 */
static void _resolve_hold(adv_mt_key_t *p_mt)
{
    if (p_mt->state != M_PENDING) {
        return;
    }
    p_mt->state = M_HOLD;
    (void)adv_act_down(&p_mt->hold, ADV_SRC(ADV_MT, p_mt->def_idx));
}

/* 按下：初始化判定窗口；若同键还有未完成的 tap-up/hold，先补 up。 */
bool adv_mt_on_press(uint8_t ki, uint8_t idx, uint32_t now)
{
    kadv_def_t def;
    adv_mt_key_t *p_mt;

    if ((ki >= KBD_KEY_MAX) || !keyadv_def_get(idx, ADV_MT, &def)) {
        return false;
    }
    if (adv_key_prepare(ki, ADV_MT) == NULL) {
        return false;
    }

    /* union 槽位：本键当前只可能属于 MT。 */
    p_mt = &adv_keys[ki].mt;
    if (p_mt->state == M_TAP_UP) {
        (void)adv_act_up(&p_mt->tap, ADV_SRC(ADV_MT, p_mt->def_idx));
        p_mt->state = M_IDLE;
    }
    else if (p_mt->state == M_HOLD) {
        (void)adv_act_up(&p_mt->hold, ADV_SRC(ADV_MT, p_mt->def_idx));
        p_mt->state = M_IDLE;
    }

    p_mt->def_idx = idx;
    p_mt->flags = def.flags;
    p_mt->term = (def.term_ms != 0U) ? def.term_ms : (uint16_t)ADV_MT_TERM_MS;
    p_mt->press_tick = now;
    p_mt->tap = def.u.mt.tap;
    p_mt->hold = def.u.mt.hold;
    p_mt->state = M_PENDING;
    return true;
}

/* 判定窗口内收到其他普通键：permissive hold 时立即转 hold。 */
void adv_mt_on_other_key(uint8_t ki, const rotkc_t *pkc, uint32_t now)
{
    (void)now;
    if (_kbd_modifier(pkc)) {
        return;
    }
    for (uint8_t i = 0U; i < KBD_KEY_MAX; i++) {
        adv_mt_key_t *p_mt = &adv_keys[i].mt;

        if ((i == ki) || (p_mt->state != M_PENDING)) {
            continue;
        }
        if ((p_mt->flags & ADV_MT_F_PERMISSIVE_HOLD) != 0U) {
            _resolve_hold(p_mt);
        }
    }
}

/* 抬起：窗口内为 tap，超过 term 或已 hold 则释放 hold。 */
void adv_mt_on_release(uint8_t ki, uint32_t now)
{
    adv_mt_key_t *p_mt;

    if (ki >= KBD_KEY_MAX) {
        return;
    }
    p_mt = &adv_keys[ki].mt;

    switch (p_mt->state) {
        case M_PENDING:
            if ((uint32_t)(now - p_mt->press_tick) < p_mt->term) {
                p_mt->state = M_TAP_UP;
                p_mt->tap_up_tick = now + adv_tap_hold_ms();
                (void)adv_act_down(&p_mt->tap, ADV_SRC(ADV_MT, p_mt->def_idx));
            }
            else {
                _resolve_hold(p_mt);
                /* Guarantee the host sees the hold pulse even if adv was late. */
                p_mt->tap = p_mt->hold;
                p_mt->state = M_TAP_UP;
                p_mt->tap_up_tick = now + adv_tap_hold_ms();
            }
            break;

        case M_HOLD:
            (void)adv_act_up(&p_mt->hold, ADV_SRC(ADV_MT, p_mt->def_idx));
            p_mt->state = M_IDLE;
            break;

        case M_TAP_UP:
        case M_IDLE:
        default:
            break;
    }
}

/* 定时器：term 到期转 hold；tap-up 到期补 up。 */
bool adv_mt_tick(uint32_t now, uint32_t *next)
{
    for (uint8_t i = 0U; i < KBD_KEY_MAX; i++) {
        adv_mt_key_t *p_mt = &adv_keys[i].mt;

        if (p_mt->state == M_PENDING) {
            if ((int32_t)(now - (p_mt->press_tick + p_mt->term)) >= 0) {
                _resolve_hold(p_mt);
            }
            else {
                _next_at(p_mt->press_tick + p_mt->term, next);
            }
        }
        else if (p_mt->state == M_TAP_UP) {
            if ((int32_t)(now - p_mt->tap_up_tick) >= 0) {
                (void)adv_act_up(&p_mt->tap, ADV_SRC(ADV_MT, p_mt->def_idx));
                p_mt->state = M_IDLE;
            }
            else {
                _next_at(p_mt->tap_up_tick, next);
            }
        }
    }
    return true;
}

/* 是否仍有 MT 定时器/未完成输出。 */
bool adv_mt_busy(void)
{
    for (uint8_t i = 0U; i < KBD_KEY_MAX; i++) {
        adv_mt_key_t *p_mt = &adv_keys[i].mt;

        if ((p_mt->state == M_PENDING) || (p_mt->state == M_TAP_UP)) {
            return true;
        }
    }
    return false;
}

/* 只有 permissive-hold 的 PENDING 才需要普通键上下文。 */
bool adv_mt_need_ctx(void)
{
    /* Permissive hold decides on the next normal key press, so only that
     * combination needs the normal-key event stream. */
    for (uint8_t i = 0U; i < KBD_KEY_MAX; i++) {
        adv_mt_key_t *p_mt = &adv_keys[i].mt;

        if ((p_mt->state == M_PENDING) &&
            ((p_mt->flags & ADV_MT_F_PERMISSIVE_HOLD) != 0U)) {
            return true;
        }
    }
    return false;
}

/**
 * @Brief:  在 union 被其他 feature 复用前，取消本键的 MT 状态。
 * @Note:   M_TAP_UP / M_HOLD 可能已经输出但尚未抬起，必须先补 up；
 *          M_PENDING 还没有输出，直接清状态即可。
 */
void adv_mt_cancel_key(uint8_t ki)
{
    adv_mt_key_t *p_mt;

    if (ki >= KBD_KEY_MAX) {
        return;
    }
    p_mt = &adv_keys[ki].mt;
    if (p_mt->state == M_TAP_UP) {
        (void)adv_act_up(&p_mt->tap, ADV_SRC(ADV_MT, p_mt->def_idx));
    }
    else if (p_mt->state == M_HOLD) {
        (void)adv_act_up(&p_mt->hold, ADV_SRC(ADV_MT, p_mt->def_idx));
    }
    p_mt->state = M_IDLE;
}

void adv_mt_reset(void)
{
    /* per-key state is reset by adv_key_reset_all(). */
}
