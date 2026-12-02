/**
 * @Brief:  瞬时释放（SOCD）：监测两个物理键，按设定模式决定输出。
 * @Note:   支持后输入优先、按键 1 绝对优先、按键 2 绝对优先、中立四种模式。
 */
#include "keyadv_int.h"
#include "kbd_config.h"

#include <string.h>

typedef struct {
    uint8_t  k1;        /* 按键 1 物理序号 */
    uint8_t  k2;        /* 按键 2 物理序号 */
    uint8_t  md;        /* SOCD 模式 */
    uint8_t  d1;        /* 按键 1 物理按下 */
    uint8_t  d2;        /* 按键 2 物理按下 */
    uint8_t  out;       /* 当前输出：0 无，1 按键 1，2 按键 2 */
    uint8_t  last;      /* 最近按下的按键：1 / 2 */
    uint8_t  rsv;
    rotkc_t  kc1;       /* 按键 1 按下时缓存的键码 */
    rotkc_t  kc2;       /* 按键 2 按下时缓存的键码 */
} kadv_socd_t;

static kadv_socd_t s_socd[KADV_SOCD_MAX];
static uint8_t s_socd_cnt;
static uint8_t s_socd_owner[KBD_KEY_MAX];   /* 0：未分配，其它：规则下标 + 1 */

void keyadv_socd_reload(void)
{
    memset(s_socd, 0, sizeof(s_socd));
    memset(s_socd_owner, 0, sizeof(s_socd_owner));
    s_socd_cnt = 0U;

    for (uint8_t slot = 0U; (slot < g_oba.cnt) && (s_socd_cnt < KADV_SOCD_MAX); slot++) {
        const kadv_def_t *p_def = &g_oba.def[slot];
        kadv_socd_t *p_rule = NULL;

        if ((p_def->ty != ADV_SOCD) || (p_def->p1 >= KBD_KEY_MAX) ||
            (p_def->p2 >= KBD_KEY_MAX) || (p_def->p1 == p_def->p2) ||
            (p_def->md >= KADV_SOCD_MD_MAX)) {
            continue;
        }

        /* 同一个物理键只允许出现在一条规则里 */
        if ((s_socd_owner[p_def->p1] != 0U) || (s_socd_owner[p_def->p2] != 0U)) {
            continue;
        }

        p_rule = &s_socd[s_socd_cnt];
        p_rule->k1 = (uint8_t)p_def->p1;
        p_rule->k2 = (uint8_t)p_def->p2;
        p_rule->md = p_def->md;
        s_socd_owner[p_rule->k1] = (uint8_t)(s_socd_cnt + 1U);
        s_socd_owner[p_rule->k2] = (uint8_t)(s_socd_cnt + 1U);
        s_socd_cnt++;
    }
}

bool keyadv_socd_owns(uint8_t ki)
{
    return (ki < KBD_KEY_MAX) && (s_socd_owner[ki] != 0U);
}

/* 根据当前物理键状态计算应当输出的按键：0 无，1 按键 1，2 按键 2 */
static uint8_t _socd_want(const kadv_socd_t *p_rule)
{
    if (p_rule->d1 && p_rule->d2) {
        switch (p_rule->md) {
            case KADV_SOCD_K1:
                return 1U;
            case KADV_SOCD_K2:
                return 2U;
            case KADV_SOCD_NEUTRAL:
                return 0U;
            case KADV_SOCD_LAST:
            default:
                return p_rule->last;
        }
    }

    return p_rule->d1 ? 1U : (p_rule->d2 ? 2U : 0U);
}

/* 输出状态变化：先抬起旧键，再按下新键 */
static void _socd_apply(kadv_socd_t *p_rule, uint8_t want)
{
    if (want == p_rule->out) {
        return;
    }

    if (p_rule->out == 1U) {
        keyadv_action_up(&p_rule->kc1);
    }
    else if (p_rule->out == 2U) {
        keyadv_action_up(&p_rule->kc2);
    }

    if (want == 1U) {
        keyadv_action_down(&p_rule->kc1);
    }
    else if (want == 2U) {
        keyadv_action_down(&p_rule->kc2);
    }

    p_rule->out = want;
}

bool keyadv_socd_handle_press(uint8_t ki, const rotkc_t *pkc)
{
    kadv_socd_t *p_rule = NULL;
    uint8_t idx;

    if ((s_socd_cnt == 0U) || (pkc == NULL) || (ki >= KBD_KEY_MAX)) {
        return false;
    }

    idx = s_socd_owner[ki];
    if (idx == 0U) {
        return false;
    }
    p_rule = &s_socd[idx - 1U];

    if (ki == p_rule->k1) {
        if (p_rule->d1) {
            return true;
        }
        p_rule->d1 = 1U;
        p_rule->kc1 = *pkc;
        p_rule->last = 1U;
    }
    else {
        if (p_rule->d2) {
            return true;
        }
        p_rule->d2 = 1U;
        p_rule->kc2 = *pkc;
        p_rule->last = 2U;
    }

    _socd_apply(p_rule, _socd_want(p_rule));
    return true;
}

bool keyadv_socd_handle_release(uint8_t ki)
{
    kadv_socd_t *p_rule = NULL;
    uint8_t idx;

    if ((s_socd_cnt == 0U) || (ki >= KBD_KEY_MAX)) {
        return false;
    }

    idx = s_socd_owner[ki];
    if (idx == 0U) {
        return false;
    }
    p_rule = &s_socd[idx - 1U];

    if (ki == p_rule->k1) {
        if (!p_rule->d1) {
            /* 未经本规则接管（例如规则加载前已按下），交回普通流程 */
            return false;
        }
        p_rule->d1 = 0U;
    }
    else {
        if (!p_rule->d2) {
            return false;
        }
        p_rule->d2 = 0U;
    }

    _socd_apply(p_rule, _socd_want(p_rule));
    return true;
}

void keyadv_socd_clear(void)
{
    for (uint8_t i = 0U; i < s_socd_cnt; i++) {
        s_socd[i].d1 = 0U;
        s_socd[i].d2 = 0U;
        s_socd[i].out = 0U;
        s_socd[i].last = 0U;
    }
}
