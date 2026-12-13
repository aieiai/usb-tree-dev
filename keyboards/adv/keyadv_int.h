/**
 * @Brief:  key advanced internal interface.
 * @Note:   Shared by keyadv.c, keyadv_tab.c and the per-feature state machines.
 */
#ifndef KEY_ADV_INT_H
#define KEY_ADV_INT_H

#include "keyadv.h"
#include "kbd_config.h"
#include "keyadv_key.h"

/* adv 事件：core -> adv 线程，按物理键描述一次按下/抬起。 */
#define ADV_EVT_DOWN (0U)
#define ADV_EVT_UP   (1U)

typedef struct {
    uint32_t code;      /* 按下时 keysnap 的原始键码 */
    uint8_t  ki;        /* 物理键索引 */
    uint8_t  act;       /* ADV_EVT_DOWN/UP */
    uint8_t  flags;     /* ADV_EVT_F_* */
    uint8_t  epoch;     /* panic 版本；过期事件在 adv 侧丢弃 */
} __attribute__((aligned(4))) adv_evt_t;

/* adv 动作：adv 线程 -> core，真正输出由 keyadv_out 在 core 上下文应用。 */
#define ADV_ACT_UP   (0U)
#define ADV_ACT_DOWN (1U)

typedef struct {
    uint32_t code;      /* 要输出的键码 */
    uint8_t  act;       /* ADV_ACT_DOWN/UP */
    uint8_t  epoch;     /* panic 版本；过期动作不应用 */
    uint16_t src;       /* ty << 8 | idx, debug only */
} __attribute__((aligned(4))) adv_act_t;

_Static_assert(sizeof(adv_evt_t) == 8U, "adv_evt_t must be 8 bytes");
_Static_assert(sizeof(adv_act_t) == 8U, "adv_act_t must be 8 bytes");

#define ADV_SRC(ty, idx) ((uint16_t)(((uint16_t)(ty) << 8) | (uint8_t)(idx)))

/* ---- parameter table (keyadv_tab.c, no FreeRTOS dependency) ---- */
bool keyadv_def_read(uint8_t idx, kadv_def_t *out);
bool keyadv_def_get(uint8_t idx, uint8_t ty, kadv_def_t *out);
bool keyadv_step_read(uint16_t idx, kadv_step_t *out);
void keyadv_owns_build(void);
void keyadv_owns_clear(void);
bool keyadv_cfg_active(void);
bool keyadv_need_ctx(void);
/* 按下时 core 抑制的键归属哪个 ADV_*；0xFF 表示当前没有归属。 */
uint8_t keyadv_key_owner(uint8_t ki);

static inline uint16_t adv_combo_term_ms(void)
{
    return (g_oba.combo_term_ms != 0U) ? g_oba.combo_term_ms : (uint16_t)ADV_COMBO_TERM_MS;
}

static inline uint16_t adv_tap_hold_ms(void)
{
    return (g_oba.tap_hold_ms != 0U) ? g_oba.tap_hold_ms : (uint16_t)ADV_TAP_HOLD_MS;
}

/* ---- actions (adv thread -> core) ---- */
bool adv_act_down(const rotkc_t *pkc, uint16_t src);
bool adv_act_up(const rotkc_t *pkc, uint16_t src);

/* ---- combo ---- */
bool adv_combo_on_press(uint8_t ki, const rotkc_t *pkc, uint8_t flags, uint32_t now);
void adv_combo_on_release(uint8_t ki, uint32_t now);
void adv_combo_flush(uint32_t now);
bool adv_combo_tick(uint32_t now, uint32_t *next);
bool adv_combo_busy(void);
bool adv_combo_need_ctx(void);
void adv_combo_cancel_key(uint8_t ki);
void adv_combo_reset(void);

/* ---- shortcut ---- */
bool adv_shortcut_on_press(uint8_t ki, uint8_t idx, uint32_t now);
void adv_shortcut_on_release(uint8_t ki, uint32_t now);
void adv_shortcut_reset(void);

/* ---- replace ---- */
bool adv_replace_on_press(uint8_t ki, uint8_t idx, uint32_t now);
void adv_replace_on_release(uint8_t ki, uint32_t now);
void adv_replace_reset(void);

/* ---- macro ---- */
bool adv_macro_on_press(uint8_t ki, uint8_t idx, uint32_t now);
void adv_macro_on_release(uint8_t ki, uint32_t now);
bool adv_macro_tick(uint32_t now, uint32_t *next);
bool adv_macro_busy(void);
void adv_macro_reset(void);

/* ---- mod-tap ---- */
bool adv_mt_on_press(uint8_t ki, uint8_t idx, uint32_t now);
void adv_mt_on_release(uint8_t ki, uint32_t now);
void adv_mt_on_other_key(uint8_t ki, const rotkc_t *pkc, uint32_t now);
bool adv_mt_tick(uint32_t now, uint32_t *next);
bool adv_mt_busy(void);
bool adv_mt_need_ctx(void);
void adv_mt_cancel_key(uint8_t ki);
void adv_mt_reset(void);

/* ---- toggle ---- */
bool adv_tgl_on_press(uint8_t ki, uint8_t idx, uint32_t now);
void adv_tgl_on_release(uint8_t ki, uint32_t now);
void adv_tgl_reset(void);

/* ---- SOCD（双键方向净化，按键序判定） ---- */
bool adv_socd_on_press(uint8_t ki, const rotkc_t *pkc, uint32_t now);
void adv_socd_on_release(uint8_t ki, uint32_t now);
void adv_socd_cancel_key(uint8_t ki);
void adv_socd_reset(void);

/* ---- RS（双键深度优先，深度相同时用 md 判定） ---- */
bool adv_rs_on_press(uint8_t ki, const rotkc_t *pkc, uint32_t now);
void adv_rs_on_release(uint8_t ki, uint32_t now);
bool adv_rs_tick(uint32_t now, uint32_t *next);
bool adv_rs_busy(void);
void adv_rs_cancel_key(uint8_t ki);
void adv_rs_reset(void);

extern volatile uint8_t g_adv_epoch;
extern volatile uint32_t g_oba_cfg_gen;

#endif /* KEY_ADV_INT_H */
