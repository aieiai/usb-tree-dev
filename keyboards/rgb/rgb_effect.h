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
    RGB_EFFECT_SOLID             = 0,  /* 单色常亮 */
    RGB_EFFECT_BREATHING         = 1,  /* 呼吸灯 */
    RGB_EFFECT_RAINBOW           = 2,  /* 彩虹流光 */
    RGB_EFFECT_COLOR_WIPE        = 3,  /* 色彩扫描 */
    RGB_EFFECT_KNIGHT_RIDER      = 4,  /* 跑马灯 */
    RGB_EFFECT_STARLIGHT         = 5,  /* 星光闪烁 */
    RGB_EFFECT_DIGITAL_RAIN      = 6,  /* 数字雨 */
    RGB_EFFECT_REACTIVE_SIMPLE   = 7,  /* 按键点亮，抬起渐灭 */
    RGB_EFFECT_REACTIVE_RIPPLE   = 8,  /* 按键涟漪扩散 */
    RGB_EFFECT_REACTIVE_SPLASH   = 9,  /* 按键溅射光斑 */
    RGB_EFFECT_REACTIVE_CROSS    = 10, /* 按键十字联动 */
    RGB_EFFECT_RAINBOW_WAVE      = 11, /* 彩虹波浪 */
    RGB_EFFECT_RAINBOW_CHEVRON   = 12, /* 彩虹人字形流光 */
    RGB_EFFECT_BREATHING_RAINBOW = 13, /* 彩虹呼吸 */
    RGB_EFFECT_STATIC_GRADIENT   = 14, /* 静态彩虹渐变 */
    RGB_EFFECT_ALTERNATING       = 15, /* 交替闪烁 */
    RGB_EFFECT_TWINKLE           = 16, /* 星光闪烁（基色） */
    RGB_EFFECT_JELLYBEAN         = 17, /* 彩色糖豆 */
    RGB_EFFECT_CHRISTMAS         = 18, /* 圣诞红绿 */
    RGB_EFFECT_PIXEL_RAIN        = 19, /* 像素雨 */
    RGB_EFFECT_TYPING_HEATMAP    = 20, /* 打字热力图 */
    RGB_EFFECT_REACTIVE_WIDE     = 21, /* 按键大范围光斑 */
    RGB_EFFECT_RAINBOW_PINWHEEL  = 22, /* 彩虹风车 */
    RGB_EFFECT_RAINBOW_SPIRAL    = 23, /* 彩虹螺旋 */
    RGB_EFFECT_RAINBOW_CYCLE     = 24, /* 彩虹循环 */
    RGB_EFFECT_PIXEL_FRACTAL     = 25, /* 像素分形 */
    RGB_EFFECT_RGB_TEST          = 26, /* 三色测试 */
    RGB_EFFECT_DUAL_BEACON       = 27, /* 双信标 */
    RGB_EFFECT_COLOR_WIPE_BOUNCE = 28, /* 色彩扫描往复 */
    RGB_EFFECT_REACTIVE_NEXUS    = 29, /* 按键中心扩散 */
    RGB_EFFECT_ALPHAS_MODS       = 30, /* 字母区/修饰键双色 */
    RGB_EFFECT_GRADIENT_UP_DOWN  = 31, /* 上下静态渐变 */
    RGB_EFFECT_GRADIENT_LEFT_RIGHT = 32, /* 左右静态渐变 */
    RGB_EFFECT_BAND_SAT          = 33, /* 左右滚动饱和度带 */
    RGB_EFFECT_BAND_VAL          = 34, /* 左右滚动亮度带 */
    RGB_EFFECT_BAND_PINWHEEL_SAT = 35, /* 风车饱和度带 */
    RGB_EFFECT_BAND_PINWHEEL_VAL = 36, /* 风车亮度带 */
    RGB_EFFECT_BAND_SPIRAL_SAT   = 37, /* 螺旋饱和度带 */
    RGB_EFFECT_BAND_SPIRAL_VAL   = 38, /* 螺旋亮度带 */
    RGB_EFFECT_CYCLE_LEFT_RIGHT  = 39, /* 彩虹左右循环 */
    RGB_EFFECT_CYCLE_UP_DOWN     = 40, /* 彩虹上下循环 */
    RGB_EFFECT_CYCLE_OUT_IN      = 41, /* 彩虹由外向内 */
    RGB_EFFECT_CYCLE_OUT_IN_DUAL = 42, /* 双彩虹由外向内 */
    RGB_EFFECT_CYCLE_PINWHEEL    = 43, /* 彩虹风车循环 */
    RGB_EFFECT_CYCLE_SPIRAL      = 44, /* 彩虹螺旋循环 */
    RGB_EFFECT_RAINBOW_BEACON    = 45, /* 彩虹信标 */
    RGB_EFFECT_RAINBOW_PINWHEELS = 46, /* 双彩虹风车 */
    RGB_EFFECT_FLOWER_BLOOMING   = 47, /* 花朵绽放 */
    RGB_EFFECT_RAINDROPS         = 48, /* 雨滴 */
    RGB_EFFECT_JELLYBEAN_RAINDROPS = 49, /* 彩色雨滴 */
    RGB_EFFECT_HUE_BREATHING     = 50, /* 色相呼吸 */
    RGB_EFFECT_HUE_PENDULUM      = 51, /* 色相摆动 */
    RGB_EFFECT_HUE_WAVE          = 52, /* 色相波浪 */
    RGB_EFFECT_PIXEL_FLOW        = 53, /* 像素流动 */
    RGB_EFFECT_SOLID_REACTIVE    = 54, /* 按键色相脉冲 */
    RGB_EFFECT_SOLID_REACTIVE_MULTIWIDE = 55, /* 多键宽域脉冲 */
    RGB_EFFECT_SOLID_REACTIVE_MULTICROSS = 56, /* 多键十字脉冲 */
    RGB_EFFECT_SOLID_REACTIVE_NEXUS = 57, /* 单键中心脉冲 */
    RGB_EFFECT_SOLID_REACTIVE_MULTINEXUS = 58, /* 多键中心脉冲 */
    RGB_EFFECT_SPLASH            = 59, /* 彩虹溅射 */
    RGB_EFFECT_MULTISPLASH       = 60, /* 多键彩虹溅射 */
    RGB_EFFECT_SOLID_SPLASH      = 61, /* 单色溅射 */
    RGB_EFFECT_SOLID_MULTISPLASH = 62, /* 多键单色溅射 */
    RGB_EFFECT_STARLIGHT_SMOOTH  = 63, /* 平滑星光 */
    RGB_EFFECT_STARLIGHT_DUAL_HUE = 64, /* 双色相星光 */
    RGB_EFFECT_STARLIGHT_DUAL_SAT = 65, /* 双饱和星光 */
    RGB_EFFECT_RIVERFLOW         = 66, /* 河流呼吸 */
    RGB_EFFECT_SNAKE             = 67, /* 贪吃蛇 */
    RGB_EFFECT_COUNT,
} rgb_effect_id_t;

/* 灯效分类：经典一维 RGBLIGHT 与二维 RGB_MATRIX 共用同一渲染引擎，但分类管理 */
typedef enum {
    RGB_EFFECT_CATEGORY_RGBLIGHT = 0, /* QMK RGBLIGHT 经典灯效（按 LED 链序号） */
    RGB_EFFECT_CATEGORY_MATRIX   = 1, /* QMK RGB_MATRIX 灯效（使用物理坐标/按键状态） */
    RGB_EFFECT_CATEGORY_COUNT
} rgb_effect_category_t;

/* 上电默认灯效，可在编译配置里覆盖 */
#ifndef RGB_EFFECT_DEFAULT_MODE
#define RGB_EFFECT_DEFAULT_MODE RGB_EFFECT_REACTIVE_SPLASH
#endif

/* 默认亮度：80 颗灯珠全白 255 会接近 5A，默认值兼顾可见性与 USB 供电 */
#ifndef RGB_EFFECT_DEFAULT_BRIGHTNESS
#define RGB_EFFECT_DEFAULT_BRIGHTNESS (16U)
#endif

/* 默认速度：0 停止，128 为标准速度，255 约两倍速 */
#ifndef RGB_EFFECT_DEFAULT_SPEED
#define RGB_EFFECT_DEFAULT_SPEED (128U)
#endif

rotsta_t rgb_effect_init(void);

void rgb_effect_set_mode(rgb_effect_id_t mode);
rgb_effect_id_t rgb_effect_get_mode(void);
void rgb_effect_next_mode(void);
void rgb_effect_prev_mode(void);
void rgb_effect_step_mode(int8_t step);
const char *rgb_effect_name(rgb_effect_id_t mode);

/* 灯效分类查询 */
const char *rgb_effect_category_name(rgb_effect_category_t category);
rgb_effect_category_t rgb_effect_get_category(rgb_effect_id_t mode);
uint8_t rgb_effect_category_count(rgb_effect_category_t category);
rgb_effect_id_t rgb_effect_category_mode_at(rgb_effect_category_t category, uint8_t index);

void rgb_effect_set_brightness(uint8_t level);
uint8_t rgb_effect_get_brightness(void);
void rgb_effect_set_speed(uint8_t speed);
uint8_t rgb_effect_get_speed(void);
void rgb_effect_set_color(rgb_color_t color);
rgb_color_t rgb_effect_get_color(void);
void rgb_effect_set_hsv(uint8_t hue, uint8_t saturation, uint8_t value);

/* 物理按键按下/抬起事件，由按键扫描线程调用，只记录状态，渲染由灯效线程完成 */
void rgb_effect_key_event(uint8_t ki, bool pressed);

#ifdef __cplusplus
}
#endif

#endif /* RGB_EFFECT_H */
