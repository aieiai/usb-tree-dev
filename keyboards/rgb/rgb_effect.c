#include "rgb_effect.h"
#include "rgb_map.h"
#include "drv_ws2812.h"

#include "kbd_config.h"
#include "rotatomic.h"

#include "FreeRTOS.h"
#include "task.h"
#include "os_config.h"

#include <stdio.h>
#include <string.h>

#define TAG "rgb_fx: "

#define RGB_EFFECT_TICK_MS      (20U)

#define RGB_HEAT_DECAY          (12U)
#define RGB_CROSS_DECAY         (8U)
#define RGB_STAR_DECAY          (10U)
#define RGB_AMBIENT_LEVEL       (32U)

#define RGB_PULSE_MAX           (8U)
#define RGB_PULSE_RIPPLE_LIFE   (32U)
#define RGB_PULSE_SPLASH_LIFE   (16U)

/* 按键物理位置（行内按键按从左到右排列，key map 也是按行顺序编号） */
#if (KBD_KEY_MAX == 80)
static const uint8_t s_row_len[] = {14U, 15U, 15U, 14U, 13U, 9U};
#elif (KBD_KEY_MAX == 68)
static const uint8_t s_row_len[] = {15U, 15U, 14U, 14U, 10U};
#elif (KBD_KEY_MAX == 42)
static const uint8_t s_row_len[] = {12U, 11U, 11U, 8U};
#else
static const uint8_t s_row_len[] = {KBD_KEY_MAX};
#endif
#define RGB_KEY_ROWS ((uint8_t)(sizeof(s_row_len) / sizeof(s_row_len[0])))

typedef struct {
    uint8_t active;
    uint8_t center_row;
    uint8_t center_col;
    uint8_t age;
    uint8_t life;
    rgb_color_t color;
} rgb_pulse_t;

static volatile uint8_t s_mode = (uint8_t)RGB_EFFECT_DEFAULT_MODE;
static volatile uint8_t s_mode_req;
static volatile uint8_t s_brightness = (uint8_t)RGB_EFFECT_DEFAULT_BRIGHTNESS;
static volatile uint32_t s_color_packed = 0x00FFFFFFUL; /* r<<16 | g<<8 | b */

static uint32_t s_tick;
static uint8_t s_key_row[KBD_KEY_MAX];
static uint8_t s_key_col[KBD_KEY_MAX];

static volatile uint8_t s_key_down[KBD_KEY_MAX];
static volatile uint32_t s_key_seq[KBD_KEY_MAX];
static uint32_t s_seen_seq[KBD_KEY_MAX];

static uint8_t s_heat[KBD_KEY_MAX];
static uint8_t s_row_timer[KBD_KEY_MAX];
static uint8_t s_col_timer[KBD_KEY_MAX];

static uint8_t s_star_heat[KBD_RGB_MAX];
static uint8_t s_star_hue[KBD_RGB_MAX];
static uint32_t s_rand = 0x2545F491UL;

static rgb_pulse_t s_pulses[RGB_PULSE_MAX];
static TaskHandle_t s_task;

static const char *const s_names[RGB_EFFECT_COUNT] = {
    "solid",
    "breathing",
    "rainbow",
    "color_wipe",
    "knight_rider",
    "starlight",
    "digital_rain",
    "reactive_simple",
    "reactive_ripple",
    "reactive_splash",
    "reactive_cross",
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

static bool _calc_key_rc(uint8_t ki, uint8_t *row, uint8_t *col)
{
    uint16_t remain = ki;
    uint8_t r;

    for (r = 0U; r < RGB_KEY_ROWS; r++) {
        if (remain < s_row_len[r]) {
            *row = r;
            *col = (uint8_t)remain;
            return true;
        }
        remain = (uint16_t)(remain - s_row_len[r]);
    }
    return false;
}

static void _build_key_positions(void)
{
    uint8_t ki;

    for (ki = 0U; ki < KBD_KEY_MAX; ki++) {
        uint8_t row = 0U;
        uint8_t col = 0U;

        if (!_calc_key_rc(ki, &row, &col)) {
            row = (uint8_t)(RGB_KEY_ROWS - 1U);
        }
        s_key_row[ki] = row;
        s_key_col[ki] = col;
    }
}

static void _reset_effect_state(void)
{
    uint8_t ki;

    s_tick = 0U;
    memset(s_heat, 0, sizeof(s_heat));
    memset(s_row_timer, 0, sizeof(s_row_timer));
    memset(s_col_timer, 0, sizeof(s_col_timer));
    memset(s_star_heat, 0, sizeof(s_star_heat));
    memset(s_star_hue, 0, sizeof(s_star_hue));
    memset(s_pulses, 0, sizeof(s_pulses));

    for (ki = 0U; ki < KBD_KEY_MAX; ki++) {
        s_seen_seq[ki] = rotaomc_read_relaxed(s_key_seq[ki]);
    }
}

static void _spawn_pulse(uint8_t ki)
{
    uint8_t i;
    int8_t slot = -1;
    uint8_t oldest = 0U;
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
    p->center_row = s_key_row[ki];
    p->center_col = s_key_col[ki];
    p->age = 0U;
    p->life = (rotaomc_read_relaxed(s_mode) == (uint8_t)RGB_EFFECT_REACTIVE_RIPPLE)
                  ? RGB_PULSE_RIPPLE_LIFE
                  : RGB_PULSE_SPLASH_LIFE;

    if (rotaomc_read_relaxed(s_mode) == (uint8_t)RGB_EFFECT_REACTIVE_RIPPLE) {
        hue = (uint8_t)(((uint32_t)ki * 255U / (uint32_t)KBD_KEY_MAX) + (s_tick * 4U));
    } else {
        hue = (uint8_t)(_rand32() >> 24);
    }
    _hsv_to_rgb(hue, 240U, 255U, &p->color);
}

static void _scan_keys(void)
{
    uint8_t mode = rotaomc_read_relaxed(s_mode);
    uint8_t ki;

    for (ki = 0U; ki < KBD_KEY_MAX; ki++) {
        uint32_t seq = rotaomc_read_relaxed(s_key_seq[ki]);
        bool down = (rotaomc_read_relaxed(s_key_down[ki]) != 0U);

        if (seq != s_seen_seq[ki]) {
            s_seen_seq[ki] = seq;

            if ((mode == (uint8_t)RGB_EFFECT_REACTIVE_SIMPLE) ||
                (mode == (uint8_t)RGB_EFFECT_REACTIVE_CROSS)) {
                s_heat[ki] = 255U;
            }
            if ((mode == (uint8_t)RGB_EFFECT_REACTIVE_RIPPLE) ||
                (mode == (uint8_t)RGB_EFFECT_REACTIVE_SPLASH)) {
                _spawn_pulse(ki);
            }
            if (mode == (uint8_t)RGB_EFFECT_REACTIVE_CROSS) {
                s_row_timer[s_key_row[ki]] = 255U;
                s_col_timer[s_key_col[ki]] = 255U;
            }
        }

        if (down && ((mode == (uint8_t)RGB_EFFECT_REACTIVE_SIMPLE) ||
                     (mode == (uint8_t)RGB_EFFECT_REACTIVE_CROSS))) {
            s_heat[ki] = 255U;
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
            for (i = 0U; i < KBD_KEY_MAX; i++) {
                bool down = (rotaomc_read_relaxed(s_key_down[i]) != 0U);
                if (!down) {
                    if (s_heat[i] > RGB_HEAT_DECAY) {
                        s_heat[i] = (uint8_t)(s_heat[i] - RGB_HEAT_DECAY);
                    } else {
                        s_heat[i] = 0U;
                    }
                }
            }
            if (mode == (uint8_t)RGB_EFFECT_REACTIVE_CROSS) {
                for (i = 0U; i < KBD_KEY_MAX; i++) {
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
            for (i = 0U; i < RGB_PULSE_MAX; i++) {
                if (s_pulses[i].active != 0U) {
                    s_pulses[i].age++;
                    if (s_pulses[i].age >= s_pulses[i].life) {
                        s_pulses[i].active = 0U;
                    }
                }
            }
            break;

        case RGB_EFFECT_STARLIGHT:
            for (i = 0U; i < KBD_RGB_MAX; i++) {
                if (s_star_heat[i] > RGB_STAR_DECAY) {
                    s_star_heat[i] = (uint8_t)(s_star_heat[i] - RGB_STAR_DECAY);
                } else {
                    s_star_heat[i] = 0U;
                }
            }
            if ((_rand32() & 3U) == 0U) {
                uint32_t r = _rand32();
                uint8_t idx = (uint8_t)(r % KBD_RGB_MAX);
                s_star_heat[idx] = (uint8_t)(200U + ((r >> 8) & 0x37U));
                s_star_hue[idx] = (uint8_t)(r >> 16);
            }
            break;

        default:
            break;
    }
}

static void _overlay_pulses(uint8_t ki, rgb_color_t *out, bool ring)
{
    uint8_t i;
    int32_t col = (int32_t)s_key_col[ki];
    int32_t row = (int32_t)s_key_row[ki];

    for (i = 0U; i < RGB_PULSE_MAX; i++) {
        const rgb_pulse_t *p = &s_pulses[i];
        int32_t dx;
        int32_t dy;
        uint32_t d2;

        if (p->active == 0U) {
            continue;
        }
        dx = col - (int32_t)p->center_col;
        dy = row - (int32_t)p->center_row;
        d2 = (uint32_t)(dx * dx) + (uint32_t)(dy * dy);

        if (ring) {
            uint32_t outer = (uint32_t)p->age * 128U;
            uint32_t inner = (outer > 320U) ? (outer - 320U) : 0U;
            uint32_t d2q = d2 << 16;

            if ((d2q <= (outer * outer)) && (d2q >= (inner * inner))) {
                uint8_t fade = (uint8_t)(255U - ((uint32_t)p->age * 255U / p->life));
                _color_add(out, &p->color, fade);
            }
        } else if (d2 < 16U) {
            uint32_t level = ((16U - d2) * 255U) / 16U;
            uint32_t fade = 255U - ((uint32_t)p->age * 255U / p->life);
            uint8_t scale = (uint8_t)((level * fade) >> 8);
            _color_add(out, &p->color, scale);
        }
    }
}

static void _render_key(uint8_t ki, rgb_color_t *out)
{
    uint8_t mode = rotaomc_read_relaxed(s_mode);
    uint8_t row = s_key_row[ki];
    uint8_t col = s_key_col[ki];
    int16_t led = (int16_t)rgb_get_kl_pos(ki);

    out->r = 0U;
    out->g = 0U;
    out->b = 0U;

    switch (mode) {
        case RGB_EFFECT_SOLID:
            *out = _base_color();
            break;

        case RGB_EFFECT_BREATHING: {
            uint8_t level = _tri_wave(s_tick, 150U);
            *out = _scale_color(_base_color(), level);
            break;
        }

        case RGB_EFFECT_RAINBOW: {
            uint8_t hue = (uint8_t)((s_tick * 4U) + ((uint32_t)col * 16U) + ((uint32_t)row * 10U));
            _hsv_to_rgb(hue, 255U, 255U, out);
            break;
        }

        case RGB_EFFECT_COLOR_WIPE: {
            uint32_t head = (s_tick * 2U) % ((uint32_t)KBD_RGB_MAX + 12U);
            if (led >= 0) {
                int32_t d = (int32_t)head - (int32_t)led;
                if ((d >= 0) && (d < 12)) {
                    uint8_t level = (uint8_t)(255U - ((uint32_t)d * 255U / 12U));
                    uint8_t hue = (uint8_t)((s_tick * 4U) + ((uint32_t)led * 3U));
                    _hsv_to_rgb(hue, 255U, level, out);
                }
            }
            break;
        }

        case RGB_EFFECT_KNIGHT_RIDER: {
            const uint32_t n = (uint32_t)KBD_RGB_MAX;
            uint32_t span = 2U * (n - 1U);
            uint32_t q;
            int32_t lead;
            int32_t dir;
            int32_t d;

            if (led < 0) {
                break;
            }
            q = s_tick % span;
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
            if (led >= 0) {
                uint8_t heat = s_star_heat[(uint16_t)led];
                if (heat != 0U) {
                    _hsv_to_rgb(s_star_hue[(uint16_t)led], 128U, heat, out);
                }
            }
            break;
        }

        case RGB_EFFECT_DIGITAL_RAIN: {
            uint32_t head = ((s_tick / 3U) + ((uint32_t)col * 5U)) % ((uint32_t)RGB_KEY_ROWS + 6U);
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
            uint8_t heat = s_heat[ki];
            if (heat != 0U) {
                *out = _scale_color(_base_color(), heat);
            }
            break;
        }

        case RGB_EFFECT_REACTIVE_RIPPLE: {
            *out = _scale_color(_base_color(), RGB_AMBIENT_LEVEL);
            _overlay_pulses(ki, out, true);
            break;
        }

        case RGB_EFFECT_REACTIVE_SPLASH: {
            *out = _scale_color(_base_color(), RGB_AMBIENT_LEVEL);
            _overlay_pulses(ki, out, false);
            break;
        }

        case RGB_EFFECT_REACTIVE_CROSS: {
            uint8_t level = s_row_timer[row];
            if (s_col_timer[col] > level) {
                level = s_col_timer[col];
            }
            if (s_heat[ki] > level) {
                level = s_heat[ki];
            }
            if (level != 0U) {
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
    uint8_t ki;

    for (ki = 0U; ki < KBD_KEY_MAX; ki++) {
        int16_t led = (int16_t)rgb_get_kl_pos(ki);
        rgb_color_t c;

        if ((led < 0) || (led >= (int16_t)KBD_RGB_MAX)) {
            continue;
        }
        _render_key(ki, &c);
        drv_ws2812_set_pixel((uint16_t)led,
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

static void _thread_entry_rgb(void *arg)
{
    (void)arg;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(RGB_EFFECT_TICK_MS));

        _apply_mode_request();
        s_tick++;
        _scan_keys();
        _update_state();
        (void)_render_frame();
    }
}

rotsta_t rgb_effect_init(void)
{
    uint8_t ki;

    for (ki = 0U; ki < KBD_KEY_MAX; ki++) {
        rotaomc_write(s_key_down[ki], 0U);
        rotaomc_write(s_key_seq[ki], 0U);
        s_seen_seq[ki] = 0U;
    }
    rotaomc_write(s_mode, (uint8_t)RGB_EFFECT_DEFAULT_MODE);
    rotaomc_write(s_mode_req, 0U);
    rotaomc_write(s_brightness, (uint8_t)RGB_EFFECT_DEFAULT_BRIGHTNESS);
    rotaomc_write(s_color_packed, 0x00FFFFFFUL);
    s_rand = 0x2545F491UL;

    _build_key_positions();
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
    rotaomc_write(s_mode_req, (uint8_t)((uint32_t)mode + 1U));
}

rgb_effect_id_t rgb_effect_get_mode(void)
{
    return (rgb_effect_id_t)rotaomc_read_relaxed(s_mode);
}

void rgb_effect_next_mode(void)
{
    uint8_t cur = rotaomc_read_relaxed(s_mode);

    rgb_effect_set_mode((rgb_effect_id_t)(((uint32_t)cur + 1U) % (uint32_t)RGB_EFFECT_COUNT));
}

const char *rgb_effect_name(rgb_effect_id_t mode)
{
    if ((uint32_t)mode >= (uint32_t)RGB_EFFECT_COUNT) {
        return "unknown";
    }
    return s_names[(uint8_t)mode];
}

void rgb_effect_set_brightness(uint8_t level)
{
    rotaomc_write(s_brightness, level);
}

uint8_t rgb_effect_get_brightness(void)
{
    return rotaomc_read_relaxed(s_brightness);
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
