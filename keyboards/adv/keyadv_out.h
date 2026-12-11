/**
 * @Brief:  高级键输出应用层。
 * @Note:   只在 core 上下文运行（由 keyadv_apply_actions 调用）。本层负责：
 *          - 维护 adv 输出来源账本，panic 时只释放 adv 自己贡献的输出；
 *          - KBD 输出走 keyref + keyrpt，CSM/SYS 走 keyrpt；
 *          - 不直接操作报告结构体，也不从 adv 线程调用。
 */
#ifndef KEY_ADV_OUT_H
#define KEY_ADV_OUT_H

#include <stdbool.h>
#include <stdint.h>

#include "keyadv.h"

/**
 * @Brief:  应用一次 adv 按下输出。
 * @param:  pkc   要输出的键码
 * @param:  dirty 可选，返回需要刷新哪些报告（ADV_DIRTY_*）
 * @return: true 表示来源账本记录成功；false 表示账本满，调用方置 fault
 */
bool adv_out_down(const rotkc_t *pkc, uint8_t *dirty);

/**
 * @Brief:  应用一次 adv 抬起输出。
 * @return: true 表示账本中有对应来源；false 表示没有（重复 up/epoch 过期）
 */
bool adv_out_up(const rotkc_t *pkc, uint8_t *dirty);

/**
 * @Brief:  释放 adv 账本中的全部输出。
 * @Note:   只按 adv 自己的来源计数释放，绝不调用 keyref_clr()，
 *          否则会把普通键的引用一起清掉。
 * @return: 需要刷新的报告位（ADV_DIRTY_*）
 */
uint8_t adv_out_panic(void);

/* 初始化/重新初始化账本；只允许在 core 初始化阶段调用。 */
void adv_out_reset(void);

#endif /* KEY_ADV_OUT_H */
