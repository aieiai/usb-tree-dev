/**
 * @Author:
 * @Brief:  key advanced.
 * @Date:   2024/07/02
 */
#ifndef KEY_ADVANCED_H
#define KEY_ADVANCED_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "rotsta.h"
#include "keycode.h"

#define MAGIC_OBA 0x4B414244U /* 'KABD' */
#define OBA_VER   4U /* 格式版本；DKS 改为完整 rotkc_t 键码后升级，旧数据自动回默认值 */

/* 每类高级键独立的槽位数量上限，映射键的 adv.co 是本类型槽位下标。 */
#define ADV_SLOT_MAX            (16U)
#define KBD_ADV_MT_MAX          (ADV_SLOT_MAX)
#define KBD_ADV_TGL_MAX         (ADV_SLOT_MAX)
#define KBD_ADV_MPT_MAX         (ADV_SLOT_MAX)
#define KBD_ADV_END_MAX         (ADV_SLOT_MAX)
#define KBD_ADV_SOCD_MAX        (ADV_SLOT_MAX)
#define KBD_ADV_RS_MAX          (ADV_SLOT_MAX)
#define KBD_ADV_COMBO_MAX       (ADV_SLOT_MAX)
#define KBD_ADV_SHORTCUT_MAX    (ADV_SLOT_MAX)
#define KBD_ADV_REPLACE_MAX     (ADV_SLOT_MAX)
#define KBD_ADV_MACRO_MAX       (ADV_SLOT_MAX)
#define KBD_ADV_DKS_MAX         (ADV_SLOT_MAX)

#define ADV_COMBO_KEY_MAX   (4U)
#define ADV_CHORD_MAX       (4U)
#define KBD_ADV_MPT_LEVELS  (3U)
#define KBD_ADV_DKS_KEY_MAX (8U)
/* 每个宏槽位独立保存的步骤数上限（不再使用全局共享步骤池）。 */
#define KBD_ADV_MACRO_STEP_MAX (16U)

#define ADV_TAP_TERM_DFT_MS (200U)
#define ADV_TAP_HOLD_MS     (10U)
#define ADV_COMBO_TERM_MS   (30U)

/* keyadv_post_press()/release() event flags. */
#define ADV_EVT_F_ADV      (1U << 0) /* mapping is KCT_ADV */
#define ADV_EVT_F_WITHHELD (1U << 1) /* core suppressed output, adv owns it */

/* flags，按类型解释。 */
#define ADV_COMBO_F_ONESHOT        (1U << 0)
#define ADV_MT_F_PERMISSIVE_HOLD   (1U << 0)
#define ADV_MACRO_F_STOP_ON_RELEASE (1U << 0)

/* SOCD / RS 的判定模式，顺序与上位机选项一致（参考 demo）。 */
#define ADV_SOCD_MODE_OFF     (0U) /* 关闭：两侧独立直通 */
#define ADV_SOCD_MODE_LAST    (1U) /* 后输入优先 */
#define ADV_SOCD_MODE_A       (2U) /* keys[0] 绝对优先 */
#define ADV_SOCD_MODE_B       (3U) /* keys[1] 绝对优先 */
#define ADV_SOCD_MODE_NEUTRAL (4U) /* 中立：同按时都不输出 */
#define ADV_SOCD_MODE_MAX     (5U)
#define ADV_RS_MODE_MAX       ADV_SOCD_MODE_MAX

typedef enum {
    ADV_STEP_TAP = 0,
    ADV_STEP_DOWN,
    ADV_STEP_UP,
} adv_step_op;

/* 宏步骤：8 字节，协议与 flash 布局固定。 */
typedef struct {
    uint16_t delay_ms;  /* 相对下一步的等待时间 */
    uint8_t  op;        /* ADV_STEP_TAP/DOWN/UP */
    uint8_t  rsv;
    rotkc_t  code;      /* 输出的键码；0 表示纯延时 */
} __attribute__((aligned(4))) kadv_step_t;

/* ---- 各类型独立参数区，参考 demo 的 g_oba 布局 ---- */
typedef struct {
    rotkc_t  tap_code;
    rotkc_t  hold_code;
    uint16_t tap_ms;
    uint8_t  flags;
    uint8_t  rsv;
} __attribute__((aligned(4))) kadv_mt_t;

typedef struct {
    rotkc_t  code;
    uint16_t tap_ms;
    uint16_t rsv;
} __attribute__((aligned(4))) kadv_tgl_t;

typedef struct {
    rotkc_t  code[KBD_ADV_MPT_LEVELS];
    uint16_t depth[KBD_ADV_MPT_LEVELS];
    uint16_t rsv;
} __attribute__((aligned(4))) kadv_mpt_t;

typedef struct {
    rotkc_t code;
    rotkc_t release_code;
} __attribute__((aligned(4))) kadv_end_t;

/*
 * DKS 键码事件：buffer 为原始 8 bit 事件掩码，bit 为按位定义，调试时可直接展开查看。
 * bit(2*a)=阶段 a 按下(U2D)，bit(2*a+1)=阶段 a 抬起(D2U)：
 *   阶段0 按下初段、阶段1 按下触底、阶段2 抬起初段、阶段3 完全释放。
 */
typedef union {
    uint8_t buffer;
    struct {
        uint8_t act0_u2d:1;
        uint8_t act0_d2u:1;
        uint8_t act1_u2d:1;
        uint8_t act1_d2u:1;
        uint8_t act2_u2d:1;
        uint8_t act2_d2u:1;
        uint8_t act3_u2d:1;
        uint8_t act3_d2u:1;
    } bit;
} kadv_dks_evt_t;

_Static_assert(sizeof(kadv_dks_evt_t) == 1U, "kadv_dks_evt_t must be 1 byte");

/*
 * DKS（Dynamic Keystroke）：两个深度阈值 + 最多 8 个完整 rotkc_t 键码，
 * 每个键码通过 8 bit 事件位绑定到 4 个动作阶段（参考量产 sk_dks.c）。
 */
typedef struct {
    uint16_t top_depth;                  /* 起始/完全释放深度（µm，距顶部） */
    uint16_t bot_depth;                  /* 触底/抬起深度（µm，距顶部） */
    rotkc_t  key_code[KBD_ADV_DKS_KEY_MAX]; /* 完整键码，code==0 为空槽 */
    kadv_dks_evt_t key_event[KBD_ADV_DKS_KEY_MAX];
    uint8_t  flags;
    uint8_t  rsv[3];
} __attribute__((aligned(4))) kadv_dks_t;

typedef struct {
    rotkc_t code[2];
    uint8_t mode;
    uint8_t rsv[3];
} __attribute__((aligned(4))) kadv_socd_t;

typedef struct {
    rotkc_t code[2];
    uint8_t mode;
    uint8_t rsv[3];
} __attribute__((aligned(4))) kadv_rs_t;

typedef struct {
    uint8_t n;                          /* 物理键数量 2..4 */
    uint8_t keys[ADV_COMBO_KEY_MAX];    /* 物理键索引 */
    uint8_t out_n;                      /* chord 输出数量 */
    uint8_t flags;
    uint8_t rsv[2];
    rotkc_t out[ADV_CHORD_MAX];         /* 组合键输出 */
} __attribute__((aligned(4))) kadv_combo_t;

typedef struct {
    uint8_t n;                          /* 和弦键数量 1..4 */
    uint8_t flags;
    uint8_t rsv[2];
    rotkc_t key[ADV_CHORD_MAX];         /* 和弦键码，modifiers first */
} __attribute__((aligned(4))) kadv_shortcut_t;

typedef struct {
    rotkc_t target;
    uint8_t flags;
    uint8_t rsv[3];
} __attribute__((aligned(4))) kadv_replace_t;

typedef struct {
    uint8_t n;                          /* 本宏有效步骤数 1..16 */
    uint8_t flags;
    uint8_t rsv[2];
    kadv_step_t step[KBD_ADV_MACRO_STEP_MAX];
} __attribute__((aligned(4))) kadv_macro_t;

/* 高级键参数区，每个类型各自固定槽位；used_mask[ty] 的 bit(idx) 表示槽位已启用。 */
typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t combo_term_ms;
    uint16_t tap_hold_ms;
    uint16_t rsv0;
    uint16_t used_mask[ADV_MAX];
    uint8_t  name[16];
    uint8_t  rsv[12];

    kadv_combo_t    combo[KBD_ADV_COMBO_MAX];
    kadv_shortcut_t shortcut[KBD_ADV_SHORTCUT_MAX];
    kadv_replace_t  replace[KBD_ADV_REPLACE_MAX];
    kadv_macro_t    macro[KBD_ADV_MACRO_MAX];
    kadv_mt_t       mt[KBD_ADV_MT_MAX];
    kadv_tgl_t      tgl[KBD_ADV_TGL_MAX];
    kadv_socd_t     socd[KBD_ADV_SOCD_MAX];
    kadv_rs_t       rs[KBD_ADV_RS_MAX];
    kadv_mpt_t      mpt[KBD_ADV_MPT_MAX];
    kadv_end_t      end[KBD_ADV_END_MAX];
    kadv_dks_t      dks[KBD_ADV_DKS_MAX];
} __attribute__((aligned(4))) oba_t;

_Static_assert(sizeof(kadv_step_t) == 8U, "kadv_step_t must be 8 bytes");
_Static_assert(sizeof(kadv_mt_t) == 12U, "kadv_mt_t must be 12 bytes");
_Static_assert(sizeof(kadv_tgl_t) == 8U, "kadv_tgl_t must be 8 bytes");
_Static_assert(sizeof(kadv_mpt_t) == 20U, "kadv_mpt_t must be 20 bytes");
_Static_assert(sizeof(kadv_end_t) == 8U, "kadv_end_t must be 8 bytes");
_Static_assert(sizeof(kadv_dks_t) == 48U, "kadv_dks_t must be 48 bytes");
_Static_assert(sizeof(kadv_socd_t) == 12U, "kadv_socd_t must be 12 bytes");
_Static_assert(sizeof(kadv_rs_t) == 12U, "kadv_rs_t must be 12 bytes");
_Static_assert(sizeof(kadv_combo_t) == 28U, "kadv_combo_t must be 28 bytes");
_Static_assert(sizeof(kadv_shortcut_t) == 20U, "kadv_shortcut_t must be 20 bytes");
_Static_assert(sizeof(kadv_replace_t) == 8U, "kadv_replace_t must be 8 bytes");
_Static_assert(sizeof(kadv_macro_t) == 132U, "kadv_macro_t must be 132 bytes");
_Static_assert((sizeof(oba_t) & 3U) == 0U, "oba_t must be 4-byte aligned");
_Static_assert(sizeof(oba_t) <= 12288U, "oba_t must fit OBA flash area");

extern oba_t g_oba;

/* core / CC interface */
rotsta_t oba_db_register(void);
rotsta_t keyadv_init(void);

bool keyadv_table_valid(void);
void keyadv_load_defaults(void);

bool keyadv_key_owns(uint8_t ki);
bool keyadv_post_press(uint8_t ki, const rotkc_t *pkc, uint8_t flags);
bool keyadv_post_release(uint8_t ki, const rotkc_t *pkc, uint8_t flags);

uint8_t keyadv_panic(void);

void keyadv_cfg_begin(void);
void keyadv_cfg_end(void);
void keyadv_reload(void);
void keyadv_reset_request(void);

/* 类型槽位上限，0 表示类型无效；供协议/校验层使用。 */
uint8_t keyadv_slot_max(uint8_t ty);
bool keyadv_slot_used(uint8_t ty, uint8_t idx);

#endif /* KEY_ADVANCED_H */
