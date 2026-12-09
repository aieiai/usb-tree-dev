#ifndef KEYCALIB_H
#define KEYCALIB_H

#include <stdbool.h>
#include <stdint.h>
#include "rotsta.h"
#include "kbd_config.h"
#include "keymagnet.h"


/* Reported by the Rot-CC calibration status command. */
enum {
    KCAL_STA_STOP = 0x80,
    KCAL_STA_START,
    KCAL_STA_FINISH,
};

#define KCALIB_SENSOR_FREQ_DFT  (50U)
#define KCALIB_SENSOR_FREQ_MIN  (50U)
#define KCALIB_SENSOR_FREQ_MAX  (1000000 / KBD_DT)

typedef struct {
    keymag_lmt_t acc[KBD_KEY_MAX];
    uint32_t top_sum[KBD_KEY_MAX]; /* 顶部观察窗口内的读数累加，用于求平均 */
    uint8_t  top_lck[(KBD_KEY_MAX + 7U) / 8U]; /* 每 bit 表示对应按键的顶部值是否已锁定 */
    uint8_t  finish_bit[(KBD_KEY_MAX + 7U) / 8U]; /* 每 bit 表示对应按键本次采样量程是否已达标 */
    uint16_t cal_frames;           /* 校准开始后累计采样点数，用于顶部观察窗口 */
    uint16_t cal_cnt;              /* 校准采样分频计数：每 _CAL_DIV 帧采样一次 */
    uint16_t *frame;
    uint8_t sta;
    volatile uint8_t  busy;     /* 1: 校准或 sensor 上报至少有一个开启 */
    volatile uint8_t  rpt_en;   /* sensor data upload switch */
    volatile uint8_t  rpt_ty;   /* sensor_data_t.dat_ty: which format to upload */
    volatile uint16_t rpt_freq; /* unit: Hz */
    volatile uint16_t rpt_div;  /* frames per report: ceil(8000 / rpt_freq) */
    volatile uint16_t rpt_cnt;  /* frame counter inside the current period */

    uint64_t ntf_tick;

    uint32_t rpt_time;
    uint32_t cal_time;
    uint32_t ntf_time;
    uint32_t ntf_time_max;


} __attribute__((aligned(4))) keycal_sta_t;

extern keycal_sta_t g_keycal_sta;

rotsta_t keycal_init(void);

/* 0x81 starts sampling, 0x80 stops and commits the collected range. */
rotsta_t keycal_set_status(uint8_t sta);

/* Sensor data upload, independent of the manual calibration session. */
rotsta_t keycal_sensor_report_set(uint8_t en, uint8_t data_ty);
rotsta_t keycal_sensor_freq_set(uint16_t freq);

/* Core thread copies one data frame per key and notifies the calibration task. */
void keycal_fetch_notify(uint16_t *p_buf);

#define _keycal_get_state()     (g_keycal_sta.sta)

/* True while the calibration thread is collecting samples. */
#define _keycal_active()        (g_keycal_sta.sta == KCAL_STA_START)

/* True while calibration or sensor upload needs data frames. */
#define _keycal_busy()          (g_keycal_sta.busy != 0U)


#endif  /* KEYCALIB_H */
