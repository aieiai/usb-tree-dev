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

#define MAGIC_OBA 0x41424F5FU /* "_OBA" */
#define OBA_VER   2U          /* 旧版只有头部，版本不符时回默认值 */

/* advanced slot capacity: adv.co is 8 bit, 64 slots is enough. */
#define ADV_DEF_MAX         (64U)
#define ADV_COMBO_KEY_MAX   (4U)
#define ADV_CHORD_MAX       (4U)
#define ADV_MACRO_STEP_MAX  (256U)
#define ADV_TAP_HOLD_MS     (10U)
#define ADV_COMBO_TERM_MS   (30U)
#define ADV_MT_TERM_MS      (200U)
#define ADV_TGL_TERM_MS     (200U)

/* keyadv_apply_actions() / keyadv_panic() dirty mask. */
#define ADV_DIRTY_KBD (1U << 0)
#define ADV_DIRTY_CSM (1U << 1)
#define ADV_DIRTY_SYS (1U << 2)

/* keyadv_post_press()/release() event flags. */
#define ADV_EVT_F_ADV      (1U << 0) /* mapping is KCT_ADV */
#define ADV_EVT_F_WITHHELD (1U << 1) /* core suppressed output, adv owns it */

/* def.flags, interpreted per type. */
#define ADV_COMBO_F_ONESHOT       (1U << 0)
#define ADV_MT_F_PERMISSIVE_HOLD  (1U << 0)
#define ADV_MACRO_F_STOP_ON_RELEASE (1U << 0)

/* ADV_SOCD / ADV_RS 的双键判定模式，顺序与上位机选项一致。 */
#define ADV_SOCD_MD_LAST    (0U) /* 后输入优先 */
#define ADV_SOCD_MD_K1      (1U) /* keys[0] 绝对优先 */
#define ADV_SOCD_MD_K2      (2U) /* keys[1] 绝对优先 */
#define ADV_SOCD_MD_NEUTRAL (3U) /* 中立：两键同按时都不输出 */
#define ADV_SOCD_MD_MAX     (4U)
#define ADV_RS_MD_MAX       ADV_SOCD_MD_MAX

typedef enum {
    ADV_STEP_TAP = 0,
    ADV_STEP_DOWN,
    ADV_STEP_UP,
} adv_step_op;

typedef struct {
    uint16_t delay_ms;  /* 相对上一步的等待时间 */
    uint8_t  op;        /* ADV_STEP_TAP/DOWN/UP */
    uint8_t  rsv;
    rotkc_t  code;      /* 输出的键码；0 表示纯延时 */
} __attribute__((aligned(4))) kadv_step_t;

/* 一个高级键定义；联合体按 ty 解释。 */
typedef struct {
    uint8_t  ty;        /* ADV_COMBO/... */
    uint8_t  flags;     /* 按 ty 解释的 ADV_*_F_* */
    uint16_t term_ms;   /* 0 表示用全局默认 */
    union {
        struct {
            uint8_t  n;                         /* 物理键数量 2..4 */
            uint8_t  keys[ADV_COMBO_KEY_MAX];   /* 物理键索引 */
            uint8_t  out_n;                     /* chord 输出数量 */
            rotkc_t  out[ADV_CHORD_MAX];        /* 组合键输出 */
        } combo;
        struct {
            uint8_t  n;                         /* 和弦键数量 */
            rotkc_t  key[ADV_CHORD_MAX];        /* 和弦键码，modifiers first */
        } chord;
        struct {
            rotkc_t target;                     /* 替换目标 */
        } replace;
        struct {
            uint16_t off;                       /* 步骤池起始 */
            uint16_t n;                         /* 步骤数量 */
        } macro;
        struct {
            rotkc_t tap;    /* 点按输出 */
            rotkc_t hold;   /* 按住输出 */
        } mt;
        struct {
            rotkc_t code;   /* 切换输出 */
        } tgl;
        struct {
            uint8_t n;              /* 固定为 2 */
            uint8_t keys[2];        /* 两个物理键索引 */
            uint8_t md;             /* ADV_SOCD_MD_* */
            uint8_t rsv[3];
        } socd;
        struct {
            uint8_t n;              /* 固定为 2 */
            uint8_t keys[2];        /* 两个物理键索引 */
            uint8_t md;             /* 深度相同时的判定模式 ADV_SOCD_MD_* */
            uint8_t rsv[3];
        } rs;
    } u;
} __attribute__((aligned(4))) kadv_def_t;

/* 高级键参数区，独占一个 flash sector。 */
typedef struct {
    uint32_t magic;
    uint32_t crc32;
    uint16_t version;       /* OBA_VER */
    uint8_t  def_cnt;       /* 有效定义数，0..ADV_DEF_MAX */
    uint16_t step_cnt;      /* 有效宏步骤数 */
    uint8_t  name[32];
    uint32_t feature_mask;  /* 启用的 ADV_* 位 */
    uint16_t combo_term_ms; /* 0 -> 默认 */
    uint16_t tap_hold_ms;   /* 0 -> 默认 */
    uint8_t  rsv[12];
    kadv_def_t  def[ADV_DEF_MAX];
    kadv_step_t step[ADV_MACRO_STEP_MAX];
} __attribute__((aligned(4))) oba_t;

_Static_assert(sizeof(kadv_step_t) == 8U, "kadv_step_t must be 8 bytes");
_Static_assert(sizeof(kadv_def_t) == 28U, "kadv_def_t must be 28 bytes");
_Static_assert((sizeof(oba_t) & 3U) == 0U, "oba_t must be 4-byte aligned");
_Static_assert(sizeof(oba_t) <= 4096U, "oba_t must fit one flash sector");
/* 上线格式依赖 union 内偏移：n@4、keys@5、md@7。 */
_Static_assert(offsetof(kadv_def_t, u.socd.keys) == 5U, "socd wire layout");
_Static_assert(offsetof(kadv_def_t, u.socd.md) == 7U, "socd wire layout");
_Static_assert(offsetof(kadv_def_t, u.rs.keys) == 5U, "rs wire layout");
_Static_assert(offsetof(kadv_def_t, u.rs.md) == 7U, "rs wire layout");

extern oba_t g_oba;

/* core / CC interface */
rotsta_t oba_db_register(void);
rotsta_t keyadv_init(void);

bool keyadv_oba_valid(void);
void keyadv_oba_load_defaults(void);

bool keyadv_key_owns(uint8_t ki);
bool keyadv_post_press(uint8_t ki, const rotkc_t *pkc, uint8_t flags);
bool keyadv_post_release(uint8_t ki, const rotkc_t *pkc, uint8_t flags);

bool keyadv_actions_pending(void);
uint8_t keyadv_apply_actions(void);
uint8_t keyadv_panic(void);

void keyadv_cfg_begin(void);
void keyadv_cfg_end(void);
void keyadv_reload(void);
void keyadv_reset_request(void);

#endif /* KEY_ADVANCED_H */
