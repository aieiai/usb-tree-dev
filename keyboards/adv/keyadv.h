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

typedef enum {
    ADV_STEP_TAP = 0,
    ADV_STEP_DOWN,
    ADV_STEP_UP,
} adv_step_op;

typedef struct {
    uint16_t delay_ms;
    uint8_t  op;
    uint8_t  rsv;
    rotkc_t  code;
} __attribute__((aligned(4))) kadv_step_t;

typedef struct {
    uint8_t  ty;
    uint8_t  flags;
    uint16_t term_ms;
    union {
        struct {
            uint8_t  n;
            uint8_t  keys[ADV_COMBO_KEY_MAX];
            uint8_t  out_n;
            rotkc_t  out[ADV_CHORD_MAX];
        } combo;
        struct {
            uint8_t  n;
            rotkc_t  key[ADV_CHORD_MAX];
        } chord;
        struct {
            rotkc_t target;
        } replace;
        struct {
            uint16_t off;
            uint16_t n;
        } macro;
        struct {
            rotkc_t tap;
            rotkc_t hold;
        } mt;
        struct {
            rotkc_t code;
        } tgl;
    } u;
} __attribute__((aligned(4))) kadv_def_t;

typedef struct {
    uint32_t magic;
    uint32_t crc32;
    uint16_t version;
    uint8_t  def_cnt;
    uint16_t step_cnt;
    uint8_t  name[32];
    uint32_t feature_mask;
    uint16_t combo_term_ms;
    uint16_t tap_hold_ms;
    uint8_t  rsv[12];
    kadv_def_t  def[ADV_DEF_MAX];
    kadv_step_t step[ADV_MACRO_STEP_MAX];
} __attribute__((aligned(4))) oba_t;

_Static_assert(sizeof(kadv_step_t) == 8U, "kadv_step_t must be 8 bytes");
_Static_assert(sizeof(kadv_def_t) == 28U, "kadv_def_t must be 28 bytes");
_Static_assert((sizeof(oba_t) & 3U) == 0U, "oba_t must be 4-byte aligned");
_Static_assert(sizeof(oba_t) <= 4096U, "oba_t must fit one flash sector");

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
