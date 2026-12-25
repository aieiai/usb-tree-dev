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
#define OBA_VER   6U /* 格式版本：0x1000 字节共享记录区 + 各类型自带时间参数 */

/* 所有高级键共享 OBA 数据区，没有按类型/槽位数的固定上限；映射键的 adv.co 是槽位下标。 */
#define ADV_OBA_SIZE            (0x1000U)
#define ADV_IDX_MAX             (0x7FFFU)
#define OBA_HDR_SIZ             (32U)
#define OBA_DATA_MAX            (ADV_OBA_SIZE - OBA_HDR_SIZ)
#define ADV_STY_NONE            (0xFFU)

#define ADV_COMBO_KEY_MAX   (4U)
#define ADV_CHORD_MAX       (4U)
#define KBD_ADV_MPT_LEVELS  (3U)
#define KBD_ADV_DKS_KEY_MAX (8U)
/* 每个宏槽位独立保存的步骤数上限（步骤存于独立宏数据区）。 */
#define KBD_ADV_MACRO_STEP_MAX (100U)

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
    rotkc_t  code;
    uint16_t delay;
    uint8_t  op; /* adv_step_op */
    uint8_t  rsv;
} __attribute__((aligned(4))) kadv_step_t;

/* ---- 各类型参数区，统一存放在 g_oba 的槽位池中 ---- */
typedef struct {
    rotkc_t  tap_code;
    rotkc_t  hold_code;
    uint16_t tap_ms;
    uint16_t tap_hold_ms;   /* TAP 输出释放前的最小保持时间，0 用默认值 */
    uint8_t  flags;
    uint8_t  rsv[3];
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
    rotkc_t  code;
    rotkc_t  release_code;
    uint16_t tap_hold_ms;   /* 附加键输出后的保持时间，0 用默认值 */
    uint16_t rsv;
} __attribute__((aligned(4))) kadv_end_t;

/*
 * DKS 键码事件：buffer 为原始 8 bit 事件掩码，bit 为按位定义，调试时可直接展开查看。
 * bit(2*a)=阶段 a 按下(U2D)，bit(2*a+1)=阶段 a 抬起(D2U)：
 *   阶段0 按下初段、阶段1 按下触底、阶段2 抬起初段、阶段3 完全释放。
 */
typedef union {
    uint8_t buffer;
    struct {
        uint8_t evtd0:1; uint8_t evtu0:1;
        uint8_t evtd1:1; uint8_t evtu1:1;
        uint8_t evtd2:1; uint8_t evtu2:1;
        uint8_t evtd3:1; uint8_t evtu3:1;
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
    uint8_t rsv;
    uint16_t term_ms;                   /* 判定窗口，0 用默认值 */
    uint16_t tap_hold_ms;               /* chord 最短保持/回退 tap 保持，0 用默认值 */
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

/* 宏描述符：步骤数据独立存放在宏数据区，这里只记录记录 id、步数与 flags。 */
typedef struct {
    uint16_t id;                        /* 宏数据区记录 id（等于槽位下标） */
    uint16_t tap_hold_ms;               /* 步骤最小间隔/TAP 保持时间，0 用默认值 */
    uint8_t  n;                         /* 本宏有效步骤数 1..100 */
    uint8_t  flags;
    uint8_t  rsv[2];
} __attribute__((aligned(4))) kadv_macro_t;

/* 各类型参数区的负载联合：记录按类型只占实际载荷大小（最大 44 B）。 */
typedef union {
    kadv_combo_t    combo;
    kadv_shortcut_t shortcut;
    kadv_replace_t  replace;
    kadv_macro_t    macro;
    kadv_mt_t       mt;
    kadv_tgl_t      tgl;
    kadv_socd_t     socd;
    kadv_rs_t       rs;
    kadv_mpt_t      mpt;
    kadv_end_t      end;
    kadv_dks_t      dks;
} kadv_payload_t;

/* 共享记录头：紧跟 len 字节的 kadv_payload_t 载荷；记录总长 8 + len 均为 4 的倍数。 */
typedef struct {
    uint8_t  sty;
    uint8_t  rsv;
    uint16_t idx;
    uint16_t len;
    uint16_t rsv2;
} __attribute__((aligned(4))) kadv_rec_t;

/* 高级键参数区：32B 头部 + 变长记录区，总容量固定 0x1000 字节。 */
typedef struct {
    uint32_t magic;
    uint8_t  name[16];
    uint16_t version;
    uint16_t rsv0;
    uint16_t used;
    uint16_t rsv1;
    uint8_t  rsv[4];

    uint8_t  data[OBA_DATA_MAX];
} __attribute__((aligned(4))) oba_t;

_Static_assert(sizeof(kadv_step_t) == 8U, "kadv_step_t must be 8 bytes");
_Static_assert(sizeof(kadv_mt_t) == 16U, "kadv_mt_t must be 16 bytes");
_Static_assert(sizeof(kadv_tgl_t) == 8U, "kadv_tgl_t must be 8 bytes");
_Static_assert(sizeof(kadv_mpt_t) == 20U, "kadv_mpt_t must be 20 bytes");
_Static_assert(sizeof(kadv_end_t) == 12U, "kadv_end_t must be 12 bytes");
_Static_assert(sizeof(kadv_dks_t) == 44U, "kadv_dks_t must be 44 bytes");
_Static_assert(sizeof(kadv_socd_t) == 12U, "kadv_socd_t must be 12 bytes");
_Static_assert(sizeof(kadv_rs_t) == 12U, "kadv_rs_t must be 12 bytes");
_Static_assert(sizeof(kadv_combo_t) == 28U, "kadv_combo_t must be 28 bytes");
_Static_assert(sizeof(kadv_shortcut_t) == 20U, "kadv_shortcut_t must be 20 bytes");
_Static_assert(sizeof(kadv_replace_t) == 8U, "kadv_replace_t must be 8 bytes");
_Static_assert(sizeof(kadv_macro_t) == 8U, "kadv_macro_t must be 8 bytes");
_Static_assert(sizeof(kadv_rec_t) == 8U, "kadv_rec_t must be 8 bytes");
_Static_assert(offsetof(oba_t, data) == OBA_HDR_SIZ, "oba_t header size changed");
_Static_assert(sizeof(oba_t) == ADV_OBA_SIZE, "oba_t must occupy 0x1000 bytes");
_Static_assert((sizeof(oba_t) & 3U) == 0U, "oba_t must be 4-byte aligned");

extern oba_t g_oba;

/* core / CC interface */
rotsta_t oba_db_register(void);
rotsta_t keyadv_init(void);

bool keyadv_table_valid(void);
/* 头部可修复时移除无效/重复记录并压缩记录区；返回 false 表示只能回默认值。 */
bool keyadv_table_repair(bool *p_changed);
void keyadv_load_defaults(void);

/* 共享记录区访问：配置线程在 keyadv_cfg_begin/end 内使用；热点路径用 keyadv_slot_read。 */
kadv_payload_t *keyadv_item_find(uint8_t ty, uint16_t idx);
kadv_payload_t *keyadv_item_ensure(uint8_t ty, uint16_t idx);
bool keyadv_item_remove(uint8_t ty, uint16_t idx);
void keyadv_item_remove_type(uint8_t ty);

/* 宏步骤独立数据区（DB_ITEM_OBMA）：按宏槽位下标存取最多 100 步步骤。 */
rotsta_t keyadv_macro_db_register(void);
void keyadv_macro_store_reset(void);
bool keyadv_macro_steps_read(uint16_t id, uint16_t start, kadv_step_t *out, uint16_t cnt);
bool keyadv_macro_steps_patch(uint16_t id, uint16_t start, const kadv_step_t *steps, uint16_t cnt);
bool keyadv_macro_store_remove(uint16_t id);
/* 删除高级键共享区中已不存在的宏步骤记录；返回是否发生删除。 */
bool keyadv_macro_store_prune(void);

bool keyadv_key_owns(uint8_t ki);
bool keyadv_post_press(uint8_t ki, const rotkc_t *pkc, uint8_t flags);
bool keyadv_post_release(uint8_t ki, const rotkc_t *pkc, uint8_t flags);

uint8_t keyadv_panic(void);

void keyadv_cfg_begin(void);
void keyadv_cfg_end(void);
void keyadv_reload(void);
void keyadv_reset_request(void);

bool keyadv_slot_used(uint8_t ty, uint16_t idx);
bool keyadv_slot_read(uint8_t ty, uint16_t idx, void *out);
bool keyadv_combo_owner(uint8_t ki, uint16_t *p_idx);
/*
 * 运行时枚举某类型的定义（按记录区顺序）：cursor 初次置 0，每次返回一个定义并推进；
 * 返回 false 表示结束。p_idx 可为 NULL。
 */
bool keyadv_slot_iter(uint8_t ty, uint16_t *cursor, uint16_t *p_idx, void *out);
/* 协议枚举：返回 idx >= start 中最小的定义；没有则返回 false。 */
bool keyadv_slot_next_ge(uint8_t ty, uint16_t start, uint16_t *p_idx, void *out);
void keyadv_slot_counts(uint16_t counts[ADV_MAX]);
uint16_t keyadv_used_bytes(void);
uint16_t keyadv_total_bytes(void);

#endif /* KEY_ADVANCED_H */
