/**
 * @Brief:  Macro：播放 g_oba.step[] 中的步骤。
 * @Note:   同一时刻只有一个活动宏；步骤在播放前复制到 macro_ctx.steps[]，
 *          避免播放过程中配置被改写。宏可以输出 KBD/CSM/SYS。
 */
#include "keyadv_int.h"

#define MACRO_HELD_MAX (16U)

/* 宏播放期间按下的输出码；同一个码可能被多个步骤/来源按住。 */
typedef struct {
    rotkc_t code;
    uint8_t cnt;
    uint8_t rsv;
} macro_held_t;

typedef struct {
    uint8_t  active;
    uint8_t  waiting_tap;
    uint8_t  stop_on_release;
    uint8_t  key;
    uint8_t  def_idx;
    uint8_t  rsv;
    uint16_t step_idx;
    uint16_t step_cnt;
    uint32_t next_tick;
    uint32_t tap_up_tick;
    rotkc_t  tap_code;
    macro_held_t held[MACRO_HELD_MAX];
    uint8_t  held_cnt;
    uint8_t  rsv2[3];
    kadv_step_t steps[ADV_MACRO_STEP_MAX];
} macro_ctx_t;

static macro_ctx_t macro_ctx;

/* 更新 next 为更早的 deadline；0 表示未设置。 */
static void _next_at(uint32_t when, uint32_t *next)
{
    if ((*next == 0U) || ((int32_t)(when - *next) < 0)) {
        *next = when;
    }
}

/* 在 held[] 中查找输出码。 */
static macro_held_t *_held_find(uint32_t code)
{
    macro_ctx_t *p_macro = &macro_ctx;

    for (uint8_t i = 0U; i < p_macro->held_cnt; i++) {
        if (p_macro->held[i].code.code == code) {
            return &p_macro->held[i];
        }
    }
    return NULL;
}

/* 记录一次宏输出 down；同码只增计数。 */
static bool _held_add(uint32_t code)
{
    macro_ctx_t *p_macro = &macro_ctx;
    macro_held_t *p_held = _held_find(code);

    if (p_held != NULL) {
        if (p_held->cnt < 0xFFU) {
            p_held->cnt++;
        }
        return true;
    }
    if (p_macro->held_cnt >= MACRO_HELD_MAX) {
        return false;
    }
    p_macro->held[p_macro->held_cnt].code.code = code;
    p_macro->held[p_macro->held_cnt].cnt = 1U;
    p_macro->held_cnt++;
    return true;
}

/* 记录一次宏输出 up；left 返回剩余计数。 */
static bool _held_del(uint32_t code, uint8_t *left)
{
    macro_ctx_t *p_macro = &macro_ctx;
    macro_held_t *p_held = _held_find(code);

    if ((p_held == NULL) || (p_held->cnt == 0U)) {
        return false;
    }
    p_held->cnt--;
    if (left != NULL) {
        *left = p_held->cnt;
    }
    if (p_held->cnt == 0U) {
        p_macro->held_cnt--;
        *p_held = p_macro->held[p_macro->held_cnt];
        memset(&p_macro->held[p_macro->held_cnt], 0, sizeof(p_macro->held[0]));
    }
    return true;
}

/* 宏步骤输出 down，并登记到 held[]。 */
static void _emit_down(const rotkc_t *pkc)
{
    macro_ctx_t *p_macro = &macro_ctx;

    if ((pkc->code == 0U) || !_held_add(pkc->code)) {
        return;
    }
    (void)adv_act_down(pkc, ADV_SRC(ADV_MACRO, p_macro->def_idx));
}

/* 宏步骤输出 up，按 held[] 计数决定是否真正释放。 */
static void _emit_up(const rotkc_t *pkc)
{
    macro_ctx_t *p_macro = &macro_ctx;
    uint8_t left = 0U;

    if (!_held_del(pkc->code, &left)) {
        return;
    }
    if ((pkc->ty == KCT_KBD) || (left == 0U)) {
        (void)adv_act_up(pkc, ADV_SRC(ADV_MACRO, p_macro->def_idx));
    }
}

/* 释放宏当前仍按住的所有输出。 */
static void _release_all(void)
{
    macro_ctx_t *p_macro = &macro_ctx;

    while (p_macro->held_cnt != 0U) {
        rotkc_t kc = p_macro->held[p_macro->held_cnt - 1U].code;
        uint8_t cnt = p_macro->held[p_macro->held_cnt - 1U].cnt;

        p_macro->held_cnt--;
        memset(&p_macro->held[p_macro->held_cnt], 0, sizeof(p_macro->held[0]));

        if (kc.ty == KCT_KBD) {
            for (uint8_t i = 0U; i < cnt; i++) {
                (void)adv_act_up(&kc, ADV_SRC(ADV_MACRO, p_macro->def_idx));
            }
        }
        else {
            (void)adv_act_up(&kc, ADV_SRC(ADV_MACRO, p_macro->def_idx));
        }
    }
}

/* 结束宏：释放输出、清 active。 */
static void _finish(void)
{
    macro_ctx_t *p_macro = &macro_ctx;

    _release_all();
    p_macro->active = 0U;
    p_macro->waiting_tap = 0U;
    p_macro->step_idx = 0U;
    p_macro->step_cnt = 0U;
}

/* 推进到下一步；delay 是相对下一步的等待时间。 */
static void _advance(uint32_t now)
{
    macro_ctx_t *p_macro = &macro_ctx;
    uint16_t delay;
    uint16_t min_delay;

    p_macro->step_idx++;
    if (p_macro->step_idx >= p_macro->step_cnt) {
        _finish();
        return;
    }

    delay = p_macro->steps[p_macro->step_idx].delay_ms;
    min_delay = adv_tap_hold_ms();

    /* Keep at least one report interval between steps so a DOWN/UP pair is not
     * collapsed by the host into "never pressed". */
    if (delay < min_delay) {
        delay = min_delay;
    }
    p_macro->next_tick = now + delay;
}

/* 按下：校验/复制步骤并启动宏；已有宏在播放时忽略新触发。 */
bool adv_macro_on_press(uint8_t ki, uint8_t idx, uint32_t now)
{
    macro_ctx_t *p_macro = &macro_ctx;
    kadv_def_t def;

    if ((ki >= KBD_KEY_MAX) || !keyadv_def_get(idx, ADV_MACRO, &def)) {
        return false;
    }
    if ((def.u.macro.n == 0U) || (def.u.macro.n > ADV_MACRO_STEP_MAX) ||
        ((uint32_t)def.u.macro.off + def.u.macro.n > g_oba.step_cnt)) {
        return false;
    }

    if (p_macro->active != 0U) {
        _finish();
    }

    for (uint16_t i = 0U; i < def.u.macro.n; i++) {
        if (!keyadv_step_read((uint16_t)(def.u.macro.off + i), &p_macro->steps[i])) {
            return false;
        }
    }

    p_macro->active = 1U;
    p_macro->waiting_tap = 0U;
    p_macro->stop_on_release = (def.flags & ADV_MACRO_F_STOP_ON_RELEASE) != 0U;
    p_macro->key = ki;
    p_macro->def_idx = idx;
    p_macro->step_idx = 0U;
    p_macro->step_cnt = def.u.macro.n;
    p_macro->next_tick = now + p_macro->steps[0].delay_ms;
    p_macro->tap_up_tick = 0U;
    p_macro->held_cnt = 0U;
    memset(p_macro->held, 0, sizeof(p_macro->held));
    return true;
}

/* 抬起：stop-on-release 的宏在触发键松开时结束。 */
void adv_macro_on_release(uint8_t ki, uint32_t now)
{
    macro_ctx_t *p_macro = &macro_ctx;

    (void)now;
    if ((p_macro->active != 0U) && (p_macro->stop_on_release != 0U) &&
        (p_macro->key == ki)) {
        _finish();
    }
}

/* 定时器：按 delay 推进步骤，处理 tap 的 down/up 和下一步 deadline。 */
bool adv_macro_tick(uint32_t now, uint32_t *next)
{
    macro_ctx_t *p_macro = &macro_ctx;
    uint8_t processed = 0U;

    if (p_macro->active == 0U) {
        return false;
    }

    if (p_macro->waiting_tap != 0U) {
        if ((int32_t)(now - p_macro->tap_up_tick) >= 0) {
            _emit_up(&p_macro->tap_code);
            p_macro->waiting_tap = 0U;
            _advance(p_macro->tap_up_tick);
        }
        else {
            _next_at(p_macro->tap_up_tick, next);
        }
    }

    while ((p_macro->active != 0U) && (p_macro->waiting_tap == 0U) &&
           ((int32_t)(now - p_macro->next_tick) >= 0) && (processed < 8U)) {
        const kadv_step_t *p_step = &p_macro->steps[p_macro->step_idx];

        processed++;

        switch (p_step->op) {
            case ADV_STEP_DOWN:
                _emit_down(&p_step->code);
                _advance(now);
                break;

            case ADV_STEP_UP:
                _emit_up(&p_step->code);
                _advance(now);
                break;

            case ADV_STEP_TAP:
                _emit_down(&p_step->code);
                p_macro->tap_code = p_step->code;
                p_macro->tap_up_tick = now + adv_tap_hold_ms();
                p_macro->waiting_tap = 1U;
                break;

            default:
                _advance(now);
                break;
        }
    }

    if (p_macro->active != 0U) {
        if (p_macro->waiting_tap != 0U) {
            _next_at(p_macro->tap_up_tick, next);
        }
        else {
            _next_at(p_macro->next_tick, next);
        }
    }

    return true;
}

/* 是否有活动宏。 */
bool adv_macro_busy(void)
{
    return macro_ctx.active != 0U;
}

/* 复位宏状态；不主动输出，panic 由 keyadv_out 负责。 */
void adv_macro_reset(void)
{
    memset(&macro_ctx, 0, sizeof(macro_ctx));
}
