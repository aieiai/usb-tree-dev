/**
 * @Brief:  高级键直接输出层（参考 demo 的 key_out 思路）。
 * @Note:   adv 线程直接调用本层完成按键输出；本层用 FreeRTOS 临界区保护
 *          keyref/keyrpt/keymouse 的跨线程访问，并通过 dirty 标记通知 core 刷报告。
 *          core 只负责发事件和按帧刷新报告，不再消费 adv 动作队列。
 */
#ifndef KEY_ADV_OUT_H
#define KEY_ADV_OUT_H

#include <stdbool.h>
#include <stdint.h>

#include "keyadv.h"

/* 判断输出键码是否可被高级键输出（KBD/SYS/CSM/MS）。 */
bool adv_out_kc_valid(const rotkc_t *pkc);

/* 直接输出一次按下/抬起；内部维护 adv 来源账本，panic 时只撤销 adv 输出。 */
bool adv_out_down(const rotkc_t *pkc);
bool adv_out_up(const rotkc_t *pkc);

/* 与 demo 的 adv_vkey_apply 一致：输出后等待一帧周期，避免连续变化被主机合并。 */
void adv_vkey_apply(const rotkc_t *pkc, bool pressed);

/* 释放 adv 账本中的全部输出，返回需要刷新的报告位（ADV_DIRTY_*）。 */
uint8_t adv_out_panic(void);

/* 读取并清除 adv 输出产生的报告脏标记。 */
uint8_t adv_out_take_dirty(void);

/* 初始化/重新初始化账本；只允许在初始化阶段调用。 */
void adv_out_reset(void);

#endif /* KEY_ADV_OUT_H */
