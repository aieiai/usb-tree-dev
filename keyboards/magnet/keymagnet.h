#ifndef KEY_MAGNET_H
#define KEY_MAGNET_H

#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include "rotsta.h"
#include "kbd_config.h"


#define MAGIC_OBMAG 0x47414D5FU /* "_MAG" */
#define OBMAG_VER   0U

#define KEYMAG_EXP_DIST (-9999.99f)


typedef union {
    uint32_t buf;
    struct { uint16_t top; uint16_t bot; };
    struct { uint16_t max; uint16_t min; };
} __attribute__((aligned(4))) keymag_lmt_t;

typedef struct {
    uint32_t magic;
    uint32_t crc32;
    uint32_t version;
    uint8_t  name[32];
    keymag_lmt_t lmt[KBD_KEY_MAX];
} __attribute__((aligned(4))) keymag_cal_t;

typedef struct {
    keymag_cal_t cal;
    keymag_cal_t cal_bak;
} obmag_t;

typedef struct {
    float k;
    float b;
} keymag_t;


extern obmag_t g_obmag;
extern keymag_t g_keymag[KBD_KEY_MAX];


rotsta_t obmag_db_register(void);
rotsta_t keymag_init(void);
bool     keymag_lmt_valid(const keymag_lmt_t *p_lmt);
void     keymag_update_factor(uint8_t ki);


/**
 * @brief:  Convert the point location to the distance from the top of the key to the bottom.
 * @param:  The index of the key.
 * @param:  The point location to convert.
 * @return: The distance from the top of the key to the bottom in um.
 *
 *          The distance is calculated by the following formula.
 *          distance = (point - b) / k
 *          where b is the y-intercept of the line and k is the slope of the line.
 *          The line is defined by the key's attribute, such as the top and bottom values.
 */

#define  _keymag_du2pt(p_evt, p_mag, dum)   ((uint16_t)(((p_mag)->k / (((const keyaxis_para_t *)((p_evt)->axis))->t2h_dst - (dum))) + (p_mag)->b))
#define  _keymag_pt2du(p_evt, p_mag)        ((p_evt)->d = (((const keyaxis_para_t *)((p_evt)->axis))->t2h_dst - ((p_mag)->k / ((float)((p_evt)->v) - (p_mag)->b))))
#define  _keymag_pt2du_lmt(p_evt, p_mag)    (_keymag_pt2du(p_evt, p_mag), (p_evt)->d = ((p_evt)->d > (KAXIS_STROKE_MAX * 1.1f)) ? (KEYMAG_EXP_DIST) : (p_evt)->d)

#endif  /* KEY_MAGNET_H */
