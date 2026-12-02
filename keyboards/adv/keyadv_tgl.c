/**
 * @Author: wj
 * @Brief:  切换开关（TGL）：单击切换持续触发，按住则正常触发。
 * @Date:   2024/07/02
 */
#include "keyadv_int.h"
#include "kbd_config.h"

#include <string.h>

typedef struct {
    uint8_t  active;        /* 物理键当前按住 */
    uint8_t  was_on;        /* 按下时该定义是否已处于常驻触发状态 */
    uint8_t  slot;          /* 定义下标 */
    uint8_t  rsv;
    uint32_t press_tick;    /* 按下时刻，ms */
    uint32_t code;          /* 按下时缓存的切换键码 */
} kadv_tgl_key_t;

static kadv_tgl_key_t s_tgl_key[KBD_KEY_MAX];
static uint32_t s_tgl_code[KADV_SLOT_MAX];  /* 常驻触发中的键码 */
static uint8_t  s_tgl_on[KADV_SLOT_MAX];    /* 常驻触发状态，按定义槽位保存 */

void keyadv_tgl_press(uint8_t ki, uint8_t slot, const kadv_def_t *p_def, uint32_t now)
{
    kadv_tgl_key_t *p_key = &s_tgl_key[ki];
    rotkc_t kc;

    if (p_key->active || (slot >= KADV_SLOT_MAX)) {
        return;
    }

    p_key->active = 1;
    p_key->was_on = s_tgl_on[slot];
    p_key->slot = slot;
    p_key->press_tick = now;
    p_key->code = p_def->p1;

    if (p_key->was_on) {
        /* 已处于常驻触发：按下不重复输出，等待抬起判定是否关闭 */
        return;
    }

    /* 未常驻：先按正常按键输出，抬起时再根据时长决定保持或释放 */
    kc.code = p_key->code;
    s_tgl_code[slot] = p_key->code;
    keyadv_action_down(&kc);
}

void keyadv_tgl_release(uint8_t ki, uint32_t now)
{
    kadv_tgl_key_t *p_key = &s_tgl_key[ki];
    rotkc_t kc;

    if (!p_key->active) {
        return;
    }
    p_key->active = 0;
    kc.code = p_key->code;

    if ((uint32_t)(now - p_key->press_tick) < KADV_TAP_MS) {
        /* 单击：切换常驻状态 */
        if (p_key->was_on) {
            s_tgl_on[p_key->slot] = 0U;
            s_tgl_code[p_key->slot] = 0U;
            keyadv_action_up(&kc);
        }
        else {
            s_tgl_on[p_key->slot] = 1U;
            s_tgl_code[p_key->slot] = p_key->code;
        }
    }
    else {
        /* 按住：普通触发，抬起即释放；原本常驻的状态保持不变 */
        if (!p_key->was_on) {
            s_tgl_code[p_key->slot] = 0U;
            keyadv_action_up(&kc);
        }
    }
}

void keyadv_tgl_clear(void)
{
    memset(s_tgl_key, 0, sizeof(s_tgl_key));
    memset(s_tgl_on, 0, sizeof(s_tgl_on));
    memset(s_tgl_code, 0, sizeof(s_tgl_code));
}
