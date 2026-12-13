/**
 * @Brief:  高级键 per-physical-key 运行时状态。
 * @Note:   一个物理键同一时刻只可能属于一个高级键功能，因此 combo/shortcut/
 *          replace/MT/TGL 的每键状态共用一个 tagged union；tag 由 keyadv.c 的
 *          owner 和本文件的 adv_key_type 共同维护：
 *          - owner：抬起时选择 feature，并保证释放路由正确；
 *          - adv_key_type：union 成员复用前判断是否需要清理旧状态。
 */
#ifndef KEY_ADV_KEY_H
#define KEY_ADV_KEY_H

#include "keyadv.h"
#include "kbd_config.h"

/* Combo：每个参与键的判定状态和回退输出码。
 * code 是 pending/pass/tap-up 期间实际要输出的 KBD 键码；不能只依赖
 * keysnap，因为 core 在 release 时会先 take 快照，pending 回退可能晚于它。 */
typedef struct {
    uint8_t  state;         /* C_*，定义在 keyadv_combo.c */
    uint8_t  down;          /* 物理键是否仍按住 */
    uint8_t  rsv[2];
    uint32_t tap_up_tick;   /* C_TAP_UP 的抬起桥接截止 tick */
    uint32_t code;          /* 回退/透传要输出的键码 */
} adv_combo_key_t;

/* Shortcut：一次按下输出的和弦键码，按 modifiers-first 顺序保存。
 * 保存完整 rotkc_t，而不是只存 KBD usage：后续可能扩展到鼠标/多媒体/系统键。 */
typedef struct {
    uint8_t  active;                    /* 本键当前是否输出和弦 */
    uint8_t  n;                         /* down[] 有效数量 */
    uint8_t  idx;                       /* 定义槽位，用于 ADV_SRC */
    uint8_t  rsv;
    rotkc_t  down[ADV_CHORD_MAX];       /* 已输出的和弦键码 */
} adv_shortcut_key_t;

/* Replace：本键当前要替换成的完整目标键码。 */
typedef struct {
    uint8_t  active;
    uint8_t  idx;
    uint8_t  rsv[2];
    rotkc_t  target;
} adv_replace_key_t;

/* MT：本键的 tap/hold 判定状态。
 * tap/hold 保存完整 rotkc_t，为后续鼠标/多媒体/系统键输出预留。 */
typedef struct {
    uint8_t  state;         /* M_IDLE/M_PENDING/M_HOLD/M_TAP_UP */
    uint8_t  def_idx;       /* 定义槽位，用于 ADV_SRC 和调试 */
    uint8_t  flags;         /* ADV_MT_F_* */
    uint8_t  rsv;
    uint16_t term;          /* 判定窗口 ms */
    uint32_t press_tick;    /* 按下 tick */
    uint32_t tap_up_tick;   /* tap 输出后等待抬起的 tick */
    rotkc_t  tap;           /* tap 输出码快照 */
    rotkc_t  hold;          /* hold 输出码快照 */
} adv_mt_key_t;

/* TGL：本键一次按下的长短按判定；on 常驻状态在 tgl_ctx 中按定义槽位保存。 */
typedef struct {
    uint8_t  active;
    uint8_t  was_on;        /* 按下瞬间该槽位是否已常驻 */
    uint8_t  idx;           /* 定义槽位 */
    uint8_t  rsv;
    uint16_t term;          /* 长按阈值 ms */
    uint32_t press_tick;
    rotkc_t  code;          /* 输出码快照 */
} adv_tgl_key_t;

/* SOCD/RS：本键在双键规则中的角色。
 * pair 是规则运行状态池下标；pair=0xFF 表示定义已失效，按普通键透传。
 * 规则状态不按定义槽位索引，配置重载时已按下的键仍能正确释放。 */
typedef struct {
    uint8_t  active;
    uint8_t  pair;
    uint8_t  side;          /* 0：keys[0]，1：keys[1]，0xFF：透传 */
    uint8_t  rsv;
    uint32_t code;          /* 透传输出码 */
} adv_pair_key_t;

/* 一个物理键一份；由 adv_key_type 决定当前有效的成员。 */
typedef union {
    adv_combo_key_t    combo;
    adv_shortcut_key_t shortcut;
    adv_replace_key_t  replace;
    adv_mt_key_t       mt;
    adv_tgl_key_t      tgl;
    adv_pair_key_t     socd;
    adv_pair_key_t     rs;
} keyadv_sta_t;

extern keyadv_sta_t adv_keys[KBD_KEY_MAX];
/* union 当前成员类型，取值 ADV_*；0xFF 表示未使用。 */
extern uint8_t adv_key_type[KBD_KEY_MAX];

/**
 * @Brief:  为新一次按下准备 union 槽位。
 * @Note:   type 变化时先 cancel 旧 feature 可能遗留的 tap-up/hold 输出，再清空
 *          槽位；同类型按下保留状态，供 combo/MT 自己处理 tap-up。
 * @return  槽位指针；ki 越界返回 NULL。
 */
keyadv_sta_t *adv_key_prepare(uint8_t ki, uint8_t type);

/* 清空全部 per-key 状态；由 _adv_reset_all() 统一调用。 */
void adv_key_reset_all(void);

#endif /* KEY_ADV_KEY_H */
