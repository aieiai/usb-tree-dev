#include "keycalib.h"
#include "keyprop.h"
#include "keyevt.h"
#include "db.h"
#include "rotcc_proto.h"

#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "os_config.h"
#include "hpm_csr_drv.h"

extern uint32_t core_freq_mhz;      /* keycore.c 里初始化，mcycle -> us 用 */


#define TAG "keycalib: "

static TaskHandle_t thread_handle_calib = NULL;
/*
 * One report period: pack all keys into as few frames as the CC endpoint allows.
 * The period itself does not depend on calibration.
 */
#define KCALIB_ALL_KEYS_FIT ((uint32_t)KBD_KEY_MAX * ROTCC_SENSOR_DATA_LEN)
/* Packed sensor entries, split across frames when one frame cannot hold them all. */
static uint8_t sensor_pack_buf[KCALIB_ALL_KEYS_FIT] __attribute__((aligned(4)));

keycal_sta_t g_keycal_sta = {0};

/*
 * A pressed key spans a large part of the ADC range; resting keys only show
 * sensor noise, orders of magnitude below this threshold, and keep their limits.
 */
#define _CAL_MIN_SPAN         ((uint32_t)((0x01UL << KBD_ADC_BIT) / 8U))

/*
 * 顶部值必须在按键第一次动作之前取到：松开按键时可能同时把按键拿走，之后
 * 不会再出现稳定的松开平台。开始校准后的前 100ms 是顶部观察窗口，窗口内
 * 读数波动不超过噪声带就用窗口平均值锁定顶部值；窗口内发生动作的按键保持
 * 未锁定状态，提交时保留原校准值，避免把底部值或拿掉按键后的无磁基线当成
 * 顶部值。
 *
 * 校准采集按固定频率分频，不逐帧累加；观察窗口仍按 100ms 换算成采样点数。
 */
#define _CAL_TOP_BAND           ((uint16_t)KBD_MVOL2ADC(10))
#define _CAL_TOP_WINDOW_TICK    (KBD_MS2TICK(100))
#define _CAL_FREQ               (4000U)
#define _CAL_DIV                ((uint16_t)(ROT_DIV_CEIL(1000000 / KBD_DT, _CAL_FREQ)))
#define _CAL_TOP_WINDOW_FRAMES  ((uint16_t)(ROT_DIV_CEIL(_CAL_TOP_WINDOW_TICK, _CAL_DIV)))


static inline bool _get_bit(uint8_t *pbuf, uint8_t ki)
{
    return (pbuf[ki >> 3] & (uint8_t)(0x01 << (ki & 0x07U))) != 0;
}

static inline void _set_bit(uint8_t *pbuf, uint8_t ki)
{
    pbuf[ki >> 3] |= (uint8_t)(0x01 << (ki & 0x07U));
}

static uint32_t _calib_span(uint8_t ki)
{
    keycal_sta_t *p_cal = &g_keycal_sta;
    return (p_cal->acc[ki].max > p_cal->acc[ki].min) ? (uint32_t)(p_cal->acc[ki].max - p_cal->acc[ki].min) : 0U;
}

static void _calib_accumulate(const uint16_t *p_buf)
{
    keycal_sta_t *p_cal = &g_keycal_sta;
    uint8_t window_open = (p_cal->cal_frames < _CAL_TOP_WINDOW_FRAMES) ? 1 : 0;
    uint8_t window_done = 0;
    uint8_t finished = 0;

    for (uint8_t ki = 0; ki < KBD_KEY_MAX; ki++) {
        uint16_t point = p_buf[ki];
        keymag_lmt_t *p_acc = &p_cal->acc[ki];

        if (point < p_acc->min) {
            p_acc->min = point;
        }
        /* 顶部锁定后不再接受更高的读数（拿掉按键后的读数只会越界偏高）。 */
        if (!_get_bit(p_cal->top_lck, ki) && (point > p_acc->max)) {
            p_acc->max = point;
        }
        if (window_open != 0) {
            p_cal->top_sum[ki] += point;
        }

        /* 顶部已锁定且量程达到提交阈值，本次校准该键的数据已经足够。 */
        if (!_get_bit(p_cal->finish_bit, ki) && _get_bit(p_cal->top_lck, ki) && (_calib_span(ki) >= _CAL_MIN_SPAN)) {
            _set_bit(p_cal->finish_bit, ki);
            finished = 1;
        }
    }

    /*
     * 位图包含全部按键，上位机每次都能拿到完整状态；用异步出口，
     * 不因为一次 USB 传输把 8kHz 的采样线程拖住。
     */
    if (finished != 0) {
        (void)rotcc_proto_notify_async(ROTCC_CMD_NOTIFY, ROTCC_NOTIFY_CALIB_STA, p_cal->finish_bit, (uint16_t)sizeof(p_cal->finish_bit));
    }

    if (window_open != 0) {
        p_cal->cal_frames++;
        window_done = (p_cal->cal_frames == _CAL_TOP_WINDOW_FRAMES) ? 1 : 0;
    }

    /*
     * 观察窗口结束：窗口内极差不超过噪声带的按键视为静止，取窗口平均值作为
     * 顶部值（避免瞬时噪声高点把顶部带高）。窗口内被按动或拿走的按键不锁定，
     * 提交时跳过。
     */
    if (window_done != 0) {
        for (uint8_t ki = 0; ki < KBD_KEY_MAX; ki++) {
            if ((uint32_t)p_cal->acc[ki].max - p_cal->acc[ki].min <= _CAL_TOP_BAND) {
                p_cal->acc[ki].max = (uint16_t)((p_cal->top_sum[ki] + (_CAL_TOP_WINDOW_FRAMES / 2)) / _CAL_TOP_WINDOW_FRAMES);
                _set_bit(p_cal->top_lck, ki);
            }
        }
    }
}

/* Keep the stored limits of keys that never moved during calibration. */
static rotsta_t _calib_commit(void)
{
    rotsta_t state;
    uint32_t updated = 0;
    uint32_t skipped = 0;
    uint32_t unsettled = 0;
    uint32_t max_span = 0;
    keycal_sta_t *p_cal = &g_keycal_sta;

    for (uint8_t ki = 0; ki < KBD_KEY_MAX; ki++) {
        uint32_t span = _calib_span(ki);

        if (span > max_span) {
            max_span = span;
        }
        if (span < _CAL_MIN_SPAN) {
            skipped++;
            continue;
        }
        /* 顶部值未稳定锁定，采样期间按键可能已被拿走，保留原值。 */
        if (!_get_bit(p_cal->top_lck, ki)) {
            printf(TAG "K%u top not settled, keep stored limits\r\n", (unsigned)ki);
            unsettled++;
            continue;
        }
        printf(TAG "K%u top=%u bot=%u dif=%u\r\n", (unsigned)ki, (unsigned)p_cal->acc[ki].top, (unsigned)p_cal->acc[ki].bot, (unsigned)span);
        g_obmag.cal.lmt[ki] = p_cal->acc[ki];
        keymag_update_factor(ki);
        keyevt_reload();
        updated++;
    }

    if (updated == 0) {
        printf(TAG "no key updated, max span=%u (need %u), keep stored limits\r\n", (unsigned)max_span, (unsigned)_CAL_MIN_SPAN);
        return rotsta_fail;
    }
    state = db_update(DB_ITEM_OBMAG, DB_SAVE_TY_NOW);
    printf(TAG "saved %u keys, skipped %u, unsettled %u, result=0x%08x\r\n", (unsigned)updated, (unsigned)skipped, (unsigned)unsettled, (unsigned)state);
    return state;
}

/*
 * 校准线程只在 busy 时被唤醒：未校准且未开启上传时，线程永久阻塞在
 * 任务通知上，不消耗 CPU；不需要额外的挂起/恢复操作。
 * 任务通知值是当前帧缓冲区指针，后到的帧会覆盖旧值，线程总是处理最新帧。
 *
 * 通知值只有两种合法取值：帧指针（必然是 4 字节对齐）和下面的清帧哨兵。
 * 用哨兵而不是 0 来表示"丢弃旧帧"，这样线程看到 0 只可能是等待超时，
 * 不会把"被清空"误判成"数据源停了"。
 */
#define KCALIB_NTF_FLUSH        (1UL)
/* busy 期间超过这个时间没有新帧，说明 core 线程停了，报一次便于定位 */
#define KCALIB_NOTIFY_TIMEOUT_MS (200U)

static void _calib_events_clear(void)
{
    keycal_fetch_notify(NULL);
}

/* 一帧 ADC 的周期固定 125us（8kHz），按帧数分频得到上报周期。 */
static uint16_t _sensor_div(uint16_t freq)
{
    uint32_t div;
    uint32_t max_freq = 1000000 / KBD_DT;

    if (freq == 0) {
        freq = KCALIB_SENSOR_FREQ_DFT;
    }
    if (freq > max_freq) {
        freq = max_freq;
    }
    div = (max_freq + freq - 1) / freq;
    return (uint16_t)((div == 0) ? 1 : div);
}

static int16_t _sensor_um(float dist)
{
    /* 校准参数异常时分母可能为 0，避免把 NaN 转成整型。 */
    if (dist != dist) {
        return 0;
    }
    if (dist >= (float)INT16_MAX) {
        return INT16_MAX;
    }
    if (dist <= (float)INT16_MIN) {
        return INT16_MIN;
    }
    /* 距离按 um 四舍五入，负值向远离 0 的方向取整。 */
    return (int16_t)((dist >= 0.0f) ? (dist + 0.5f) : (dist - 0.5f));
}

static rotsta_t _sensor_flush(const uint8_t *buf, uint16_t buf_size)
{
    rotsta_t state;

    if (buf_size == 0) {
        return rotsta_success;
    }

    /*
     * 异步发送：编码进 rotcc 的发送槽后立刻返回，不等 USB 完成。
     *
     * 同步版本每帧要"编码 30us + 等主机取走 125us 以上"，串行下来上限只有
     * 6kHz 出头；异步后这一帧的传输与下一帧的打包并行，周期变成
     * max(编码, 传输)，8kHz 才有戏。缓冲在返回后即可复用 ——
     * rotcc 内部已经把它编码进自己的发送槽。
     */
    state = rotcc_proto_notify_async(ROTCC_CMD_NOTIFY, ROTCC_NOTIFY_SENSOR, buf, buf_size);
    return state;
}

static rotsta_t _sensor_report(void)
{
    keycal_sta_t *p_cal = &g_keycal_sta;
    uint16_t max_payload = rotcc_proto_payload_max();
    uint16_t len = 0;
    uint8_t data_ty = p_cal->rpt_ty;
    uint8_t tag = (uint8_t)(data_ty << 1);

    if (max_payload < ROTCC_SENSOR_DATA_LEN) {
        return rotsta_invalid_argument;
    }
    if (max_payload > sizeof(sensor_pack_buf)) {
        max_payload = (uint16_t)sizeof(sensor_pack_buf);
    }

    if (max_payload >= KCALIB_ALL_KEYS_FIT) {
        uint8_t *p = sensor_pack_buf;

        switch (data_ty) {
            case ROTCC_SENSOR_DAT_VAL:
                for (uint8_t ki = 0; ki < KBD_KEY_MAX; ki++) {
                    const keyevt_t *p_evt = &g_keyevt[ki];
                    p[0] = ki;
                    p[1] = (uint8_t)((EVT_IS_HD(p_evt->trg) ? 0x01U : 0x00U) | tag);
                    rotutil_put_le16(&p[2], p_evt->v);
                    rotutil_put_le16(&p[4], 0U);
                    p += ROTCC_SENSOR_DATA_LEN;
                }
                break;

            case ROTCC_SENSOR_DAT_DIST:
                for (uint8_t ki = 0; ki < KBD_KEY_MAX; ki++) {
                    const keyevt_t *p_evt = &g_keyevt[ki];
                    p[0] = ki;
                    p[1] = (uint8_t)((EVT_IS_HD(p_evt->trg) ? 0x01U : 0x00U) | tag);
                    rotutil_put_le16(&p[2], (uint16_t)(int16_t)p_evt->d);
                    rotutil_put_le16(&p[4], 0U);
                    p += ROTCC_SENSOR_DATA_LEN;
                }
                break;

            case ROTCC_SENSOR_DAT_CMP_VAL:
                for (uint8_t ki = 0; ki < KBD_KEY_MAX; ki++) {
                    const keyevt_t *p_evt = &g_keyevt[ki];
                    p[0] = ki;
                    p[1] = (uint8_t)((EVT_IS_HD(p_evt->trg) ? 0x01U : 0x00U) | tag);
                    rotutil_put_le16(&p[2], p_evt->r);
                    rotutil_put_le16(&p[4], p_evt->v);
                    p += ROTCC_SENSOR_DATA_LEN;
                }
                break;

            case ROTCC_SENSOR_DAT_CMP_DIST:
                for (uint8_t ki = 0; ki < KBD_KEY_MAX; ki++) {
                    keyevt_t *p_evt = &g_keyevt[ki];
                    keymag_t *p_mag = &g_keymag[ki];
                    p[0] = ki;
                    p[1] = (uint8_t)((EVT_IS_HD(p_evt->trg) ? 0x01U : 0x00U) | tag);
                    float d = _keymag_pt2du_lmt(p_evt, p_mag);
                    rotutil_put_le16(&p[2], (uint16_t)_sensor_um(d));
                    rotutil_put_le16(&p[4], (uint16_t)(int16_t)p_evt->d);
                    p += ROTCC_SENSOR_DATA_LEN;
                }
                break;

            default:
                break;
        }
        len = (uint16_t)(p - sensor_pack_buf);
    }
    else {
        /* 慢路径：键数超过一帧容量，按记录边界 flush */
        for (uint8_t ki = 0; ki < KBD_KEY_MAX; ki++) {
            keyevt_t *p_evt = &g_keyevt[ki];
            keymag_t *p_mag = &g_keymag[ki];
            uint8_t flags = EVT_IS_HD(p_evt->trg) ? 0x01 : 0x00;
            uint16_t raw_val = p_evt->r;
            uint16_t flt_val = p_evt->v;
            uint16_t v1 = 0;
            uint16_t v2 = 0;

            switch (data_ty) {
                case ROTCC_SENSOR_DAT_VAL:
                    v1 = flt_val;
                    break;
                case ROTCC_SENSOR_DAT_DIST:
                    v1 = (uint16_t)_sensor_um(p_evt->d);
                    break;
                case ROTCC_SENSOR_DAT_CMP_VAL:
                    v1 = raw_val;
                    v2 = flt_val;
                    break;
                case ROTCC_SENSOR_DAT_CMP_DIST:
                    float d = _keymag_pt2du_lmt(p_evt, p_mag);
                    v1 = (uint16_t)_sensor_um(d);
                    v2 = (uint16_t)_sensor_um(p_evt->d);
                    break;
                default:
                    break;
            }

           if ((len + ROTCC_SENSOR_DATA_LEN) > max_payload) {
                if (_sensor_flush(sensor_pack_buf, len) != rotsta_success) {
                    return rotsta_fail;
                }
                len = 0;
            }

            uint8_t *p_rec = &sensor_pack_buf[len];
            p_rec[0] = ki;
            p_rec[1] = (uint8_t)(flags | tag);
            rotutil_put_le16(&p_rec[2], v1);
            rotutil_put_le16(&p_rec[4], v2);
            len = (uint16_t)(len + ROTCC_SENSOR_DATA_LEN);

        }
    }
    return _sensor_flush(sensor_pack_buf, len);
}

/*
 * Thread waits for one ADC frame event. Frames arrive at 8kHz; sensor upload
 * decimates them by rpt_div so any frequency up to the frame rate is possible.
 *
 * 平时永久阻塞（不耗 CPU）；busy 时限时等待，数据源真的停了就报一次，
 * 而不是让校准/上报无声地卡住。
 */
static void _thread_entry_calib(void *arg)
{
    (void)arg;
    keycal_sta_t *p_cal = &g_keycal_sta;
    uint64_t t_now;

    for (;;) {
        p_cal->frame = (uint16_t *)(uintptr_t)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

        if (p_cal->frame == NULL) {
            continue;
        }
        
        t_now = hpm_csr_get_core_mcycle();
        p_cal->ntf_time = (uint32_t)(t_now - p_cal->ntf_tick) / core_freq_mhz;
        if (p_cal->ntf_time > p_cal->ntf_time_max) {
            p_cal->ntf_time_max = p_cal->ntf_time;
        }

        if ((p_cal->sta == KCAL_STA_START) && (++p_cal->cal_cnt >= _CAL_DIV)) {
            p_cal->cal_cnt = 0;
            t_now = hpm_csr_get_core_mcycle();
            _calib_accumulate((const uint16_t *)p_cal->frame);
            p_cal->cal_time = (uint32_t)(hpm_csr_get_core_mcycle() - t_now) / core_freq_mhz;
        }

        if ((p_cal->rpt_en != 0) && (++p_cal->rpt_cnt >= p_cal->rpt_div)) {
            p_cal->rpt_cnt = 0;
            t_now = hpm_csr_get_core_mcycle();
            (void)_sensor_report();
            p_cal->rpt_time = (uint32_t)(hpm_csr_get_core_mcycle() - t_now) / core_freq_mhz;
        }
    }
}


void keycal_fetch_notify(uint16_t *p_buf)
{
    /*
     * The core thread hands the frame over here and only signals the task; the
     * calibration copy stays private to the consumer. Calibration and sensor
     * upload both consume frames, so signal when either one is active.
     */

    if ((NULL == thread_handle_calib) || (0 == g_keycal_sta.busy)) {
        return;
    }

    BaseType_t result;
    uint32_t ulValue = (uint32_t)(uintptr_t)p_buf;
    g_keycal_sta.ntf_tick = hpm_csr_get_core_mcycle();

    if (xPortIsInsideInterrupt() != pdFALSE) {
        BaseType_t higherPriorityTaskWoken = pdFALSE;
        result = xTaskNotifyFromISR(thread_handle_calib, ulValue, eSetValueWithOverwrite, &higherPriorityTaskWoken);
        portYIELD_FROM_ISR(higherPriorityTaskWoken);
    }
    else {
        result = xTaskNotify(thread_handle_calib, ulValue, eSetValueWithOverwrite);
    }
    
    if (pdPASS != result) {
        // TODO: error frame count
        // printf("failed to notify calib task in thread\r\n");
    }
}

rotsta_t keycal_set_status(uint8_t sta)
{
    rotsta_t state;
    keycal_sta_t *p_cal = &g_keycal_sta;

    if (sta == KCAL_STA_START) {
        for (uint8_t ki = 0; ki < KBD_KEY_MAX; ki++) {
            p_cal->acc[ki].max = 0;
            p_cal->acc[ki].min = UINT16_MAX;
            p_cal->top_sum[ki] = 0;
        }
        memset(p_cal->top_lck, 0, sizeof(p_cal->top_lck));
        memset(p_cal->finish_bit, 0, sizeof(p_cal->finish_bit));
        p_cal->cal_frames = 0;
        p_cal->cal_cnt = 0;
        _calib_events_clear();
        p_cal->busy = 1;
        p_cal->sta = KCAL_STA_START;
        printf(TAG "start\r\n");
        return rotsta_success;
    }

    /* 0x80 aborts the session, 0x82 commits the collected range. */
    if ((sta != KCAL_STA_STOP) && (sta != KCAL_STA_FINISH)) {
        return rotsta_invalid_argument;
    }
    if (!_keycal_active()) {
        p_cal->sta = KCAL_STA_STOP;
        printf(TAG "no active session, ignore 0x%02x\r\n", (unsigned)sta);
        return (sta == KCAL_STA_STOP) ? rotsta_success : rotsta_fail;
    }

    p_cal->sta = sta;
    p_cal->busy = (p_cal->rpt_en != 0) ? 1 : 0;
    if (sta == KCAL_STA_STOP) {
        printf(TAG "stop, samples discarded\r\n");
        state = rotsta_success;
    }
    else {
        state = _calib_commit();
        p_cal->sta = (state == rotsta_success) ? KCAL_STA_FINISH : KCAL_STA_STOP;
    }
    if (p_cal->busy == 0) {
        _calib_events_clear();
    }
    return state;
}

rotsta_t keycal_sensor_report_set(uint8_t en, uint8_t data_ty)
{
    keycal_sta_t *p_cal = &g_keycal_sta;

    if ((en > 1) || (data_ty > ROTCC_SENSOR_DAT_CMP_DIST)) {
        return rotsta_invalid_argument;
    }

    p_cal->rpt_ty = data_ty;

    if (en != 0) {
        if (p_cal->rpt_en == 0) {
            /* Report on the next ADC frame, then keep the frame cadence. */
            p_cal->rpt_cnt = (uint16_t)(p_cal->rpt_div - 1);
        }
        p_cal->rpt_en = 1;
        p_cal->busy = 1;
        printf(TAG "sensor report on, ty=%u, %u Hz\r\n", (unsigned)data_ty, (unsigned)p_cal->rpt_freq);
        return rotsta_success;
    }

    if (p_cal->rpt_en == 0) {
        return rotsta_success;
    }
    p_cal->rpt_en = 0;
    p_cal->busy = _keycal_active() ? 1 : 0;
    if (p_cal->busy == 0) {
        _calib_events_clear();
    }
    printf(TAG "sensor report off\r\n");
    return rotsta_success;
}

rotsta_t keycal_sensor_freq_set(uint16_t freq)
{
    keycal_sta_t *p_cal = &g_keycal_sta;

    if ((freq < KCALIB_SENSOR_FREQ_MIN) || (freq > KCALIB_SENSOR_FREQ_MAX)) {
        return rotsta_invalid_argument;
    }

    p_cal->rpt_freq = freq;
    p_cal->rpt_div = _sensor_div(freq);
    p_cal->rpt_cnt = (uint16_t)(p_cal->rpt_div - 1);
    printf(TAG "sensor report freq=%u Hz, frame div=%u\r\n", (unsigned)freq, (unsigned)p_cal->rpt_div);
    return rotsta_success;
}

rotsta_t keycal_init(void)
{
    rotsta_t result = rotsta_success;
    keycal_sta_t *p_cal = &g_keycal_sta;
    
    p_cal->sta = KCAL_STA_STOP;
    p_cal->busy = 0;
    p_cal->frame = NULL;
    p_cal->rpt_en = 0;
    p_cal->rpt_ty = ROTCC_SENSOR_DAT_DIST;
    p_cal->rpt_freq = KCALIB_SENSOR_FREQ_DFT;
    p_cal->rpt_div = _sensor_div(KCALIB_SENSOR_FREQ_DFT);
    p_cal->rpt_cnt = 0;
    for (uint8_t ki = 0; ki < KBD_KEY_MAX; ki++) {
        p_cal->acc[ki].max = 0;
        p_cal->acc[ki].min = UINT16_MAX;
        p_cal->top_sum[ki] = 0;
    }
    memset(p_cal->top_lck, 0, sizeof(p_cal->top_lck));
    memset(p_cal->finish_bit, 0, sizeof(p_cal->finish_bit));
    p_cal->cal_frames = 0;
    p_cal->cal_cnt = 0;
    
    result = keymag_init();
    if (rotsta_success != result) {
        printf(TAG "keymag init failed: 0x%08x, using defaults\r\n", (unsigned)result);
    }

    if (NULL == thread_handle_calib) {
        if (pdPASS != xTaskCreate(_thread_entry_calib, "thread_calib", THREAD_STACK_CALIB, NULL, THREAD_PRIORITY_CALIB, &thread_handle_calib)) {
            thread_handle_calib = NULL;
            printf(TAG "thread create failed\r\n");
            return rotsta_fail;
        }
    }
    printf(TAG "task ready\r\n");

    return result;
}
