/**
 * @Brief:  Macro：播放某个宏槽位内独立保存的步骤
 * @Note:   支持多个宏实例并行播放：每次触发分配一个独立实例，互不打断；
 *          步骤按需从宏数据区读取，播放期间不复制整份步骤，节省 RAM；
 *          每个实例独立跟踪自己按下的键码（共享 held 池），结束/中止时只释放本实例输出。
 *          宏可以输出 KBD/CSM/SYS/MS。
 */
#include "keyadv_int.h"

/* 可同时并行播放的宏实例数。 */
#define MACRO_INST_MAX (4)
/* 所有实例共享的已按住键码表；至少能覆盖单个 100 步宏全部按住的键。 */
#define MACRO_HELD_MAX (KBD_ADV_MACRO_STEP_MAX * 2)

/* 宏播放期间按下的输出码；同一个码可能被多个步骤/实例按住，按 owner 区分来源。
 * 1 字节对齐紧凑存储，减少静态 RAM 占用。 */
// #pragma GCC diagnostic push
// #pragma GCC diagnostic ignored "-Wpacked-not-aligned"
typedef struct __attribute__((packed)) {
    uint32_t kc;
    uint8_t cnt;
    uint8_t owner;
} macro_held_t;

_Static_assert(sizeof(macro_held_t) == 6U, "macro_held_t must be 6 bytes");

/* 宏实例状态：字段按宽度从大到小排列并 1 字节对齐，尽量压缩体积。 */
typedef struct __attribute__((packed)) {
    uint32_t kc;
    uint32_t next_tick;
    uint32_t tap_up_tick;
    uint16_t def_idx;
    uint8_t  active;
    uint8_t  waiting_tap;
    uint8_t  stop_on_release;
    uint8_t  key;
    uint8_t  step_idx;      /* 0..100 */
    uint8_t  step_cnt;      /* 1..100 */
    uint8_t  tap_hold_ms;   /* 2..100 */
} macro_inst_t;
// #pragma GCC diagnostic pop

_Static_assert(sizeof(macro_inst_t) == 21U, "macro_inst_t must be 21 bytes");

static macro_inst_t s_inst[MACRO_INST_MAX];
static macro_held_t s_held[MACRO_HELD_MAX];

static void _next_at(uint32_t when, uint32_t *next)
{
    if ((when == 0U) || ((*next == 0U) || ((int32_t)(when - *next) < 0))) {
        *next = when;
    }
}

static macro_held_t *_held_find(uint8_t owner, uint32_t code)
{
    for (uint16_t i = 0U; i < MACRO_HELD_MAX; i++) {
        if ((s_held[i].cnt != 0U) && (s_held[i].owner == owner) &&
            (s_held[i].kc == code)) {
            return &s_held[i];
        }
    }
    return NULL;
}

static bool _held_add(uint8_t owner, const rotkc_t *pkc)
{
    macro_held_t *p_held;

    if ((pkc == NULL) || (pkc->code == 0U)) {
        return false;
    }
    p_held = _held_find(owner, pkc->code);
    if (p_held != NULL) {
        if (p_held->cnt < 0xFFU) {
            p_held->cnt++;
        }
        return true;
    }
    for (uint16_t i = 0U; i < MACRO_HELD_MAX; i++) {
        if (s_held[i].cnt == 0U) {
            s_held[i].kc = pkc->code;
            s_held[i].cnt = 1U;
            s_held[i].owner = owner;
            return true;
        }
    }
    return false;
}

static bool _held_del(uint8_t owner, uint32_t code)
{
    macro_held_t *p_held = _held_find(owner, code);

    if ((p_held == NULL) || (p_held->cnt == 0U)) {
        return false;
    }
    p_held->cnt--;
    if (p_held->cnt == 0U) {
        p_held->owner = 0U;
        p_held->kc = 0U;
    }
    return true;
}

static void _emit_down(uint8_t owner, const rotkc_t *pkc)
{
    if (!_held_add(owner, pkc)) {
        return;
    }
    (void)adv_out_down(pkc);
}

static void _emit_up(uint8_t owner, const rotkc_t *pkc)
{
    if ((pkc == NULL) || (pkc->code == 0U) || !_held_del(owner, pkc->code)) {
        return;
    }
    /* 每次 UP 都向输出层递减一次，保持 KBD/MS 引用计数与 SYS/CSM 账本一致。 */
    (void)adv_out_up(pkc);
}

/* 释放某个宏实例当前仍按住的全部键码。 */
static void _release_all(uint8_t owner)
{
    for (uint16_t i = 0U; i < MACRO_HELD_MAX; i++) {
        if ((s_held[i].cnt != 0U) && (s_held[i].owner == owner)) {
            rotkc_t kc = { .code = s_held[i].kc };
            uint8_t cnt = s_held[i].cnt;

            s_held[i].cnt = 0U;
            s_held[i].owner = 0U;
            s_held[i].kc = 0U;
            for (uint8_t n = 0U; n < cnt; n++) {
                (void)adv_out_up(&kc);
            }
        }
    }
}

static void _finish(uint8_t inst_idx)
{
    macro_inst_t *p_macro = &s_inst[inst_idx];

    _release_all(inst_idx);
    p_macro->active = 0U;
    p_macro->waiting_tap = 0U;
    p_macro->step_idx = 0U;
    p_macro->step_cnt = 0U;
    p_macro->next_tick = 0U;
    p_macro->tap_up_tick = 0U;
    p_macro->kc = 0U;
}

/* 推进到下一步；超出步数或步骤读取失败时结束本实例。 */
static void _advance(uint8_t inst_idx, uint32_t now)
{
    macro_inst_t *p_macro = &s_inst[inst_idx];
    kadv_step_t step;
    uint16_t delay;

    p_macro->step_idx++;
    if (p_macro->step_idx >= p_macro->step_cnt) {
        _finish(inst_idx);
        return;
    }
    if (!keyadv_macro_step_read(p_macro->def_idx, p_macro->step_idx, &step)) {
        _finish(inst_idx);
        return;
    }

    delay = step.delay;
    /* Keep at least one report interval between steps so a DOWN/UP pair is not
     * collapsed by the host into "never pressed". */
    if (delay < p_macro->tap_hold_ms) {
        delay = p_macro->tap_hold_ms;
    }
    p_macro->next_tick = now + delay;
}

static int _inst_alloc(void)
{
    for (uint8_t i = 0U; i < MACRO_INST_MAX; i++) {
        if (s_inst[i].active == 0U) {
            return (int)i;
        }
    }
    return -1;
}

/* 按下：分配一个新的宏实例并开始播放，不打断其它正在播放的宏。 */
static bool adv_macro_on_press(uint8_t ki, const rotkc_t *pkc, uint32_t now)
{
    uint16_t idx;
    kadv_macro_t slot;
    kadv_step_t step0;
    int inst_idx;
    macro_inst_t *p_macro;

    if ((ki >= KBD_KEY_MAX) || (pkc == NULL)) {
        return false;
    }
    idx = pkc->adv.idx;
    if (!keyadv_macro_read(idx, &slot, NULL, 0U)) {
        return false;
    }
    if ((slot.n == 0U) || (slot.n > KBD_ADV_MACRO_STEP_MAX)) {
        return false;
    }
    if (!keyadv_macro_step_read(idx, 0U, &step0)) {
        return false;
    }
    inst_idx = _inst_alloc();
    if (inst_idx < 0) {
        return false;
    }

    p_macro = &s_inst[inst_idx];
    memset(p_macro, 0, sizeof(*p_macro));
    p_macro->active = 1U;
    p_macro->stop_on_release = (slot.flags & ADV_MACRO_F_STOP_ON_RELEASE) != 0U;
    p_macro->key = ki;
    p_macro->def_idx = idx;
    p_macro->tap_hold_ms = (uint8_t)adv_eff_hold_ms(slot.tap_hold_ms);
    p_macro->step_idx = 0U;
    p_macro->step_cnt = slot.n;
    p_macro->next_tick = now + step0.delay;
    return true;
}

/* 抬起：只结束由该按键触发且开启 stop-on-release 的宏实例。 */
static void adv_macro_on_release(uint8_t ki, uint32_t now)
{
    (void)now;
    for (uint8_t i = 0U; i < MACRO_INST_MAX; i++) {
        macro_inst_t *p_macro = &s_inst[i];

        if ((p_macro->active != 0U) && (p_macro->stop_on_release != 0U) &&
            (p_macro->key == ki)) {
            _finish(i);
        }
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
    bool any_active = false;

    for (uint8_t inst_idx = 0U; inst_idx < MACRO_INST_MAX; inst_idx++) {
        macro_inst_t *p_macro = &s_inst[inst_idx];
        uint8_t processed = 0U;

        if (p_macro->active == 0U) {
            continue;
        }
        any_active = true;

        if (p_macro->waiting_tap != 0U) {
            if ((int32_t)(now - p_macro->tap_up_tick) >= 0) {
                rotkc_t tap = { .code = p_macro->kc };

                _emit_up(inst_idx, &tap);
                p_macro->waiting_tap = 0U;
                _advance(inst_idx, p_macro->tap_up_tick);
            }
            else {
                _next_at(p_macro->tap_up_tick, next);
            }
        }

        while ((p_macro->active != 0U) && (p_macro->waiting_tap == 0U) &&
               ((int32_t)(now - p_macro->next_tick) >= 0) && (processed < 8U)) {
            kadv_step_t step;

            processed++;
            if (!keyadv_macro_step_read(p_macro->def_idx, p_macro->step_idx, &step)) {
                _finish(inst_idx);
                break;
            }

            switch (step.op) {
                case ADV_STEP_DOWN:
                    _emit_down(inst_idx, &step.code);
                    _advance(inst_idx, now);
                    break;

                case ADV_STEP_UP:
                    _emit_up(inst_idx, &step.code);
                    _advance(inst_idx, now);
                    break;

                case ADV_STEP_TAP:
                    _emit_down(inst_idx, &step.code);
                    p_macro->kc = step.code.code;
                    p_macro->tap_up_tick = now + p_macro->tap_hold_ms;
                    p_macro->waiting_tap = 1U;
                    break;

                default:
                    _advance(inst_idx, now);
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
    }

    return any_active;
}

bool adv_macro_busy(void)
{
    for (uint8_t i = 0U; i < MACRO_INST_MAX; i++) {
        if (s_inst[i].active != 0U) {
            return true;
        }
    }
    return false;
}

void adv_macro_clr(void)
{
    memset(s_inst, 0, sizeof(s_inst));
    memset(s_held, 0, sizeof(s_held));
}

void adv_macro_rst(void)
{
    memset(s_inst, 0, sizeof(s_inst));
    memset(s_held, 0, sizeof(s_held));
}
