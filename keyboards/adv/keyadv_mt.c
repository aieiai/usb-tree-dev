/**
 * @Author: wj
 * @Brief:  双效点击（MT）：按住为一种功能，单击为另一种功能。
 * @Date:   2024/07/02
 */
#include "keyadv_int.h"
#include "kbd_config.h"

#include <string.h>

typedef struct {
    uint8_t  active;        /* 物理键当前按住 */
    uint8_t  hold_on;       /* 按住功能已输出 */
    uint8_t  tap_pend;      /* 单击功能等待抬起 */
    uint8_t  rsv;
    uint32_t press_tick;    /* 按下时刻，ms */
    uint32_t tap_tick;      /* 单击输出时刻，ms */
    rotkc_t  tap;
    rotkc_t  hold;
} kadv_mt_t;

static kadv_mt_t s_mt[KBD_KEY_MAX];
static uint8_t s_mt_busy;

void keyadv_mt_press(uint8_t ki, const kadv_def_t *p_def, uint32_t now)
{
    kadv_mt_t *p_mt = &s_mt[ki];

    if (p_mt->active) {
        return;
    }

    /* 上一次单击尚未完成抬起，先补齐再开始新的一次 */
    if (p_mt->tap_pend) {
        keyadv_action_up(&p_mt->tap);
        p_mt->tap_pend = 0;
    }

    p_mt->tap.code = p_def->p1;
    p_mt->hold.code = p_def->p2;
    p_mt->press_tick = now;
    p_mt->hold_on = 0;
    p_mt->active = 1;
    s_mt_busy = 1U;
}

void keyadv_mt_release(uint8_t ki, uint32_t now)
{
    kadv_mt_t *p_mt = &s_mt[ki];

    if (!p_mt->active) {
        return;
    }
    p_mt->active = 0;

    if (p_mt->hold_on) {
        p_mt->hold_on = 0;
        keyadv_action_up(&p_mt->hold);
    }
    else if ((uint32_t)(now - p_mt->press_tick) >= KADV_TAP_MS) {
        /* 已到按住判定但定时尚未触发（线程迟到）：按按住处理 */
        keyadv_action_down(&p_mt->hold);
        keyadv_action_up(&p_mt->hold);
    }
    else {
        /* 未超过按住时长：判定为单击，输出单击功能并保持最短时间后抬起 */
        keyadv_action_down(&p_mt->tap);
        p_mt->tap_pend = 1;
        p_mt->tap_tick = now;
        s_mt_busy = 1U;
    }
}

void keyadv_mt_process(uint32_t now)
{
    bool busy = false;

    if (!s_mt_busy) {
        return;
    }

    for (uint8_t ki = 0U; ki < KBD_KEY_MAX; ki++) {
        kadv_mt_t *p_mt = &s_mt[ki];

        if (p_mt->active && !p_mt->hold_on) {
            if ((uint32_t)(now - p_mt->press_tick) >= KADV_TAP_MS) {
                p_mt->hold_on = 1;
                keyadv_action_down(&p_mt->hold);
            }
        }

        if (p_mt->tap_pend) {
            if ((uint32_t)(now - p_mt->tap_tick) >= KADV_TAP_HOLD_MS) {
                p_mt->tap_pend = 0;
                keyadv_action_up(&p_mt->tap);
            }
        }

        if ((p_mt->active && !p_mt->hold_on) || p_mt->tap_pend) {
            busy = true;
        }
    }

    s_mt_busy = busy ? 1U : 0U;
}

void keyadv_mt_clear(void)
{
    memset(s_mt, 0, sizeof(s_mt));
    s_mt_busy = 0U;
}
