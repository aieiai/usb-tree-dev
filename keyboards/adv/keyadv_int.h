/**
 * @Brief:  key advanced internal interface.
 * @Note:   Shared by keyadv.c and the per-feature state machines.
 */

#ifndef KEY_ADV_INT_H
#define KEY_ADV_INT_H

#include "keyadv.h"

/* 高级键线程输出动作：由 core 线程在 keyadv_apply_actions() 中应用 */
void keyadv_action_down(const rotkc_t *pkc);
void keyadv_action_up(const rotkc_t *pkc);

const kadv_def_t *keyadv_def_get(uint8_t slot);

/* 高级键线程循环体，wait_ticks 为等待事件的 tick 数（1 tick = 1ms） */
void keyadv_worker_step(uint32_t wait_ticks);

/* MT 双效点击 */
void keyadv_mt_press(uint8_t ki, const kadv_def_t *p_def, uint32_t now);
void keyadv_mt_release(uint8_t ki, uint32_t now);
void keyadv_mt_process(uint32_t now);
void keyadv_mt_clear(void);

/* TGL 切换开关 */
void keyadv_tgl_press(uint8_t ki, uint8_t slot, const kadv_def_t *p_def, uint32_t now);
void keyadv_tgl_release(uint8_t ki, uint32_t now);
void keyadv_tgl_clear(void);

/* SOCD 瞬时释放 */
void keyadv_socd_reload(void);
bool keyadv_socd_handle_press(uint8_t ki, const rotkc_t *pkc);
bool keyadv_socd_handle_release(uint8_t ki);
void keyadv_socd_clear(void);

#endif /* KEY_ADV_INT_H */
