#ifndef KEY_FILTER_H
#define KEY_FILTER_H

#include <stdint.h>
#include <stdbool.h>

/*
 * 按键信号滤波模块（每键 8kHz 更新）
 *
 * 算法: 3 点中值 + 残差自适应一阶低通
 *   - 中值抑制单点尖峰；
 *   - 残差越大 alpha 越大，静态 1/64 平滑，运动时完全跟随。
 *
 * 默认关闭（KEY_FILTER_DEFAULT_ENABLE = 0）:
 *   key_filter_process() 直接返回原始采样，不引入任何跟随延迟。
 *   需要验证滤波效果时，运行 key_filter_set_enable(true)。
 */

#ifndef KEY_FILTER_DEFAULT_ENABLE
#define KEY_FILTER_DEFAULT_ENABLE   (1)
#endif

/* 清零所有按键的滤波状态（不影响使能开关） */
void key_filter_reset(void);

/* 运行时开关；关闭->开启时会自动清零历史状态 */
void key_filter_set_enable(bool enable);
bool key_filter_get_enable(void);

/* 输入/输出均为 ADC counts；关闭时原样返回 x */
uint16_t key_filter_process(uint8_t ki, uint16_t x);

#endif /* KEY_FILTER_H */
