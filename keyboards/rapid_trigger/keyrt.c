/**
 * @Author: wj
 * @Brief:  key rapid trigger.
 * @Date:   2024/07/02
 * @Note:   快速触发在常规触发门控内按按键运动方向跟踪极值：
 *            - KTRG_TY_RT：按键越过常规触发阈值进入跟踪区，回到常规释放
 *              阈值时退出；跟踪区内向上回弹超过抬起灵敏度即抬起，向下压
 *              超过按下灵敏度即再次按下；
 *            - KTRG_TY_RT_CTN：整个行程持续跟踪，不依赖常规触发阈值，
 *              向下超过按下灵敏度触发、向上超过抬起灵敏度抬起。
 */
#include "keyrt.h"
#include "keyevt.h"
#include "keyprop.h"
#include "keyaxis.h"
#include "kbd_config.h"

typedef struct {
    uint8_t gate;       /* RT 常规触发门控：1 表示处于按下阈值内 */
    uint8_t active;     /* 1 表示已进入快速触发跟踪区 */
    uint8_t pressed;    /* 1 表示当前输出按下态 */
    uint8_t rsv;
    int32_t min_dst;    /* 跟踪区内最小深度（um） */
    int32_t max_dst;    /* 跟踪区内最大深度（um） */
    int32_t sens_p;
    int32_t sens_r;
} __attribute__((aligned(4))) keyrt_t;

static keyrt_t keyrt[KBD_KEY_MAX];


/**
 * @brief:  Read the latest quick trigger sensitivity parameter of the key and cache it to the running state.
 * @param:  None
 * @return: None
 */
void keyrt_reload(uint8_t ki)
{
    keyrt_t *p_rt = &keyrt[ki];
    const keyattr_t *p_attr = &g_obkp.attr[ki];

    uint16_t dst_p = p_attr->rt.dst_p;
    uint16_t dst_r = p_attr->rt.dst_r;
    p_rt->sens_p   = (dst_p == 0) ? 1 : (int32_t)dst_p;
    p_rt->sens_r   = (dst_r == 0) ? 1 : (int32_t)dst_r;
}


/**
 * @brief:  处理按键的快速触发事件，并直接更新 g_keyevt[ki].trg。
 * @param:  The index of the key
 * @return: None
 *
 *          常规模式（KTRG_TY_NOM）不会调用本函数。进入跟踪区后输出按下/
 *          抬起边沿与保持态，供 core 的按键事件分发直接使用。
 */
void keyrt_process(uint8_t ki)
{
    keyrt_t *p_rt = &keyrt[ki];
    keyevt_t *p_evt = &g_keyevt[ki];
    const keyattr_t *p_attr = &g_obkp.attr[ki];
    int32_t cur    = (p_evt->d < 0.0f) ? 0 : (int32_t)p_evt->d;

    if (!_keyrt_is_ctn(p_attr)) {
        if (p_rt->gate == 0U) {
            /* 大门前按常规触发阈值判定，未越过时保持抬起态。 */
            if (!_keyevt_thv_is_press(p_evt)) {
                p_evt->trg = KEVT_TRG_U2U;
                return;
            }
            p_rt->gate    = 1U;
            p_rt->active  = 1U;
            p_rt->pressed = 1U;
            p_rt->min_dst = cur;
            p_rt->max_dst = cur;
            p_evt->trg    = KEVT_TRG_U2D;
            return;
        }
        /* 回到常规释放阈值即退出跟踪区，释放边沿只发一次。 */
        if (_keyevt_thv_is_release(p_evt)) {
            uint8_t was_pressed = p_rt->pressed;

            keyrt_reset_force(ki);
            p_evt->trg = (was_pressed != 0U) ? KEVT_TRG_D2U : KEVT_TRG_U2U;
            return;
        }
    }
    else {
        if (p_rt->active == 0U) {
            /* 持续模式首次触发同样以常规触发点为起点。 */
            if (!_keyevt_thv_is_press(p_evt)) {
                p_evt->trg = KEVT_TRG_U2U;
                return;
            }
            p_rt->active  = 1U;
            p_rt->pressed = 1U;
            p_rt->min_dst = cur;
            p_rt->max_dst = cur;
            p_evt->trg    = KEVT_TRG_U2D;
            return;
        }
        /* 持续模式在按键完全回到顶部后才退出跟踪区，下次按下重新按常规触发点判定。 */
        if (p_evt->pos == KEVT_POS_TOP) {
            uint8_t was_pressed = p_rt->pressed;

            keyrt_reset_force(ki);
            p_evt->trg = (was_pressed != 0U) ? KEVT_TRG_D2U : KEVT_TRG_U2U;
            return;
        }
    }

    if (p_rt->pressed != 0U) {
        int32_t rel;

        if (cur > p_rt->max_dst) {
            p_rt->max_dst = cur;
        }
        /* 相对跟踪区最深点向上回弹超过抬起灵敏度即释放。 */
        rel = p_rt->max_dst - p_rt->sens_r;
        if (rel < 0) {
            rel = 0;
        }
        if (cur <= rel) {
            p_rt->pressed = 0U;
            p_rt->min_dst = cur;
            p_evt->trg    = KEVT_TRG_D2U;
        }
        else {
            p_evt->trg = KEVT_TRG_D2D;
        }
    }
    else {
        int32_t press;

        if (cur < p_rt->min_dst) {
            p_rt->min_dst = cur;
        }
        /* 相对跟踪区最浅点向下压超过按下灵敏度即再次按下。 */
        press = p_rt->min_dst + p_rt->sens_p;
        if (press > (int32_t)KAXIS_STROKE_MAX) {
            press = (int32_t)KAXIS_STROKE_MAX;
        }
        if (cur >= press) {
            p_rt->pressed = 1U;
            p_rt->max_dst = cur;
            p_evt->trg    = KEVT_TRG_U2D;
        }
        else {
            p_evt->trg = KEVT_TRG_U2U;
        }
    }
}


/**
 * @brief:  Reset only when the tracking area has been entered.
 * @param:  The index of the key.
 * @return: None
 */

void keyrt_reset(uint8_t ki)
{
    if (keyrt[ki].active) {
        keyrt_reset_force(ki);
    }
}

/**
 * @brief:  Force reset the quick trigger status of a key.
 * @param:  The index of the key.
 * @return: None
 */
void keyrt_reset_force(uint8_t ki)
{
    keyrt_t *p_rt = &keyrt[ki];

    p_rt->gate    = 0U;
    p_rt->active  = 0U;
    p_rt->pressed = 0U;
    p_rt->min_dst = INT32_MAX;
    p_rt->max_dst = INT32_MIN;
}

/**
 * @brief:  Initialize the key rapid trigger module.
 * @param:  None
 * @return: None
 */
void keyrt_init(void)
{
    for (uint8_t ki = 0; ki < KBD_KEY_MAX; ki++) {
        keyrt_reload(ki);
        keyrt_reset_force(ki);
    }
}
