#ifndef RGB_EFFECT_H
#define RGB_EFFECT_H

#include <stdint.h>
#include <stdbool.h>

#include "rotsta.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t r;
    uint8_t g;
    uint8_t b;
} rgb_color_t;

typedef enum {
    RGB_EFFECT_SOLID           = 0,  /* 单色常亮 */
    RGB_EFFECT_BREATHING       = 1,  /* 呼吸灯 */
    RGB_EFFECT_RAINBOW         = 2,  /* 彩虹流光 */
    RGB_EFFECT_COLOR_WIPE      = 3,  /* 色彩扫描 */
    RGB_EFFECT_KNIGHT_RIDER    = 4,  /* 跑马灯 */
    RGB_EFFECT_STARLIGHT       = 5,  /* 星光闪烁 */
    RGB_EFFECT_DIGITAL_RAIN    = 6,  /* 数字雨 */
    RGB_EFFECT_REACTIVE_SIMPLE = 7,  /* 按键点亮，抬起渐灭 */
    RGB_EFFECT_REACTIVE_RIPPLE = 8,  /* 按键涟漪扩散 */
    RGB_EFFECT_REACTIVE_SPLASH = 9,  /* 按键溅射光斑 */
    RGB_EFFECT_REACTIVE_CROSS  = 10, /* 按键十字联动 */
    RGB_EFFECT_COUNT,
} rgb_effect_id_t;

/* 上电默认灯效，可在编译配置里覆盖 */
#ifndef RGB_EFFECT_DEFAULT_MODE
#define RGB_EFFECT_DEFAULT_MODE RGB_EFFECT_REACTIVE_SPLASH
#endif

/* 默认亮度：80 颗灯珠全白 255 会接近 5A，默认值兼顾可见性与 USB 供电 */
#ifndef RGB_EFFECT_DEFAULT_BRIGHTNESS
#define RGB_EFFECT_DEFAULT_BRIGHTNESS (16U)
#endif

rotsta_t rgb_effect_init(void);

void rgb_effect_set_mode(rgb_effect_id_t mode);
rgb_effect_id_t rgb_effect_get_mode(void);
void rgb_effect_next_mode(void);
const char *rgb_effect_name(rgb_effect_id_t mode);

void rgb_effect_set_brightness(uint8_t level);
uint8_t rgb_effect_get_brightness(void);
void rgb_effect_set_color(rgb_color_t color);
rgb_color_t rgb_effect_get_color(void);

/* 物理按键按下/抬起事件，由按键扫描线程调用，只记录状态，渲染由灯效线程完成 */
void rgb_effect_key_event(uint8_t ki, bool pressed);

#ifdef __cplusplus
}
#endif

#endif /* RGB_EFFECT_H */
