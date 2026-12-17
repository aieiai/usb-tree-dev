#ifndef RGB_TABLE_H
#define RGB_TABLE_H

#include <stdint.h>

#include "kbd_config.h"

/* 灯珠数量（与 WS2812 驱动缓冲区长度一致） */
#define RGB_MAP_LED_COUNT   (KBD_RGB_MAX)
/* 该灯珠没有绑定按键（例如底部氛围灯、侧灯） */
#define RGB_MAP_NO_KEY      (0xFFU)

/*
 * 1u（一个标准键宽）对应的内部坐标单位数。
 *
 * 必须为 8 以上 2 的幂，例如 8 / 16 / 32 / 64 / 128 / 256 / 512 / 1024。
 * 坐标表与灯效算法都按这个宏换算，换刻度时只需要同步用
 * script/rgb_map_gen.py 重新生成各配列的 rgb_map.c。
 *
 * 256 时 1 单位约 74.4um（按 1u = 19050um），int16_t 可覆盖约 128u
 * 宽的键盘，足够常规配列，同时留出了远超 1/8u 的精度。
 */
#ifndef RGB_MAP_SCALE
#define RGB_MAP_SCALE       (256U)
#endif

#if (RGB_MAP_SCALE < 8U) || ((RGB_MAP_SCALE & (RGB_MAP_SCALE - 1U)) != 0U)
#error "RGB_MAP_SCALE must be a power of two and >= 8"
#endif

/*
 * 每颗灯珠的物理位置表（由各 product/<配列>/rgb_map.c 提供）。
 * 数组下标就是灯珠在 WS2812 串联链上的序号。
 *
 * 坐标单位：1 / RGB_MAP_SCALE 键宽（1u = RGB_MAP_SCALE），原点在键盘左上角，
 * X 向右，Y 向下。
 * 举例（RGB_MAP_SCALE = 256）：
 *   - 第 0 行第 0 列的 1u 键中心为 (128, 128)；
 *   - 底行 1.25u Ctrl 中心为 (160, 1408)。
 * 物理坐标换算内部单位请使用 script/rgb_map_gen.py。
 */
typedef struct {
    uint8_t ki;     /* 对应按键索引；RGB_MAP_NO_KEY 表示无按键 */
    int16_t x;      /* 物理 X 坐标，单位 1 / RGB_MAP_SCALE u */
    int16_t y;      /* 物理 Y 坐标，单位 1 / RGB_MAP_SCALE u */
} rgb_led_pos_t;


/* 查找按键对应的灯珠序号，找不到返回 -1 */
int8_t rgbmap_get_kl_pos(uint8_t ki);
const rgb_led_pos_t *rgbmap_get_table(uint8_t li);


#endif
