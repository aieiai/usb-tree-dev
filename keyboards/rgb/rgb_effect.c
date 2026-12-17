#include "rgb_effect.h"
#include "rgb_map.h"
#include "drv_ws2812.h"

#include "kbd_config.h"
#include "keymap.h"
#include "keycode.h"
#include "rotatomic.h"

#include "FreeRTOS.h"
#include "task.h"
#include "os_config.h"

#include <stdio.h>
#include <string.h>

#define TAG "rgb_fx: "

#define RGB_EFFECT_TICK_MS      (20U)

#define RGB_HEAT_DECAY          (12U)
#define RGB_HEATMAP_DECAY       (1U)
#define RGB_CROSS_DECAY         (8U)
#define RGB_STAR_DECAY          (10U)
#define RGB_TWINKLE_DECAY       (5U)
#define RGB_AMBIENT_LEVEL       (32U)

#define RGB_PULSE_MAX           (8U)
#define RGB_PULSE_RIPPLE_LIFE   (32U)
#define RGB_PULSE_SPLASH_LIFE   (16U)
#define RGB_PULSE_WIDE_LIFE     (28U)
#define RGB_PULSE_NEXUS_LIFE    (24U)

/* 所有空间量都从 RGB_MAP_SCALE 推导，换坐标刻度只需要改 rgb_map.h 里的宏 */
#define RGB_SPLASH_RADIUS_U     (4U)
#define RGB_SPLASH_RADIUS_UNITS (RGB_SPLASH_RADIUS_U * RGB_MAP_SCALE)
#define RGB_SPLASH_R2           (RGB_SPLASH_RADIUS_UNITS * RGB_SPLASH_RADIUS_UNITS)
#define RGB_WIDE_RADIUS_U       (7U)
#define RGB_WIDE_RADIUS_UNITS   (RGB_WIDE_RADIUS_U * RGB_MAP_SCALE)
#define RGB_WIDE_R2             (RGB_WIDE_RADIUS_UNITS * RGB_WIDE_RADIUS_UNITS)
#define RGB_NEXUS_RADIUS_U      (6U)
#define RGB_NEXUS_RADIUS_UNITS  (RGB_NEXUS_RADIUS_U * RGB_MAP_SCALE)
#define RGB_NEXUS_R2            (RGB_NEXUS_RADIUS_UNITS * RGB_NEXUS_RADIUS_UNITS)
#define RGB_RIPPLE_STEP_UNITS   (RGB_MAP_SCALE / 2U)   /* 每 tick 扩散 0.5u */
#define RGB_RIPPLE_THICK_U      (5U)
#define RGB_RIPPLE_THICK_UNITS  ((RGB_RIPPLE_THICK_U * RGB_MAP_SCALE) / 4U) /* 1.25u */

/* 空间渐变：每 1u 对应的色相增量，保持不同刻度下观感一致 */
#define RGB_HUE_PER_U           (16U)

/* 十字灯效用的行列计时器容量，实际行列数从 _map_table 计算 */
#define RGB_GRID_MAX            (64U)

typedef struct {
    uint8_t active;
    int16_t center_x;
    int16_t center_y;
    uint8_t age;
    uint8_t life;
    uint32_t radius2;
    rgb_color_t color;
} rgb_pulse_t;

static volatile uint8_t s_mode = (uint8_t)RGB_EFFECT_DEFAULT_MODE;
static volatile uint8_t s_mode_want = (uint8_t)RGB_EFFECT_DEFAULT_MODE;
static volatile uint8_t s_mode_req;
static volatile uint8_t s_brightness = (uint8_t)RGB_EFFECT_DEFAULT_BRIGHTNESS;
static volatile uint8_t s_speed = (uint8_t)RGB_EFFECT_DEFAULT_SPEED;
static volatile uint32_t s_color_packed = 0x00FFFFFFUL; /* r<<16 | g<<8 | b */

static uint32_t s_anim_tick;
static uint32_t s_clock_acc;
static uint32_t s_clock_last;
static uint8_t s_max_row = 1U;
static uint8_t s_max_col = 1U;

static volatile uint8_t s_key_down[KBD_KEY_MAX];
static volatile uint32_t s_key_seq[KBD_KEY_MAX];
static uint32_t s_seen_seq[RGB_MAP_LED_COUNT];

static uint8_t s_heat[RGB_MAP_LED_COUNT];
static uint8_t s_row_timer[RGB_GRID_MAX];
static uint8_t s_col_timer[RGB_GRID_MAX];

static uint8_t s_star_heat[RGB_MAP_LED_COUNT];
static uint8_t s_star_hue[RGB_MAP_LED_COUNT];
static uint8_t s_drop_sat[RGB_MAP_LED_COUNT];
static uint32_t s_rand = 0x2545F491UL;

static rgb_pulse_t s_pulses[RGB_PULSE_MAX];
static TaskHandle_t s_task;

typedef struct {
    const char *name;
    rgb_effect_category_t category;
} rgb_effect_info_t;

static const rgb_effect_info_t s_effects[RGB_EFFECT_COUNT] = {
    {"solid", RGB_EFFECT_CATEGORY_RGBLIGHT},
    {"breathing", RGB_EFFECT_CATEGORY_RGBLIGHT},
    {"rainbow", RGB_EFFECT_CATEGORY_RGBLIGHT},
    {"color_wipe", RGB_EFFECT_CATEGORY_RGBLIGHT},
    {"knight_rider", RGB_EFFECT_CATEGORY_RGBLIGHT},
    {"starlight", RGB_EFFECT_CATEGORY_MATRIX},
    {"digital_rain", RGB_EFFECT_CATEGORY_MATRIX},
    {"reactive_simple", RGB_EFFECT_CATEGORY_MATRIX},
    {"reactive_ripple", RGB_EFFECT_CATEGORY_MATRIX},
    {"reactive_splash", RGB_EFFECT_CATEGORY_MATRIX},
    {"reactive_cross", RGB_EFFECT_CATEGORY_MATRIX},
    {"rainbow_wave", RGB_EFFECT_CATEGORY_MATRIX},
    {"rainbow_chevron", RGB_EFFECT_CATEGORY_MATRIX},
    {"breathing_rainbow", RGB_EFFECT_CATEGORY_RGBLIGHT},
    {"static_gradient", RGB_EFFECT_CATEGORY_RGBLIGHT},
    {"alternating", RGB_EFFECT_CATEGORY_RGBLIGHT},
    {"twinkle", RGB_EFFECT_CATEGORY_RGBLIGHT},
    {"jellybean", RGB_EFFECT_CATEGORY_MATRIX},
    {"christmas", RGB_EFFECT_CATEGORY_RGBLIGHT},
    {"pixel_rain", RGB_EFFECT_CATEGORY_MATRIX},
    {"typing_heatmap", RGB_EFFECT_CATEGORY_MATRIX},
    {"reactive_wide", RGB_EFFECT_CATEGORY_MATRIX},
    {"rainbow_pinwheel", RGB_EFFECT_CATEGORY_MATRIX},
    {"rainbow_spiral", RGB_EFFECT_CATEGORY_MATRIX},
    {"rainbow_cycle", RGB_EFFECT_CATEGORY_MATRIX},
    {"pixel_fractal", RGB_EFFECT_CATEGORY_MATRIX},
    {"rgb_test", RGB_EFFECT_CATEGORY_RGBLIGHT},
    {"dual_beacon", RGB_EFFECT_CATEGORY_MATRIX},
    {"color_wipe_bounce", RGB_EFFECT_CATEGORY_RGBLIGHT},
    {"reactive_nexus", RGB_EFFECT_CATEGORY_MATRIX},
    {"alphas_mods", RGB_EFFECT_CATEGORY_MATRIX},
    {"gradient_up_down", RGB_EFFECT_CATEGORY_MATRIX},
    {"gradient_left_right", RGB_EFFECT_CATEGORY_MATRIX},
    {"band_sat", RGB_EFFECT_CATEGORY_MATRIX},
    {"band_val", RGB_EFFECT_CATEGORY_MATRIX},
    {"band_pinwheel_sat", RGB_EFFECT_CATEGORY_MATRIX},
    {"band_pinwheel_val", RGB_EFFECT_CATEGORY_MATRIX},
    {"band_spiral_sat", RGB_EFFECT_CATEGORY_MATRIX},
    {"band_spiral_val", RGB_EFFECT_CATEGORY_MATRIX},
    {"cycle_left_right", RGB_EFFECT_CATEGORY_MATRIX},
    {"cycle_up_down", RGB_EFFECT_CATEGORY_MATRIX},
    {"cycle_out_in", RGB_EFFECT_CATEGORY_MATRIX},
    {"cycle_out_in_dual", RGB_EFFECT_CATEGORY_MATRIX},
    {"cycle_pinwheel", RGB_EFFECT_CATEGORY_MATRIX},
    {"cycle_spiral", RGB_EFFECT_CATEGORY_MATRIX},
    {"rainbow_beacon", RGB_EFFECT_CATEGORY_MATRIX},
    {"rainbow_pinwheels", RGB_EFFECT_CATEGORY_MATRIX},
    {"flower_blooming", RGB_EFFECT_CATEGORY_MATRIX},
    {"raindrops", RGB_EFFECT_CATEGORY_MATRIX},
    {"jellybean_raindrops", RGB_EFFECT_CATEGORY_MATRIX},
    {"hue_breathing", RGB_EFFECT_CATEGORY_MATRIX},
    {"hue_pendulum", RGB_EFFECT_CATEGORY_MATRIX},
    {"hue_wave", RGB_EFFECT_CATEGORY_MATRIX},
    {"pixel_flow", RGB_EFFECT_CATEGORY_MATRIX},
    {"solid_reactive", RGB_EFFECT_CATEGORY_MATRIX},
    {"solid_reactive_multiwide", RGB_EFFECT_CATEGORY_MATRIX},
    {"solid_reactive_multicross", RGB_EFFECT_CATEGORY_MATRIX},
    {"solid_reactive_nexus", RGB_EFFECT_CATEGORY_MATRIX},
    {"solid_reactive_multinexus", RGB_EFFECT_CATEGORY_MATRIX},
    {"splash", RGB_EFFECT_CATEGORY_MATRIX},
    {"multisplash", RGB_EFFECT_CATEGORY_MATRIX},
    {"solid_splash", RGB_EFFECT_CATEGORY_MATRIX},
    {"solid_multisplash", RGB_EFFECT_CATEGORY_MATRIX},
    {"starlight_smooth", RGB_EFFECT_CATEGORY_MATRIX},
    {"starlight_dual_hue", RGB_EFFECT_CATEGORY_MATRIX},
    {"starlight_dual_sat", RGB_EFFECT_CATEGORY_MATRIX},
    {"riverflow", RGB_EFFECT_CATEGORY_MATRIX},
    {"snake", RGB_EFFECT_CATEGORY_RGBLIGHT},
};

static uint8_t _scale8(uint8_t a, uint8_t b)
{
    return (uint8_t)(((uint16_t)a * (uint16_t)b) >> 8);
}

static rgb_color_t _scale_color(rgb_color_t c, uint8_t level)
{
    rgb_color_t out;

    out.r = _scale8(c.r, level);
    out.g = _scale8(c.g, level);
    out.b = _scale8(c.b, level);
    return out;
}

static void _color_add(rgb_color_t *dst, const rgb_color_t *src, uint8_t level)
{
    uint16_t r = (uint16_t)dst->r + (uint16_t)_scale8(src->r, level);
    uint16_t g = (uint16_t)dst->g + (uint16_t)_scale8(src->g, level);
    uint16_t b = (uint16_t)dst->b + (uint16_t)_scale8(src->b, level);

    dst->r = (r > 255U) ? 255U : (uint8_t)r;
    dst->g = (g > 255U) ? 255U : (uint8_t)g;
    dst->b = (b > 255U) ? 255U : (uint8_t)b;
}

static void _hsv_to_rgb(uint8_t h, uint8_t s, uint8_t v, rgb_color_t *out)
{
    if (s == 0U) {
        out->r = v;
        out->g = v;
        out->b = v;
        return;
    }

    uint8_t region = (uint8_t)(h / 43U);
    uint8_t rem = (uint8_t)((h - (region * 43U)) * 6U);
    uint8_t p = _scale8(v, (uint8_t)(255U - s));
    uint8_t q = _scale8(v, (uint8_t)(255U - _scale8(s, rem)));
    uint8_t t = _scale8(v, (uint8_t)(255U - _scale8(s, (uint8_t)(255U - rem))));

    switch (region) {
        case 0U:
            out->r = v; out->g = t; out->b = p;
            break;
        case 1U:
            out->r = q; out->g = v; out->b = p;
            break;
        case 2U:
            out->r = p; out->g = v; out->b = t;
            break;
        case 3U:
            out->r = p; out->g = q; out->b = v;
            break;
        case 4U:
            out->r = t; out->g = p; out->b = v;
            break;
        default:
            out->r = v; out->g = p; out->b = q;
            break;
    }
}

static uint8_t _tri_wave(uint32_t tick, uint32_t period)
{
    uint32_t t = tick % period;
    uint32_t half = period / 2U;

    if (t < half) {
        return (uint8_t)((t * 255U) / half);
    }
    return (uint8_t)(((period - t) * 255U) / half);
}

static uint32_t _rand32(void)
{
    uint32_t x = s_rand;

    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    s_rand = x;
    return x;
}

static rgb_color_t _base_color(void)
{
    uint32_t v = rotaomc_read_relaxed(s_color_packed);
    rgb_color_t c;

    c.r = (uint8_t)(v >> 16);
    c.g = (uint8_t)(v >> 8);
    c.b = (uint8_t)v;
    return c;
}

static void _base_hsv(uint8_t *h, uint8_t *s, uint8_t *v)
{
    rgb_color_t c = _base_color();
    uint8_t max = (c.r > c.g) ? ((c.r > c.b) ? c.r : c.b) : ((c.g > c.b) ? c.g : c.b);
    uint8_t min = (c.r < c.g) ? ((c.r < c.b) ? c.r : c.b) : ((c.g < c.b) ? c.g : c.b);
    uint8_t delta = (uint8_t)(max - min);
    int32_t hue;

    *v = max;
    if ((max == 0U) || (delta == 0U)) {
        *h = 0U;
        *s = 0U;
        return;
    }
    *s = (uint8_t)(((uint16_t)delta * 255U) / max);
    if (max == c.r) {
        hue = ((int32_t)c.g - (int32_t)c.b) * 43 / delta;
        if (hue < 0) {
            hue += 256;
        }
    } else if (max == c.g) {
        hue = 85 + (((int32_t)c.b - (int32_t)c.r) * 43 / delta);
    } else {
        hue = 171 + (((int32_t)c.r - (int32_t)c.g) * 43 / delta);
    }
    *h = (uint8_t)hue;
}

static uint16_t _coord_row(int16_t y)
{
    return (y > 0) ? (uint16_t)((uint32_t)y / RGB_MAP_SCALE) : 0U;
}

static uint16_t _coord_col(int16_t x)
{
    return (x > 0) ? (uint16_t)((uint32_t)x / RGB_MAP_SCALE) : 0U;
}

/* 把内部坐标换算成色相偏移，保证不同 RGB_MAP_SCALE 下颜色间距不变 */
static uint32_t _coord_spatial_hue(int16_t x, int16_t y)
{
    uint32_t ux = (x > 0) ? (uint32_t)x : 0U;
    uint32_t uy = (y > 0) ? (uint32_t)y : 0U;

    return ((ux + uy) * RGB_HUE_PER_U) / RGB_MAP_SCALE;
}

static uint8_t _norm_x(int16_t x)
{
    uint32_t span = (uint32_t)s_max_col * RGB_MAP_SCALE;
    uint32_t ux = (x > 0) ? (uint32_t)x : 0U;
    uint32_t v = (span != 0U) ? ((ux * 255U) / span) : 0U;

    return (v > 255U) ? 255U : (uint8_t)v;
}

static uint8_t _norm_y(int16_t y)
{
    uint32_t span = (uint32_t)s_max_row * RGB_MAP_SCALE;
    uint32_t uy = (y > 0) ? (uint32_t)y : 0U;
    uint32_t v = (span != 0U) ? ((uy * 255U) / span) : 0U;

    return (v > 255U) ? 255U : (uint8_t)v;
}

static uint8_t _coord_radius8(int16_t x, int16_t y)
{
    int32_t cx = ((int32_t)s_max_col * (int32_t)RGB_MAP_SCALE) / 2;
    int32_t cy = ((int32_t)s_max_row * (int32_t)RGB_MAP_SCALE) / 2;
    int32_t dx = (int32_t)x - cx;
    int32_t dy = (int32_t)y - cy;
    uint32_t ax = (dx < 0) ? (uint32_t)(-dx) : (uint32_t)dx;
    uint32_t ay = (dy < 0) ? (uint32_t)(-dy) : (uint32_t)dy;
    uint32_t v = ((ax + ay) * 255U) / ((uint32_t)RGB_MAP_SCALE * 12U);

    return (v > 255U) ? 255U : (uint8_t)v;
}

/* 近似极角：以键盘中心为原点返回 0..255（一圈） */
static uint8_t _coord_angle8(int16_t x, int16_t y)
{
    int32_t cx = ((int32_t)s_max_col * (int32_t)RGB_MAP_SCALE) / 2;
    int32_t cy = ((int32_t)s_max_row * (int32_t)RGB_MAP_SCALE) / 2;
    int32_t dx = (int32_t)x - cx;
    int32_t dy = (int32_t)y - cy;
    uint32_t ax = (dx < 0) ? (uint32_t)(-dx) : (uint32_t)dx;
    uint32_t ay = (dy < 0) ? (uint32_t)(-dy) : (uint32_t)dy;
    uint32_t a;

    if ((ax == 0U) && (ay == 0U)) {
        return 0U;
    }
    if (ax >= ay) {
        a = (ay * 32U) / ax;
    } else {
        a = 64U - ((ax * 32U) / ay);
    }
    if ((dx >= 0) && (dy >= 0)) {
        /* 0..90 度 */
    } else if ((dx < 0) && (dy >= 0)) {
        a = 128U - a;
    } else if ((dx < 0) && (dy < 0)) {
        a = 128U + a;
    } else {
        a = 256U - a;
    }
    return (uint8_t)(a & 0xFFU);
}

static void _build_map_extents(void)
{
    uint8_t led;
    uint16_t max_row = 1U;
    uint16_t max_col = 1U;

    for (led = 0U; led < RGB_MAP_LED_COUNT; led++) {
        const rgb_led_pos_t *pos = rgbmap_get_table(led);
        uint16_t row = (uint16_t)(_coord_row(pos->y) + 1U);
        uint16_t col = (uint16_t)(_coord_col(pos->x) + 1U);
        if (row > max_row) {
            max_row = row;
        }
        if (col > max_col) {
            max_col = col;
        }
    }
    s_max_row = (max_row > 255U) ? 255U : (uint8_t)max_row;
    s_max_col = (max_col > 255U) ? 255U : (uint8_t)max_col;
}

static void _reset_effect_state(void)
{
    uint8_t led;

    s_anim_tick = 0U;
    s_clock_acc = 0U;
    s_clock_last = 0U;
    memset(s_heat, 0, sizeof(s_heat));
    memset(s_row_timer, 0, sizeof(s_row_timer));
    memset(s_col_timer, 0, sizeof(s_col_timer));
    memset(s_star_heat, 0, sizeof(s_star_heat));
    memset(s_star_hue, 0, sizeof(s_star_hue));
    memset(s_drop_sat, 0, sizeof(s_drop_sat));
    memset(s_pulses, 0, sizeof(s_pulses));

    for (led = 0U; led < RGB_MAP_LED_COUNT; led++) {
        uint8_t ki = rgbmap_get_table(led)->ki;
        s_seen_seq[led] = (ki < KBD_KEY_MAX) ? rotaomc_read_relaxed(s_key_seq[ki]) : 0U;
    }
}

static bool _is_alpha_key(uint8_t ki)
{
    rotkc_t kc;
    uint8_t co;

    if (ki >= KBD_KEY_MAX) {
        return false;
    }
    kc.code = _keymap_get_kc(&g_obm, ki);
    if (kc.ty != KCT_KBD) {
        return false;
    }
    co = kc.kbd.co;
    return (((co >= (uint8_t)KC_A) && (co <= (uint8_t)KC_0)) ||
            ((co >= (uint8_t)KC_MINUS) && (co <= (uint8_t)KC_SLASH)));
}

static void _spawn_pulse(int16_t x, int16_t y)
{
    uint8_t i;
    int8_t slot = -1;
    uint8_t oldest = 0U;
    uint8_t mode = rotaomc_read_relaxed(s_mode);
    rgb_pulse_t *p;
    uint8_t hue;

    for (i = 0U; i < RGB_PULSE_MAX; i++) {
        if (s_pulses[i].active == 0U) {
            slot = (int8_t)i;
            break;
        }
        if (s_pulses[i].age >= oldest) {
            oldest = s_pulses[i].age;
            slot = (int8_t)i;
        }
    }
    if (slot < 0) {
        slot = 0;
    }

    p = &s_pulses[(uint8_t)slot];
    p->active = 1U;
    p->center_x = x;
    p->center_y = y;
    p->age = 0U;
    if (mode == (uint8_t)RGB_EFFECT_REACTIVE_RIPPLE) {
        p->life = RGB_PULSE_RIPPLE_LIFE;
        p->radius2 = RGB_SPLASH_R2;
        hue = (uint8_t)(_coord_spatial_hue(x, y) + (s_anim_tick * 4U));
    } else if ((mode == (uint8_t)RGB_EFFECT_REACTIVE_WIDE) ||
               (mode == (uint8_t)RGB_EFFECT_SOLID_REACTIVE_MULTIWIDE)) {
        p->life = RGB_PULSE_WIDE_LIFE;
        p->radius2 = RGB_WIDE_R2;
        hue = (uint8_t)(_rand32() >> 24);
    } else if ((mode == (uint8_t)RGB_EFFECT_REACTIVE_NEXUS) ||
               (mode == (uint8_t)RGB_EFFECT_SOLID_REACTIVE_NEXUS) ||
               (mode == (uint8_t)RGB_EFFECT_SOLID_REACTIVE_MULTINEXUS)) {
        p->life = RGB_PULSE_NEXUS_LIFE;
        p->radius2 = RGB_NEXUS_R2;
        hue = (uint8_t)(_coord_spatial_hue(x, y) + (s_anim_tick * 4U));
    } else if ((mode == (uint8_t)RGB_EFFECT_SOLID_SPLASH) ||
               (mode == (uint8_t)RGB_EFFECT_SOLID_MULTISPLASH)) {
        p->life = RGB_PULSE_SPLASH_LIFE;
        p->radius2 = RGB_SPLASH_R2;
        p->color = _base_color();
        return;
    } else {
        p->life = RGB_PULSE_SPLASH_LIFE;
        p->radius2 = RGB_SPLASH_R2;
        hue = (uint8_t)(_rand32() >> 24);
    }
    _hsv_to_rgb(hue, 240U, 255U, &p->color);
}

static void _scan_keys(void)
{
    uint8_t mode = rotaomc_read_relaxed(s_mode);
    uint8_t led;

    for (led = 0U; led < RGB_MAP_LED_COUNT; led++) {
        const rgb_led_pos_t *pos = rgbmap_get_table(led);
        uint8_t ki = pos->ki;
        uint32_t seq;
        bool down;

        if (ki >= KBD_KEY_MAX) {
            continue;
        }
        seq = rotaomc_read_relaxed(s_key_seq[ki]);
        down = (rotaomc_read_relaxed(s_key_down[ki]) != 0U);

        if (seq != s_seen_seq[led]) {
            s_seen_seq[led] = seq;

            if ((mode == (uint8_t)RGB_EFFECT_REACTIVE_SIMPLE) ||
                (mode == (uint8_t)RGB_EFFECT_REACTIVE_CROSS) ||
                (mode == (uint8_t)RGB_EFFECT_SOLID_REACTIVE) ||
                (mode == (uint8_t)RGB_EFFECT_SOLID_REACTIVE_MULTICROSS)) {
                s_heat[led] = 255U;
            }
            if (mode == (uint8_t)RGB_EFFECT_TYPING_HEATMAP) {
                uint16_t h = (uint16_t)s_heat[led] + 160U;
                s_heat[led] = (h > 255U) ? 255U : (uint8_t)h;
            }
            if ((mode == (uint8_t)RGB_EFFECT_REACTIVE_RIPPLE) ||
                (mode == (uint8_t)RGB_EFFECT_REACTIVE_SPLASH) ||
                (mode == (uint8_t)RGB_EFFECT_REACTIVE_WIDE) ||
                (mode == (uint8_t)RGB_EFFECT_REACTIVE_NEXUS) ||
                (mode == (uint8_t)RGB_EFFECT_SOLID_REACTIVE_MULTIWIDE) ||
                (mode == (uint8_t)RGB_EFFECT_SOLID_REACTIVE_NEXUS) ||
                (mode == (uint8_t)RGB_EFFECT_SOLID_REACTIVE_MULTINEXUS) ||
                (mode == (uint8_t)RGB_EFFECT_SPLASH) ||
                (mode == (uint8_t)RGB_EFFECT_MULTISPLASH) ||
                (mode == (uint8_t)RGB_EFFECT_SOLID_SPLASH) ||
                (mode == (uint8_t)RGB_EFFECT_SOLID_MULTISPLASH)) {
                _spawn_pulse(pos->x, pos->y);
            }
            if ((mode == (uint8_t)RGB_EFFECT_REACTIVE_CROSS) ||
                (mode == (uint8_t)RGB_EFFECT_SOLID_REACTIVE_MULTICROSS)) {
                uint16_t row = _coord_row(pos->y);
                uint16_t col = _coord_col(pos->x);
                if (row < RGB_GRID_MAX) {
                    s_row_timer[row] = 255U;
                }
                if (col < RGB_GRID_MAX) {
                    s_col_timer[col] = 255U;
                }
            }
        }

        if (down && ((mode == (uint8_t)RGB_EFFECT_REACTIVE_SIMPLE) ||
                     (mode == (uint8_t)RGB_EFFECT_REACTIVE_CROSS) ||
                     (mode == (uint8_t)RGB_EFFECT_SOLID_REACTIVE) ||
                     (mode == (uint8_t)RGB_EFFECT_SOLID_REACTIVE_MULTICROSS))) {
            s_heat[led] = 255U;
        }
    }
}

static void _update_state(void)
{
    uint8_t mode = rotaomc_read_relaxed(s_mode);
    uint8_t i;

    switch (mode) {
        case RGB_EFFECT_REACTIVE_SIMPLE:
        case RGB_EFFECT_REACTIVE_CROSS:
        case RGB_EFFECT_SOLID_REACTIVE:
        case RGB_EFFECT_SOLID_REACTIVE_MULTICROSS:
            for (i = 0U; i < RGB_MAP_LED_COUNT; i++) {
                uint8_t ki = rgbmap_get_table(i)->ki;
                bool down = (ki < KBD_KEY_MAX) && (rotaomc_read_relaxed(s_key_down[ki]) != 0U);
                if (!down) {
                    if (s_heat[i] > RGB_HEAT_DECAY) {
                        s_heat[i] = (uint8_t)(s_heat[i] - RGB_HEAT_DECAY);
                    } else {
                        s_heat[i] = 0U;
                    }
                }
            }
            if ((mode == (uint8_t)RGB_EFFECT_REACTIVE_CROSS) ||
                (mode == (uint8_t)RGB_EFFECT_SOLID_REACTIVE_MULTICROSS)) {
                for (i = 0U; i < RGB_GRID_MAX; i++) {
                    if (s_row_timer[i] > RGB_CROSS_DECAY) {
                        s_row_timer[i] = (uint8_t)(s_row_timer[i] - RGB_CROSS_DECAY);
                    } else {
                        s_row_timer[i] = 0U;
                    }
                    if (s_col_timer[i] > RGB_CROSS_DECAY) {
                        s_col_timer[i] = (uint8_t)(s_col_timer[i] - RGB_CROSS_DECAY);
                    } else {
                        s_col_timer[i] = 0U;
                    }
                }
            }
            break;

        case RGB_EFFECT_REACTIVE_RIPPLE:
        case RGB_EFFECT_REACTIVE_SPLASH:
        case RGB_EFFECT_REACTIVE_WIDE:
        case RGB_EFFECT_REACTIVE_NEXUS:
        case RGB_EFFECT_SOLID_REACTIVE_MULTIWIDE:
        case RGB_EFFECT_SOLID_REACTIVE_NEXUS:
        case RGB_EFFECT_SOLID_REACTIVE_MULTINEXUS:
        case RGB_EFFECT_SPLASH:
        case RGB_EFFECT_MULTISPLASH:
        case RGB_EFFECT_SOLID_SPLASH:
        case RGB_EFFECT_SOLID_MULTISPLASH:
            for (i = 0U; i < RGB_PULSE_MAX; i++) {
                if (s_pulses[i].active != 0U) {
                    s_pulses[i].age++;
                    if (s_pulses[i].age >= s_pulses[i].life) {
                        s_pulses[i].active = 0U;
                    }
                }
            }
            break;

        case RGB_EFFECT_TYPING_HEATMAP:
            for (i = 0U; i < RGB_MAP_LED_COUNT; i++) {
                if (s_heat[i] > RGB_HEATMAP_DECAY) {
                    s_heat[i] = (uint8_t)(s_heat[i] - RGB_HEATMAP_DECAY);
                } else {
                    s_heat[i] = 0U;
                }
            }
            break;

        case RGB_EFFECT_STARLIGHT:
        case RGB_EFFECT_STARLIGHT_DUAL_HUE:
        case RGB_EFFECT_STARLIGHT_DUAL_SAT:
            for (i = 0U; i < RGB_MAP_LED_COUNT; i++) {
                if (s_star_heat[i] > RGB_STAR_DECAY) {
                    s_star_heat[i] = (uint8_t)(s_star_heat[i] - RGB_STAR_DECAY);
                } else {
                    s_star_heat[i] = 0U;
                }
            }
            if ((_rand32() & 3U) == 0U) {
                uint32_t r = _rand32();
                uint8_t idx = (uint8_t)(r % RGB_MAP_LED_COUNT);
                s_star_heat[idx] = (uint8_t)(200U + ((r >> 8) & 0x37U));
                s_star_hue[idx] = (uint8_t)(r >> 16);
            }
            break;

        case RGB_EFFECT_RAINDROPS:
        case RGB_EFFECT_JELLYBEAN_RAINDROPS:
            for (i = 0U; i < RGB_MAP_LED_COUNT; i++) {
                if (s_star_heat[i] > 2U) {
                    s_star_heat[i] = (uint8_t)(s_star_heat[i] - 2U);
                } else {
                    s_star_heat[i] = 0U;
                }
            }
            if ((_rand32() & 7U) == 0U) {
                uint32_t r = _rand32();
                uint8_t idx = (uint8_t)(r % RGB_MAP_LED_COUNT);
                s_star_heat[idx] = 255U;
                s_star_hue[idx] = (uint8_t)(r >> 16);
                s_drop_sat[idx] = (mode == (uint8_t)RGB_EFFECT_JELLYBEAN_RAINDROPS)
                                      ? (uint8_t)(r >> 8)
                                      : 255U;
            }
            break;

        case RGB_EFFECT_TWINKLE:
            for (i = 0U; i < RGB_MAP_LED_COUNT; i++) {
                if (s_star_heat[i] > RGB_TWINKLE_DECAY) {
                    s_star_heat[i] = (uint8_t)(s_star_heat[i] - RGB_TWINKLE_DECAY);
                } else {
                    s_star_heat[i] = 0U;
                }
            }
            if ((_rand32() & 3U) == 0U) {
                uint32_t r = _rand32();
                uint8_t idx = (uint8_t)(r % RGB_MAP_LED_COUNT);
                s_star_heat[idx] = 255U;
            }
            break;

        default:
            break;
    }
}

static void _overlay_pulses(int16_t px, int16_t py, rgb_color_t *out, bool ring)
{
    uint8_t i;
    int32_t x = (int32_t)px;
    int32_t y = (int32_t)py;

    for (i = 0U; i < RGB_PULSE_MAX; i++) {
        const rgb_pulse_t *p = &s_pulses[i];
        int32_t dx;
        int32_t dy;
        uint32_t d2;

        if (p->active == 0U) {
            continue;
        }
        dx = x - (int32_t)p->center_x;
        dy = y - (int32_t)p->center_y;
        d2 = (uint32_t)(dx * dx) + (uint32_t)(dy * dy);

        if (ring) {
            uint32_t outer = (uint32_t)p->age * RGB_RIPPLE_STEP_UNITS;
            uint32_t inner = (outer > RGB_RIPPLE_THICK_UNITS)
                                 ? (outer - RGB_RIPPLE_THICK_UNITS)
                                 : 0U;

            if ((d2 <= (outer * outer)) && (d2 >= (inner * inner))) {
                uint8_t fade = (uint8_t)(255U - ((uint32_t)p->age * 255U / p->life));
                _color_add(out, &p->color, fade);
            }
        } else if ((p->radius2 != 0U) && (d2 < p->radius2)) {
            uint32_t delta = p->radius2 - d2;
            uint32_t level;

            /* 大刻度下 delta * 255 可能超过 uint32，按编译期条件切到 64 位 */
#if (RGB_WIDE_R2 > (0xFFFFFFFFUL / 255UL))
            level = (uint32_t)(((uint64_t)delta * 255ULL) / p->radius2);
#else
            level = (delta * 255U) / p->radius2;
#endif
            uint32_t fade = 255U - ((uint32_t)p->age * 255U / p->life);
            uint8_t scale = (uint8_t)((level * fade) >> 8);
            _color_add(out, &p->color, scale);
        }
    }
}

static void _render_led(uint8_t led, rgb_color_t *out)
{
    const rgb_led_pos_t *pos = rgbmap_get_table(led);
    uint8_t mode = rotaomc_read_relaxed(s_mode);
    uint16_t row = _coord_row(pos->y);
    uint16_t col = _coord_col(pos->x);

    out->r = 0U;
    out->g = 0U;
    out->b = 0U;

    switch (mode) {
        case RGB_EFFECT_SOLID:
            *out = _base_color();
            break;

        case RGB_EFFECT_BREATHING: {
            uint8_t level = _tri_wave(s_anim_tick, 150U);
            *out = _scale_color(_base_color(), level);
            break;
        }

        case RGB_EFFECT_RAINBOW: {
            uint8_t hue = (uint8_t)((s_anim_tick * 4U) + _coord_spatial_hue(pos->x, pos->y));
            _hsv_to_rgb(hue, 255U, 255U, out);
            break;
        }

        case RGB_EFFECT_COLOR_WIPE: {
            uint32_t head = (s_anim_tick * 2U) % ((uint32_t)RGB_MAP_LED_COUNT + 12U);
            int32_t d = (int32_t)head - (int32_t)led;
            if ((d >= 0) && (d < 12)) {
                uint8_t level = (uint8_t)(255U - ((uint32_t)d * 255U / 12U));
                uint8_t hue = (uint8_t)((s_anim_tick * 4U) + ((uint32_t)led * 3U));
                _hsv_to_rgb(hue, 255U, level, out);
            }
            break;
        }

        case RGB_EFFECT_KNIGHT_RIDER: {
            const uint32_t n = (uint32_t)RGB_MAP_LED_COUNT;
            uint32_t span = 2U * (n - 1U);
            uint32_t q = s_anim_tick % span;
            int32_t lead;
            int32_t dir;
            int32_t d;

            if (q < n) {
                lead = (int32_t)q;
                dir = 1;
            } else {
                lead = (int32_t)(span - q);
                dir = -1;
            }
            d = (lead - (int32_t)led) * dir;
            if ((d >= 0) && (d < 6)) {
                uint8_t level = (uint8_t)(255U - ((uint32_t)d * 200U / 6U));
                *out = _scale_color(_base_color(), level);
            }
            break;
        }

        case RGB_EFFECT_STARLIGHT: {
            uint8_t heat = s_star_heat[led];
            if (heat != 0U) {
                _hsv_to_rgb(s_star_hue[led], 128U, heat, out);
            }
            break;
        }

        case RGB_EFFECT_DIGITAL_RAIN: {
            uint32_t head = ((s_anim_tick / 3U) + ((uint32_t)col * 5U)) % ((uint32_t)s_max_row + 6U);
            if (head >= (uint32_t)row) {
                uint32_t d = head - (uint32_t)row;
                if (d < 4U) {
                    uint8_t level = (d == 0U) ? 255U : (uint8_t)(255U - (d * 50U));
                    uint8_t hue = (uint8_t)(110U + (((uint32_t)col * 7U) % 24U));
                    _hsv_to_rgb(hue, 230U, level, out);
                }
            }
            break;
        }

        case RGB_EFFECT_REACTIVE_SIMPLE: {
            uint8_t heat = s_heat[led];
            if (heat != 0U) {
                *out = _scale_color(_base_color(), heat);
            }
            break;
        }

        case RGB_EFFECT_REACTIVE_RIPPLE: {
            *out = _scale_color(_base_color(), RGB_AMBIENT_LEVEL);
            _overlay_pulses(pos->x, pos->y, out, true);
            break;
        }

        case RGB_EFFECT_REACTIVE_SPLASH:
        case RGB_EFFECT_SPLASH:
        case RGB_EFFECT_MULTISPLASH:
        case RGB_EFFECT_SOLID_SPLASH:
        case RGB_EFFECT_SOLID_MULTISPLASH: {
            *out = _scale_color(_base_color(), RGB_AMBIENT_LEVEL);
            _overlay_pulses(pos->x, pos->y, out, false);
            break;
        }

        case RGB_EFFECT_REACTIVE_CROSS:
        case RGB_EFFECT_SOLID_REACTIVE_MULTICROSS: {
            uint8_t level = (row < RGB_GRID_MAX) ? s_row_timer[row] : 0U;
            if ((col < RGB_GRID_MAX) && (s_col_timer[col] > level)) {
                level = s_col_timer[col];
            }
            if (s_heat[led] > level) {
                level = s_heat[led];
            }
            if (level != 0U) {
                *out = _scale_color(_base_color(), level);
            }
            break;
        }

        case RGB_EFFECT_REACTIVE_WIDE:
        case RGB_EFFECT_SOLID_REACTIVE_MULTIWIDE: {
            *out = _scale_color(_base_color(), RGB_AMBIENT_LEVEL);
            _overlay_pulses(pos->x, pos->y, out, false);
            break;
        }

        case RGB_EFFECT_RAINBOW_WAVE: {
            uint8_t wave = _tri_wave((s_anim_tick * 2U) + ((uint32_t)row * 24U), 256U);
            uint8_t hue = (uint8_t)((s_anim_tick * 2U) + _coord_spatial_hue(pos->x, pos->y) + (wave >> 4));
            _hsv_to_rgb(hue, 255U, 255U, out);
            break;
        }

        case RGB_EFFECT_RAINBOW_CHEVRON: {
            int32_t cx = (int32_t)RGB_MAP_SCALE * 8;
            int32_t cy = ((int32_t)s_max_row * (int32_t)RGB_MAP_SCALE) / 2;
            int32_t dx = (int32_t)pos->x - cx;
            int32_t dy = (int32_t)pos->y - cy;
            uint32_t dist;
            uint8_t hue;
            if (dx < 0) {
                dx = -dx;
            }
            if (dy < 0) {
                dy = -dy;
            }
            dist = (uint32_t)dx + (uint32_t)dy;
            hue = (uint8_t)((s_anim_tick * 4U) + ((dist * 16U) / RGB_MAP_SCALE));
            _hsv_to_rgb(hue, 255U, 255U, out);
            break;
        }

        case RGB_EFFECT_BREATHING_RAINBOW: {
            uint8_t level = _tri_wave(s_anim_tick, 150U);
            uint8_t hue = (uint8_t)((s_anim_tick * 2U) + _coord_spatial_hue(pos->x, pos->y));
            _hsv_to_rgb(hue, 255U, level, out);
            break;
        }

        case RGB_EFFECT_STATIC_GRADIENT: {
            uint8_t hue = (uint8_t)_coord_spatial_hue(pos->x, pos->y);
            _hsv_to_rgb(hue, 255U, 255U, out);
            break;
        }

        case RGB_EFFECT_ALTERNATING: {
            uint8_t wave = _tri_wave(s_anim_tick, 32U);
            uint8_t level = ((led & 1U) == 0U) ? wave : (uint8_t)(255U - wave);
            *out = _scale_color(_base_color(), level);
            break;
        }

        case RGB_EFFECT_TWINKLE: {
            uint8_t heat = s_star_heat[led];
            if (heat != 0U) {
                *out = _scale_color(_base_color(), heat);
            }
            break;
        }

        case RGB_EFFECT_JELLYBEAN: {
            uint8_t h = (uint8_t)(((uint32_t)led * 73U) + 19U);
            uint8_t hue;
            h ^= (uint8_t)(h >> 3);
            hue = (uint8_t)(h + (s_anim_tick >> 1));
            _hsv_to_rgb(hue, 255U, 255U, out);
            break;
        }

        case RGB_EFFECT_CHRISTMAS: {
            uint8_t phase = (uint8_t)((s_anim_tick / 8U) + (uint32_t)(led & 1U)) & 1U;
            uint8_t hue = (phase != 0U) ? 0U : 85U;
            uint8_t wave = _tri_wave((s_anim_tick * 2U) + ((uint32_t)led * 17U), 96U);
            uint8_t level = (uint8_t)(96U + (((uint16_t)wave * 159U) >> 8));
            _hsv_to_rgb(hue, 255U, level, out);
            break;
        }

        case RGB_EFFECT_PIXEL_RAIN: {
            uint32_t rows = (s_max_row > 0U) ? (uint32_t)s_max_row : 1U;
            uint32_t offset = (((uint32_t)col * 53U) + 17U) & 0xFFU;
            uint32_t period = rows + 5U;
            uint32_t head = ((s_anim_tick + offset) / 2U) % period;
            if (head >= (uint32_t)row) {
                uint32_t d = head - (uint32_t)row;
                if (d < 3U) {
                    uint8_t level = (d == 0U) ? 255U : ((d == 1U) ? 160U : 70U);
                    uint8_t hue = (uint8_t)(((s_anim_tick / 32U) * 64U) + ((uint32_t)col * 37U));
                    _hsv_to_rgb(hue, 255U, level, out);
                }
            }
            break;
        }

        case RGB_EFFECT_TYPING_HEATMAP: {
            uint8_t heat = s_heat[led];
            if (heat != 0U) {
                uint8_t hue = (uint8_t)(((uint16_t)(255U - heat) * 170U) / 255U);
                _hsv_to_rgb(hue, 255U, heat, out);
            }
            break;
        }

        case RGB_EFFECT_REACTIVE_NEXUS:
        case RGB_EFFECT_SOLID_REACTIVE_NEXUS:
        case RGB_EFFECT_SOLID_REACTIVE_MULTINEXUS: {
            *out = _scale_color(_base_color(), RGB_AMBIENT_LEVEL);
            _overlay_pulses(pos->x, pos->y, out, false);
            break;
        }

        case RGB_EFFECT_RAINBOW_PINWHEEL: {
            uint8_t angle = _coord_angle8(pos->x, pos->y);
            uint8_t hue = (uint8_t)((s_anim_tick * 4U) + ((uint32_t)angle * 2U));
            _hsv_to_rgb(hue, 255U, 255U, out);
            break;
        }

        case RGB_EFFECT_RAINBOW_SPIRAL: {
            int32_t cx = (int32_t)RGB_MAP_SCALE * 8;
            int32_t cy = ((int32_t)s_max_row * (int32_t)RGB_MAP_SCALE) / 2;
            int32_t dx = (int32_t)pos->x - cx;
            int32_t dy = (int32_t)pos->y - cy;
            uint32_t ax = (dx < 0) ? (uint32_t)(-dx) : (uint32_t)dx;
            uint32_t ay = (dy < 0) ? (uint32_t)(-dy) : (uint32_t)dy;
            uint8_t angle = _coord_angle8(pos->x, pos->y);
            uint8_t radius = (uint8_t)(((ax + ay) * 16U) / RGB_MAP_SCALE);
            uint8_t hue = (uint8_t)((s_anim_tick * 4U) + angle + radius);
            _hsv_to_rgb(hue, 255U, 255U, out);
            break;
        }

        case RGB_EFFECT_RAINBOW_CYCLE: {
            uint8_t hue = (uint8_t)(s_anim_tick * 2U);
            _hsv_to_rgb(hue, 255U, 255U, out);
            break;
        }

        case RGB_EFFECT_PIXEL_FRACTAL: {
            uint32_t r = ((uint32_t)led * 37U) + 11U;
            uint32_t a = (s_anim_tick * (1U + (r & 3U))) + (r * 23U);
            uint32_t b = (s_anim_tick * (1U + ((r >> 2) & 3U))) + (r * 47U);
            uint8_t v = _tri_wave(a, 96U) & _tri_wave(b, 128U);
            if (v != 0U) {
                uint8_t hue = (uint8_t)((s_anim_tick * 2U) + (r * 13U));
                v = (v > 127U) ? 255U : (uint8_t)(v * 2U);
                _hsv_to_rgb(hue, 255U, v, out);
            }
            break;
        }

        case RGB_EFFECT_RGB_TEST: {
            uint8_t phase = (uint8_t)((s_anim_tick / 25U) & 3U);
            if (phase == 0U) {
                out->r = 255U;
            } else if (phase == 1U) {
                out->g = 255U;
            } else if (phase == 2U) {
                out->b = 255U;
            } else {
                out->r = 255U;
                out->g = 255U;
                out->b = 255U;
            }
            break;
        }

        case RGB_EFFECT_DUAL_BEACON: {
            uint32_t span = (uint32_t)s_max_col * RGB_MAP_SCALE;
            uint32_t sweep;
            int32_t x1;
            int32_t x2;
            int32_t px = (int32_t)pos->x;
            int32_t d1;
            int32_t d2;
            int32_t dmin;

            if (span < 2U) {
                break;
            }
            sweep = (s_anim_tick * (RGB_MAP_SCALE / 2U)) % span;
            x1 = (int32_t)sweep;
            x2 = (int32_t)span - (int32_t)sweep;
            d1 = px - x1;
            if (d1 < 0) {
                d1 = -d1;
            }
            d2 = px - x2;
            if (d2 < 0) {
                d2 = -d2;
            }
            dmin = (d1 < d2) ? d1 : d2;
            if ((uint32_t)dmin < RGB_MAP_SCALE) {
                uint8_t level = (uint8_t)(255U - ((uint32_t)dmin * 255U / RGB_MAP_SCALE));
                *out = _scale_color(_base_color(), level);
            }
            break;
        }

        case RGB_EFFECT_COLOR_WIPE_BOUNCE: {
            const uint32_t n = (uint32_t)RGB_MAP_LED_COUNT;
            uint32_t span = n + 12U;
            uint32_t period = 2U * span;
            uint32_t p = (s_anim_tick * 2U) % period;
            uint32_t head = (p < span) ? p : (period - p);
            int32_t d = (int32_t)head - (int32_t)led;

            if ((d >= 0) && (d < 12)) {
                uint8_t level = (uint8_t)(255U - ((uint32_t)d * 255U / 12U));
                uint8_t hue = (uint8_t)((s_anim_tick * 4U) + ((uint32_t)led * 3U));
                _hsv_to_rgb(hue, 255U, level, out);
            }
            break;
        }

        case RGB_EFFECT_ALPHAS_MODS: {
            uint8_t bh;
            uint8_t bs;
            uint8_t bv;

            _base_hsv(&bh, &bs, &bv);
            if (_is_alpha_key(pos->ki)) {
                *out = _base_color();
            } else {
                _hsv_to_rgb((uint8_t)(bh + s_speed), 255U, 255U, out);
            }
            break;
        }

        case RGB_EFFECT_GRADIENT_UP_DOWN: {
            uint8_t bh;
            uint8_t bs;
            uint8_t bv;
            uint8_t ny;
            uint8_t sat;
            uint8_t hue;

            _base_hsv(&bh, &bs, &bv);
            ny = _norm_y(pos->y);
            sat = (bs == 0U) ? 255U : bs;
            hue = (uint8_t)(bh + (((uint16_t)ny * s_speed) >> 9));
            _hsv_to_rgb(hue, sat, 255U, out);
            break;
        }

        case RGB_EFFECT_GRADIENT_LEFT_RIGHT: {
            uint8_t bh;
            uint8_t bs;
            uint8_t bv;
            uint8_t nx;
            uint8_t sat;
            uint8_t hue;

            _base_hsv(&bh, &bs, &bv);
            nx = _norm_x(pos->x);
            sat = (bs == 0U) ? 255U : bs;
            hue = (uint8_t)(bh + (((uint16_t)nx * s_speed) >> 9));
            _hsv_to_rgb(hue, sat, 255U, out);
            break;
        }

        case RGB_EFFECT_BAND_SAT: {
            uint8_t bh;
            uint8_t bs;
            uint8_t bv;
            uint8_t nx = _norm_x(pos->x);
            uint8_t sat = _tri_wave((uint32_t)nx + (s_anim_tick * 2U), 256U);

            _base_hsv(&bh, &bs, &bv);
            _hsv_to_rgb(bh, sat, 255U, out);
            break;
        }

        case RGB_EFFECT_BAND_VAL: {
            uint8_t bh;
            uint8_t bs;
            uint8_t bv;
            uint8_t nx = _norm_x(pos->x);
            uint8_t val = _tri_wave((uint32_t)nx + (s_anim_tick * 2U), 256U);

            _base_hsv(&bh, &bs, &bv);
            _hsv_to_rgb(bh, (bs == 0U) ? 255U : bs, val, out);
            break;
        }

        case RGB_EFFECT_BAND_PINWHEEL_SAT: {
            uint8_t bh;
            uint8_t bs;
            uint8_t bv;
            uint8_t angle = _coord_angle8(pos->x, pos->y);
            uint8_t sat = _tri_wave(((uint32_t)angle * 2U) + (s_anim_tick * 4U), 256U);

            _base_hsv(&bh, &bs, &bv);
            _hsv_to_rgb(bh, sat, 255U, out);
            break;
        }

        case RGB_EFFECT_BAND_PINWHEEL_VAL: {
            uint8_t bh;
            uint8_t bs;
            uint8_t bv;
            uint8_t angle = _coord_angle8(pos->x, pos->y);
            uint8_t val = _tri_wave(((uint32_t)angle * 2U) + (s_anim_tick * 4U), 256U);

            _base_hsv(&bh, &bs, &bv);
            _hsv_to_rgb(bh, (bs == 0U) ? 255U : bs, val, out);
            break;
        }

        case RGB_EFFECT_BAND_SPIRAL_SAT: {
            uint8_t bh;
            uint8_t bs;
            uint8_t bv;
            uint8_t phase = (uint8_t)(_coord_angle8(pos->x, pos->y) + _coord_radius8(pos->x, pos->y));
            uint8_t sat = _tri_wave((uint32_t)phase + (s_anim_tick * 4U), 256U);

            _base_hsv(&bh, &bs, &bv);
            _hsv_to_rgb(bh, sat, 255U, out);
            break;
        }

        case RGB_EFFECT_BAND_SPIRAL_VAL: {
            uint8_t bh;
            uint8_t bs;
            uint8_t bv;
            uint8_t phase = (uint8_t)(_coord_angle8(pos->x, pos->y) + _coord_radius8(pos->x, pos->y));
            uint8_t val = _tri_wave((uint32_t)phase + (s_anim_tick * 4U), 256U);

            _base_hsv(&bh, &bs, &bv);
            _hsv_to_rgb(bh, (bs == 0U) ? 255U : bs, val, out);
            break;
        }

        case RGB_EFFECT_CYCLE_LEFT_RIGHT: {
            uint8_t bh;
            uint8_t bs;
            uint8_t bv;
            uint8_t nx = _norm_x(pos->x);
            uint8_t hue;

            _base_hsv(&bh, &bs, &bv);
            hue = (uint8_t)(bh + nx + (s_anim_tick * 2U));
            _hsv_to_rgb(hue, (bs == 0U) ? 255U : bs, 255U, out);
            break;
        }

        case RGB_EFFECT_CYCLE_UP_DOWN: {
            uint8_t bh;
            uint8_t bs;
            uint8_t bv;
            uint8_t ny = _norm_y(pos->y);
            uint8_t hue;

            _base_hsv(&bh, &bs, &bv);
            hue = (uint8_t)(bh + ny + (s_anim_tick * 2U));
            _hsv_to_rgb(hue, (bs == 0U) ? 255U : bs, 255U, out);
            break;
        }

        case RGB_EFFECT_CYCLE_OUT_IN: {
            uint8_t bh;
            uint8_t bs;
            uint8_t bv;
            uint8_t radius = _coord_radius8(pos->x, pos->y);
            uint8_t hue;

            _base_hsv(&bh, &bs, &bv);
            hue = (uint8_t)(bh + radius + (s_anim_tick * 2U));
            _hsv_to_rgb(hue, (bs == 0U) ? 255U : bs, 255U, out);
            break;
        }

        case RGB_EFFECT_CYCLE_OUT_IN_DUAL: {
            uint8_t bh;
            uint8_t bs;
            uint8_t bv;
            uint8_t nx = _norm_x(pos->x);
            uint8_t ny = _norm_y(pos->y);
            uint16_t dx = (nx >= 128U) ? (uint16_t)(nx - 128U) : (uint16_t)(128U - nx);
            uint16_t dy = (ny >= 128U) ? (uint16_t)(ny - 128U) : (uint16_t)(128U - ny);
            uint8_t hue;

            _base_hsv(&bh, &bs, &bv);
            hue = (uint8_t)(bh + (uint8_t)(dx + dy) + (s_anim_tick * 2U));
            _hsv_to_rgb(hue, (bs == 0U) ? 255U : bs, 255U, out);
            break;
        }

        case RGB_EFFECT_CYCLE_PINWHEEL: {
            uint8_t bh;
            uint8_t bs;
            uint8_t bv;
            uint8_t angle = _coord_angle8(pos->x, pos->y);
            uint8_t hue;

            _base_hsv(&bh, &bs, &bv);
            hue = (uint8_t)(bh + ((uint32_t)angle * 2U) + (s_anim_tick * 4U));
            _hsv_to_rgb(hue, (bs == 0U) ? 255U : bs, 255U, out);
            break;
        }

        case RGB_EFFECT_CYCLE_SPIRAL: {
            uint8_t bh;
            uint8_t bs;
            uint8_t bv;
            uint8_t angle = _coord_angle8(pos->x, pos->y);
            uint8_t radius = _coord_radius8(pos->x, pos->y);
            uint8_t hue;

            _base_hsv(&bh, &bs, &bv);
            hue = (uint8_t)(bh + angle + radius + (s_anim_tick * 4U));
            _hsv_to_rgb(hue, (bs == 0U) ? 255U : bs, 255U, out);
            break;
        }

        case RGB_EFFECT_RAINBOW_BEACON: {
            uint8_t angle = _coord_angle8(pos->x, pos->y);
            uint8_t radius = _coord_radius8(pos->x, pos->y);
            uint8_t hue = (uint8_t)(((uint32_t)angle * 3U) + (radius >> 1) + (s_anim_tick * 4U));
            _hsv_to_rgb(hue, 255U, 255U, out);
            break;
        }

        case RGB_EFFECT_RAINBOW_PINWHEELS: {
            int32_t cx = ((int32_t)s_max_col * (int32_t)RGB_MAP_SCALE) / 2;
            uint8_t angle = _coord_angle8(pos->x, pos->y);
            uint8_t hue;
            if ((int32_t)pos->x >= cx) {
                angle = (uint8_t)(256U - angle);
            }
            hue = (uint8_t)(((uint32_t)angle * 2U) + (s_anim_tick * 4U));
            _hsv_to_rgb(hue, 255U, 255U, out);
            break;
        }

        case RGB_EFFECT_FLOWER_BLOOMING: {
            uint32_t cx = ((uint32_t)s_max_col * RGB_MAP_SCALE) / 2U;
            uint8_t nx = _norm_x(pos->x);
            uint8_t phase = ((uint32_t)pos->x < cx) ? nx : (uint8_t)(255U - nx);
            uint8_t hue = (uint8_t)(((uint32_t)phase * 2U) + (s_anim_tick * 4U));
            _hsv_to_rgb(hue, 255U, 255U, out);
            break;
        }

        case RGB_EFFECT_RAINDROPS:
        case RGB_EFFECT_JELLYBEAN_RAINDROPS: {
            uint8_t heat = s_star_heat[led];
            if (heat != 0U) {
                _hsv_to_rgb(s_star_hue[led], s_drop_sat[led], heat, out);
            }
            break;
        }

        case RGB_EFFECT_HUE_BREATHING: {
            uint8_t bh;
            uint8_t bs;
            uint8_t bv;
            uint8_t wave = _tri_wave(s_anim_tick, 150U);

            _base_hsv(&bh, &bs, &bv);
            _hsv_to_rgb((uint8_t)(bh + (wave >> 3)), (bs == 0U) ? 255U : bs, 255U, out);
            break;
        }

        case RGB_EFFECT_HUE_PENDULUM: {
            uint8_t bh;
            uint8_t bs;
            uint8_t bv;
            uint8_t nx = _norm_x(pos->x);
            uint8_t wave = _tri_wave(s_anim_tick, 150U);
            uint8_t shift = (uint8_t)(((uint16_t)wave * nx) >> 11);

            _base_hsv(&bh, &bs, &bv);
            _hsv_to_rgb((uint8_t)(bh + shift), (bs == 0U) ? 255U : bs, 255U, out);
            break;
        }

        case RGB_EFFECT_HUE_WAVE: {
            uint8_t bh;
            uint8_t bs;
            uint8_t bv;
            uint8_t nx = _norm_x(pos->x);
            uint8_t wave = _tri_wave(((uint32_t)nx * 2U) + (s_anim_tick * 3U), 256U);
            uint8_t shift = (uint8_t)(wave >> 4);

            _base_hsv(&bh, &bs, &bv);
            _hsv_to_rgb((uint8_t)(bh + shift), (bs == 0U) ? 255U : bs, 255U, out);
            break;
        }

        case RGB_EFFECT_PIXEL_FLOW: {
            uint8_t wave = _tri_wave(((uint32_t)led * 5U) + (s_anim_tick * 2U), 96U);
            uint8_t hue = (uint8_t)(((uint32_t)led * 73U) + (s_anim_tick >> 1));
            _hsv_to_rgb(hue, 255U, wave, out);
            break;
        }

        case RGB_EFFECT_SOLID_REACTIVE: {
            uint8_t heat = s_heat[led];
            if (heat == 0U) {
                *out = _base_color();
            } else {
                uint8_t bh;
                uint8_t bs;
                uint8_t bv;

                _base_hsv(&bh, &bs, &bv);
                _hsv_to_rgb((uint8_t)(bh + (heat >> 2)), (bs == 0U) ? 255U : bs, 255U, out);
            }
            break;
        }

        case RGB_EFFECT_STARLIGHT_SMOOTH: {
            uint32_t period = 128U + ((uint32_t)(led & 7U) * 16U);
            uint8_t wave = _tri_wave(s_anim_tick + ((uint32_t)led * 37U), period);
            *out = _scale_color(_base_color(), wave);
            break;
        }

        case RGB_EFFECT_STARLIGHT_DUAL_HUE: {
            uint8_t heat = s_star_heat[led];
            if (heat != 0U) {
                uint8_t bh;
                uint8_t bs;
                uint8_t bv;
                uint8_t off = (uint8_t)(((uint16_t)s_star_hue[led] * 61U) >> 8);
                int16_t hue;

                _base_hsv(&bh, &bs, &bv);
                hue = (int16_t)bh + (int16_t)off - 30;
                if (hue < 0) {
                    hue += 256;
                }
                _hsv_to_rgb((uint8_t)hue, (bs == 0U) ? 255U : bs, heat, out);
            }
            break;
        }

        case RGB_EFFECT_STARLIGHT_DUAL_SAT: {
            uint8_t heat = s_star_heat[led];
            if (heat != 0U) {
                uint8_t bh;
                uint8_t bs;
                uint8_t bv;
                uint8_t off = (uint8_t)(((uint16_t)s_star_hue[led] * 61U) >> 8);
                int16_t sat;

                _base_hsv(&bh, &bs, &bv);
                sat = (int16_t)((bs == 0U) ? 255U : bs) + (int16_t)off - 30;
                if (sat < 0) {
                    sat = 0;
                } else if (sat > 255) {
                    sat = 255;
                }
                _hsv_to_rgb(bh, (uint8_t)sat, heat, out);
            }
            break;
        }

        case RGB_EFFECT_RIVERFLOW: {
            uint8_t nx = _norm_x(pos->x);
            uint32_t phase = s_anim_tick + (((uint32_t)nx * 100U) / 255U);
            uint8_t wave = _tri_wave(phase, 150U);
            *out = _scale_color(_base_color(), wave);
            break;
        }

        case RGB_EFFECT_SNAKE: {
            const uint32_t n = (uint32_t)RGB_MAP_LED_COUNT;
            uint32_t span = (n > 1U) ? (n - 1U) : 1U;
            uint32_t period = 2U * span;
            uint32_t q = (s_anim_tick / 2U) % period;
            int32_t head = (q < span) ? (int32_t)q : (int32_t)(period - q);
            int32_t d = head - (int32_t)led;

            if ((d >= 0) && (d < 4)) {
                uint8_t level = (uint8_t)(255U - ((uint32_t)d * 200U / 4U));
                *out = _scale_color(_base_color(), level);
            }
            break;
        }

        default:
            break;
    }
}

static hpm_stat_t _render_frame(void)
{
    uint8_t brightness = rotaomc_read_relaxed(s_brightness);
    uint8_t led;

    for (led = 0U; led < RGB_MAP_LED_COUNT; led++) {
        rgb_color_t c;

        _render_led(led, &c);
        drv_ws2812_set_pixel(led,
                             _scale8(c.r, brightness),
                             _scale8(c.g, brightness),
                             _scale8(c.b, brightness));
    }

    return drv_ws2812_show();
}

static void _apply_mode_request(void)
{
    uint8_t req = (uint8_t)rotaomc_swap(s_mode_req, 0U);

    if (req == 0U) {
        return;
    }
    if ((uint8_t)(req - 1U) != rotaomc_read_relaxed(s_mode)) {
        rotaomc_write(s_mode, (uint8_t)(req - 1U));
        _reset_effect_state();
    }
}

static uint8_t _advance_clock(void)
{
    uint8_t speed = rotaomc_read_relaxed(s_speed);
    uint32_t now;
    uint32_t dt;

    s_clock_acc += (uint32_t)speed * 2U;
    now = s_clock_acc >> 8;
    dt = now - s_clock_last;
    s_clock_last = now;
    if (dt > 4U) {
        dt = 4U;
    }
    s_anim_tick += dt;
    return (uint8_t)dt;
}

static void _thread_entry_rgb(void *arg)
{
    (void)arg;
    for (;;) {
        uint8_t steps;
        uint8_t i;

        vTaskDelay(pdMS_TO_TICKS(RGB_EFFECT_TICK_MS));

        _apply_mode_request();
        steps = _advance_clock();
        _scan_keys();
        for (i = 0U; i < steps; i++) {
            _update_state();
        }
        (void)_render_frame();
    }
}

rotsta_t rgb_effect_init(void)
{
    uint8_t ki;

    for (ki = 0U; ki < KBD_KEY_MAX; ki++) {
        rotaomc_write(s_key_down[ki], 0U);
        rotaomc_write(s_key_seq[ki], 0U);
    }
    rotaomc_write(s_mode, (uint8_t)RGB_EFFECT_DEFAULT_MODE);
    rotaomc_write(s_mode_want, (uint8_t)RGB_EFFECT_DEFAULT_MODE);
    rotaomc_write(s_mode_req, 0U);
    rotaomc_write(s_brightness, (uint8_t)RGB_EFFECT_DEFAULT_BRIGHTNESS);
    rotaomc_write(s_speed, (uint8_t)RGB_EFFECT_DEFAULT_SPEED);
    rotaomc_write(s_color_packed, 0x00FFFFFFUL);
    s_rand = 0x2545F491UL;

    _build_map_extents();
    _reset_effect_state();

    /* 首帧失败（例如刚上电功率未稳定）不影响启动，灯效线程会继续刷新 */
    (void)_render_frame();

    if (s_task == NULL) {
        if (xTaskCreate(_thread_entry_rgb, "thread_rgb", THREAD_STACK_RGB, NULL, THREAD_PRIORITY_RGB, &s_task) != pdPASS) {
            s_task = NULL;
            printf(TAG "thread create failed\r\n");
            return rotsta_fail;
        }
    }

    return rotsta_success;
}

void rgb_effect_set_mode(rgb_effect_id_t mode)
{
    if ((uint32_t)mode >= (uint32_t)RGB_EFFECT_COUNT) {
        return;
    }
    rotaomc_write(s_mode_want, (uint8_t)mode);
    rotaomc_write(s_mode_req, (uint8_t)((uint32_t)mode + 1U));
}

rgb_effect_id_t rgb_effect_get_mode(void)
{
    return (rgb_effect_id_t)rotaomc_read_relaxed(s_mode_want);
}

void rgb_effect_step_mode(int8_t step)
{
    int32_t count = (int32_t)RGB_EFFECT_COUNT;
    int32_t cur = (int32_t)rotaomc_read_relaxed(s_mode_want);
    int32_t next = (cur + (int32_t)step) % count;

    if (next < 0) {
        next += count;
    }
    rgb_effect_set_mode((rgb_effect_id_t)next);
}

void rgb_effect_next_mode(void)
{
    rgb_effect_step_mode(1);
}

void rgb_effect_prev_mode(void)
{
    rgb_effect_step_mode(-1);
}

const char *rgb_effect_name(rgb_effect_id_t mode)
{
    if ((uint32_t)mode >= (uint32_t)RGB_EFFECT_COUNT) {
        return "unknown";
    }
    return s_effects[(uint8_t)mode].name;
}

const char *rgb_effect_category_name(rgb_effect_category_t category)
{
    if (category == RGB_EFFECT_CATEGORY_RGBLIGHT) {
        return "rgblight";
    }
    if (category == RGB_EFFECT_CATEGORY_MATRIX) {
        return "rgb_matrix";
    }
    return "unknown";
}

rgb_effect_category_t rgb_effect_get_category(rgb_effect_id_t mode)
{
    if ((uint32_t)mode >= (uint32_t)RGB_EFFECT_COUNT) {
        return RGB_EFFECT_CATEGORY_COUNT;
    }
    return s_effects[(uint8_t)mode].category;
}

uint8_t rgb_effect_category_count(rgb_effect_category_t category)
{
    uint8_t mode;
    uint8_t count = 0U;

    for (mode = 0U; mode < (uint8_t)RGB_EFFECT_COUNT; mode++) {
        if (s_effects[mode].category == category) {
            count++;
        }
    }
    return count;
}

rgb_effect_id_t rgb_effect_category_mode_at(rgb_effect_category_t category, uint8_t index)
{
    uint8_t mode;

    for (mode = 0U; mode < (uint8_t)RGB_EFFECT_COUNT; mode++) {
        if (s_effects[mode].category == category) {
            if (index == 0U) {
                return (rgb_effect_id_t)mode;
            }
            index--;
        }
    }
    return RGB_EFFECT_COUNT;
}

void rgb_effect_set_brightness(uint8_t level)
{
    rotaomc_write(s_brightness, level);
}

uint8_t rgb_effect_get_brightness(void)
{
    return rotaomc_read_relaxed(s_brightness);
}

void rgb_effect_set_speed(uint8_t speed)
{
    rotaomc_write(s_speed, speed);
}

uint8_t rgb_effect_get_speed(void)
{
    return rotaomc_read_relaxed(s_speed);
}

void rgb_effect_set_color(rgb_color_t color)
{
    uint32_t v = ((uint32_t)color.r << 16) | ((uint32_t)color.g << 8) | (uint32_t)color.b;

    rotaomc_write(s_color_packed, v);
}

rgb_color_t rgb_effect_get_color(void)
{
    return _base_color();
}

void rgb_effect_set_hsv(uint8_t hue, uint8_t saturation, uint8_t value)
{
    rgb_color_t color;

    _hsv_to_rgb(hue, saturation, value, &color);
    rgb_effect_set_color(color);
}

void rgb_effect_key_event(uint8_t ki, bool pressed)
{
    if (ki >= KBD_KEY_MAX) {
        return;
    }

    if (pressed) {
        rotaomc_write(s_key_down[ki], 1U);
        (void)rotaomc_inc(s_key_seq[ki]);
    } else {
        rotaomc_write(s_key_down[ki], 0U);
    }
}
