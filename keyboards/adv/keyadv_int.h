/**
 * @Brief:  key advanced internal interface.
 * @Note:   Shared by keyadv.c and the per-feature state machines.
 */
#ifndef KEY_ADV_INT_H
#define KEY_ADV_INT_H

#include "keyadv.h"
#include "kbd_config.h"
#include "keycode.h"
#include "keyadv_out.h"

#include "FreeRTOS.h"
#include "task.h"

/* adv 事件：core -> adv 线程，按物理键描述一次按下/抬起。 */
#define ADV_EVT_DOWN (0U)
#define ADV_EVT_UP   (1U)

typedef struct {
    uint32_t code;      /* 按下时映射到的原始键码（keysnap 快照） */
    uint32_t phc;       /* 按下/抬起时的保持帧数（8kHz 帧） */
    uint8_t  ki;        /* 物理键索引 */
    uint8_t  act;       /* ADV_EVT_DOWN/UP */
    uint8_t  flags;     /* ADV_EVT_F_* */
    uint8_t  epoch;     /* panic 版本；过期事件在 adv 侧丢弃 */
} __attribute__((aligned(4))) adv_evt_t;

_Static_assert(sizeof(adv_evt_t) == 12U, "adv_evt_t must be 12 bytes");

#define ADV_STY_NONE (0xFFU)

/* adv running status */
typedef struct {
    uint8_t  state;
    uint8_t  down;
    uint16_t rsv;
    uint32_t tap_up_tick;
    uint32_t code;
} keyadv_sta_combo_t;

typedef struct {
    uint8_t  idx;
    uint8_t  flags;
    uint16_t term_frames;
    uint32_t start_phc;
    rotkc_t  code;       /* a snapshot of tap/hold has been output */
    rotkc_t  tap_code;
    rotkc_t  hold_code;
} keyadv_sta_mt_t;

typedef struct {
    uint8_t  idx;
    uint8_t  latched;
    uint16_t term_frames;
    uint32_t start_phc;
    rotkc_t  code;
    rotkc_t  tap_code;
} keyadv_sta_tgl_t;

typedef struct {
    uint8_t  idx;
    uint8_t  mask;
    uint16_t rsv;
    uint16_t depth[KBD_ADV_MPT_LEVELS];
    rotkc_t  code[KBD_ADV_MPT_LEVELS];
} keyadv_sta_mpt_t;

typedef struct {
    uint8_t  idx;
    uint8_t  rsv[3];
    rotkc_t  code;
    rotkc_t  release_code;
} keyadv_sta_end_t;

typedef struct {
    uint8_t  active;      /* 一次按压周期进行中（阶段0..3） */
    uint8_t  bottom;      /* 已触底（阶段1进行中，等待抬起触发阶段2） */
    uint8_t  down_mask;   /* 本键各行输出当前是否按住（按下/抬起去重与兜底释放） */
    uint8_t  rsv;
    uint16_t top_depth;
    uint16_t bot_depth;
    rotkc_t  key_code[KBD_ADV_DKS_KEY_MAX];
    kadv_dks_evt_t key_event[KBD_ADV_DKS_KEY_MAX];
} keyadv_sta_dks_t;

typedef struct {
    uint8_t  idx;
    uint8_t  side;
    uint8_t  active;
    uint8_t  rsv;
} keyadv_sta_socd_t, keyadv_sta_rs_t;

typedef struct {
    uint8_t  active;
    uint8_t  n;
    uint8_t  idx;
    uint8_t  rsv;
    rotkc_t  down[ADV_CHORD_MAX];
} keyadv_sta_shortcut_t;

typedef struct {
    uint8_t  active;
    uint8_t  idx;
    uint8_t  rsv[2];
    rotkc_t  target;
} keyadv_sta_replace_t;

typedef struct {
    uint8_t  active;
    uint8_t  idx;
    uint8_t  rsv[2];
} keyadv_sta_macro_t;

/* 逐物理键运行状态：一个物理键同一时刻只属于一个高级键功能。 */
typedef struct {
    uint8_t  sty;       /* 当前归属的 ADV_*，ADV_STY_NONE 表示空闲 */
    uint8_t  phase;     /* 由各 feature 解释 */
    uint8_t  rsv[2];
    uint32_t deadline;  /* 定时器截止 tick（ms），0 表示无定时器 */
    union {
        keyadv_sta_mt_t mt;
        keyadv_sta_tgl_t tgl;
        keyadv_sta_mpt_t mpt;
        keyadv_sta_end_t end;
        keyadv_sta_dks_t dks;
        keyadv_sta_socd_t socd;
        keyadv_sta_rs_t rs;
        keyadv_sta_combo_t combo;
        keyadv_sta_shortcut_t shortcut;
        keyadv_sta_replace_t replace;
        keyadv_sta_macro_t macro;
    } u;
} keyadv_sta_t;

extern keyadv_sta_t keyadv_sta[KBD_KEY_MAX];

/* ---- parameter table (keyadv_tab.c, no FreeRTOS dependency) ---- */
bool keyadv_slot_read(uint8_t ty, uint8_t idx, void *out);
void keyadv_owns_build(void);
void keyadv_owns_clear(void);
bool keyadv_cfg_active(void);
bool keyadv_need_ctx(void);
/* 按下时 core 抑制的键归属哪个 ADV_*；0xFF 表示当前没有归属。 */
uint8_t keyadv_key_owner(uint8_t ki);

static inline uint16_t adv_combo_term_ms(void)
{
    const oba_t *p_oba = &g_oba;
    uint16_t term = p_oba->combo_term_ms;

    return (term != 0U) ? term : (uint16_t)ADV_COMBO_TERM_MS;
}

static inline uint16_t adv_tap_hold_ms(void)
{
    const oba_t *p_oba = &g_oba;
    uint16_t hold = p_oba->tap_hold_ms;

    return (hold != 0U) ? hold : (uint16_t)ADV_TAP_HOLD_MS;
}

/* 帧数换算成 tick，仅用于 adv 线程的睡眠超时；判定仍以 phc 为准。 */
uint32_t adv_term_frames(uint16_t term_ms);
uint32_t adv_frames_to_ticks(uint32_t frames);
bool adv_key_still_down(uint8_t ki);

/* ---- demo 风格逐键状态机 ---- */
void adv_mt_event(keyadv_sta_t *p_st, uint8_t ki, const rotkc_t *p_kc, bool pressed, uint32_t phc, uint32_t now);
void adv_mt_timeout(keyadv_sta_t *p_st, uint8_t ki, uint32_t now);
void adv_mt_clear(keyadv_sta_t *p_st, uint8_t ki);

void adv_tgl_event(keyadv_sta_t *p_st, uint8_t ki, const rotkc_t *p_kc, bool pressed, uint32_t phc, uint32_t now);
void adv_tgl_timeout(keyadv_sta_t *p_st, uint8_t ki, uint32_t now);
void adv_tgl_clear(keyadv_sta_t *p_st, uint8_t ki);

void adv_mpt_event(keyadv_sta_t *p_st, uint8_t ki, const rotkc_t *p_kc, bool pressed, uint32_t phc, uint32_t now);
void adv_mpt_timeout(keyadv_sta_t *p_st, uint8_t ki, uint32_t now);
void adv_mpt_clear(keyadv_sta_t *p_st, uint8_t ki);

void adv_end_event(keyadv_sta_t *p_st, uint8_t ki, const rotkc_t *p_kc, bool pressed, uint32_t phc, uint32_t now);
void adv_end_timeout(keyadv_sta_t *p_st, uint8_t ki, uint32_t now);
void adv_end_clear(keyadv_sta_t *p_st, uint8_t ki);

void adv_dks_event(keyadv_sta_t *p_st, uint8_t ki, const rotkc_t *p_kc, bool pressed, uint32_t phc, uint32_t now);
void adv_dks_timeout(keyadv_sta_t *p_st, uint8_t ki, uint32_t now);
void adv_dks_clear(keyadv_sta_t *p_st, uint8_t ki);
bool adv_dks_tick(uint32_t now, uint32_t *next);
bool adv_dks_busy(void);
void adv_dks_reset(void);

void adv_socd_event(keyadv_sta_t *p_st, uint8_t ki, const rotkc_t *p_kc, bool pressed, uint32_t phc, uint32_t now);
void adv_socd_timeout(keyadv_sta_t *p_st, uint8_t ki, uint32_t now);
void adv_socd_clear(keyadv_sta_t *p_st, uint8_t ki);
void adv_socd_reset(void);

void adv_rs_event(keyadv_sta_t *p_st, uint8_t ki, const rotkc_t *p_kc, bool pressed, uint32_t phc, uint32_t now);
void adv_rs_timeout(keyadv_sta_t *p_st, uint8_t ki, uint32_t now);
void adv_rs_clear(keyadv_sta_t *p_st, uint8_t ki);
void adv_rs_reset(void);

/* ---- 原有功能：适配新存储与直接输出 ---- */
bool adv_combo_on_press(uint8_t ki, const rotkc_t *pkc, uint8_t flags, uint32_t now);
void adv_combo_on_release(uint8_t ki, uint32_t now);
void adv_combo_flush(uint32_t now);
bool adv_combo_tick(uint32_t now, uint32_t *next);
bool adv_combo_busy(void);
bool adv_combo_need_ctx(void);
void adv_combo_cancel_key(keyadv_sta_t *p_st, uint8_t ki);
void adv_combo_reset(void);

bool adv_shortcut_on_press(uint8_t ki, const rotkc_t *pkc, uint32_t now);
void adv_shortcut_on_release(uint8_t ki, uint32_t now);
void adv_shortcut_clear(keyadv_sta_t *p_st, uint8_t ki);
void adv_shortcut_reset(void);

bool adv_replace_on_press(uint8_t ki, const rotkc_t *pkc, uint32_t now);
void adv_replace_on_release(uint8_t ki, uint32_t now);
void adv_replace_clear(keyadv_sta_t *p_st, uint8_t ki);
void adv_replace_reset(void);

bool adv_macro_on_press(uint8_t ki, const rotkc_t *pkc, uint32_t now);
void adv_macro_on_release(uint8_t ki, uint32_t now);
bool adv_macro_tick(uint32_t now, uint32_t *next);
bool adv_macro_busy(void);
void adv_macro_clear(void);
void adv_macro_reset(void);

extern volatile uint8_t g_adv_epoch;
extern volatile uint32_t g_oba_cfg_gen;

#endif /* KEY_ADV_INT_H */
