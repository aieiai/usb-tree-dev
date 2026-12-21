/**
 * @Brief:  Macro：播放某个宏槽位内独立保存的步骤（参考 demo 的逐键参数思路）。
 * @Note:   同一时刻只有一个活动宏；步骤在播放前复制到私有缓冲，避免播放过程中
 *          配置被改写。宏可以输出 KBD/CSM/SYS/MS。
 */
#include "keyadv_int.h"

#define MACRO_HELD_MAX (KBD_ADV_MACRO_STEP_MAX)

/* 宏播放期间按下的输出码；同一个码可能被多个步骤/来源按住。 */
typedef struct {
    rotkc_t code;
    uint8_t cnt;
    uint8_t rsv[3];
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
    kadv_step_t steps[KBD_ADV_MACRO_STEP_MAX];
} macro_ctx_t;

static macro_ctx_t macro_ctx;

static void _next_at(uint32_t when, uint32_t *next)
{
    if ((when == 0U) || ((*next == 0U) || ((int32_t)(when - *next) < 0))) {
        *next = when;
    }
}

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
    memset(p_macro->held[p_macro->held_cnt].rsv, 0, sizeof(p_macro->held[0].rsv));
    p_macro->held_cnt++;
    return true;
}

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

static void _emit_down(const rotkc_t *pkc)
{
    if ((pkc->code == 0U) || !_held_add(pkc->code)) {
        return;
    }
    (void)adv_out_down(pkc);
}

static void _emit_up(const rotkc_t *pkc)
{
    uint8_t left = 0U;

    if (!_held_del(pkc->code, &left)) {
        return;
    }
    if ((pkc->ty == KCT_KBD) || (pkc->ty == KCT_MS) || (left == 0U)) {
        (void)adv_out_up(pkc);
    }
}

static void _release_all(void)
{
    macro_ctx_t *p_macro = &macro_ctx;

    while (p_macro->held_cnt != 0U) {
        rotkc_t kc = p_macro->held[p_macro->held_cnt - 1U].code;
        uint8_t cnt = p_macro->held[p_macro->held_cnt - 1U].cnt;

        p_macro->held_cnt--;
        memset(&p_macro->held[p_macro->held_cnt], 0, sizeof(p_macro->held[0]));

        if ((kc.ty == KCT_KBD) || (kc.ty == KCT_MS)) {
            for (uint8_t i = 0U; i < cnt; i++) {
                (void)adv_out_up(&kc);
            }
        }
        else {
            (void)adv_out_up(&kc);
        }
    }
}

static void _finish(void)
{
    macro_ctx_t *p_macro = &macro_ctx;

    _release_all();
    p_macro->active = 0U;
    p_macro->waiting_tap = 0U;
    p_macro->step_idx = 0U;
    p_macro->step_cnt = 0U;
}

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

/* 按下：校验/复制该宏槽位步骤并启动宏；已有宏在播放时先结束旧的。 */
static bool adv_macro_on_press(uint8_t ki, const rotkc_t *pkc, uint32_t now)
{
    macro_ctx_t *p_macro = &macro_ctx;
    uint8_t idx;
    kadv_macro_t slot;

    if ((ki >= KBD_KEY_MAX) || (pkc == NULL)) {
        return false;
    }
    idx = (uint8_t)pkc->adv.co;
    if ((idx >= KBD_ADV_MACRO_MAX) || !keyadv_slot_read(ADV_MACRO, idx, &slot)) {
        return false;
    }
    if ((slot.n == 0U) || (slot.n > KBD_ADV_MACRO_STEP_MAX)) {
        return false;
    }

    if (p_macro->active != 0U) {
        _finish();
    }

    for (uint16_t i = 0U; i < slot.n; i++) {
        p_macro->steps[i] = slot.step[i];
    }

    p_macro->active = 1U;
    p_macro->waiting_tap = 0U;
    p_macro->stop_on_release = (slot.flags & ADV_MACRO_F_STOP_ON_RELEASE) != 0U;
    p_macro->key = ki;
    p_macro->def_idx = idx;
    p_macro->step_idx = 0U;
    p_macro->step_cnt = slot.n;
    p_macro->next_tick = now + p_macro->steps[0].delay_ms;
    p_macro->tap_up_tick = 0U;
    p_macro->held_cnt = 0U;
    memset(p_macro->held, 0, sizeof(p_macro->held));
    return true;
}

static void adv_macro_on_release(uint8_t ki, uint32_t now)
{
    macro_ctx_t *p_macro = &macro_ctx;

    (void)now;
    if ((p_macro->active != 0U) && (p_macro->stop_on_release != 0U) &&
        (p_macro->key == ki)) {
        _finish();
    }
}

/* 统一事件入口。 */
void adv_macro_evt(keyadv_sta_t *p_st, const adv_evt_t *evt, const rotkc_t *pkc, uint32_t now)
{
    (void)p_st;
    if (evt->act == ADV_EVT_DOWN) {
        (void)adv_macro_on_press(evt->ki, pkc, now);
    }
    else {
        adv_macro_on_release(evt->ki, now);
    }
}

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

bool adv_macro_busy(void)
{
    return macro_ctx.active != 0U;
}

void adv_macro_clr(void)
{
    memset(&macro_ctx, 0, sizeof(macro_ctx));
}

void adv_macro_rst(void)
{
    memset(&macro_ctx, 0, sizeof(macro_ctx));
}
