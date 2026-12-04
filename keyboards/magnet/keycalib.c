#include "keycalib.h"
#include "keyprop.h"
#include "keyevt.h"
#include "db.h"
#include "rotcc_proto.h"

#include <string.h>

#include "tx_api.h"
#include "tx_config.h"


#define TAG "keycalib: "
#define KCALIB_EVT_FRAME        (0x1UL)

static TX_THREAD calib_thread;
static uint8_t calib_thread_stack[CALIB_THREAD_STACK] __attribute__((aligned(8U)));
static TX_EVENT_FLAGS_GROUP calib_events;
/* Packed sensor entries, split across frames when one frame cannot hold them all. */
static uint8_t sensor_pack_buf[ROTCC_SENSOR_DATA_LEN * KBD_KEY_MAX] __attribute__((aligned(4)));

keycal_sta_t g_keycal_sta = {0};

/*
 * A pressed key spans a large part of the ADC range; resting keys only show
 * sensor noise, orders of magnitude below this threshold, and keep their limits.
 */
#define KCALIB_MIN_SPAN         ((uint32_t)((0x01UL << KBD_ADC_BIT) / 8U))

/*
 * 顶部值必须在按键第一次动作之前取到：松开按键时可能同时把按键拿走，之后
 * 不会再出现稳定的松开平台。开始校准后的前 100ms 是顶部观察窗口，窗口内
 * 读数波动不超过噪声带就用窗口平均值锁定顶部值；窗口内发生动作的按键保持
 * 未锁定状态，提交时保留原校准值，避免把底部值或拿掉按键后的无磁基线当成
 * 顶部值。
 */
#define KCALIB_TOP_BAND          ((uint16_t)KBD_MVOL2ADC(10))
#define KCALIB_TOP_WINDOW_MS     (100U)
#define KCALIB_TOP_WINDOW_FRAMES ((uint16_t)((KCALIB_TOP_WINDOW_MS * KCALIB_SENSOR_FRAME_HZ) / 1000U))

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
    uint8_t window_open = (p_cal->cal_frames < KCALIB_TOP_WINDOW_FRAMES) ? 1 : 0;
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
        if (!_get_bit(p_cal->finish_bit, ki) && _get_bit(p_cal->top_lck, ki) && (_calib_span(ki) >= KCALIB_MIN_SPAN)) {
            _set_bit(p_cal->finish_bit, ki);
            finished = 1;
        }
    }

    /* 位图包含全部按键，上位机每次都能拿到完整状态。 */
    if (finished != 0) {
        (void)rotcc_proto_notify(ROTCC_CMD_NOTIFY, ROTCC_NOTIFY_CALIB_STA, p_cal->finish_bit, (uint16_t)sizeof(p_cal->finish_bit));
    }

    if (window_open != 0) {
        p_cal->cal_frames++;
        window_done = (p_cal->cal_frames == KCALIB_TOP_WINDOW_FRAMES) ? 1 : 0;
    }

    /*
     * 观察窗口结束：窗口内极差不超过噪声带的按键视为静止，取窗口平均值作为
     * 顶部值（避免瞬时噪声高点把顶部带高）。窗口内被按动或拿走的按键不锁定，
     * 提交时跳过。
     */
    if (window_done != 0) {
        for (uint8_t ki = 0; ki < KBD_KEY_MAX; ki++) {
            if ((uint32_t)p_cal->acc[ki].max - p_cal->acc[ki].min <= KCALIB_TOP_BAND) {
                p_cal->acc[ki].max = (uint16_t)((p_cal->top_sum[ki] + (KCALIB_TOP_WINDOW_FRAMES / 2)) / KCALIB_TOP_WINDOW_FRAMES);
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
        if (span < KCALIB_MIN_SPAN) {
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
        printf(TAG "no key updated, max span=%u (need %u), keep stored limits\r\n", (unsigned)max_span, (unsigned)KCALIB_MIN_SPAN);
        return rotsta_fail;
    }
    state = db_update(DB_ITEM_OBMAG, DB_SAVE_TY_NOW);
    printf(TAG "saved %u keys, skipped %u, unsettled %u, result=0x%08x\r\n", (unsigned)updated, (unsigned)skipped, (unsigned)unsettled, (unsigned)state);
    return state;
}

/*
 * Always call resume: a task blocked on the event group was only marked for a
 * delayed suspend by tx_thread_suspend(), and resume is what lifts that mark
 * (TX_SUSPEND_LIFTED). TX_RESUME_ERROR just means it is already waiting.
 */
static void _calib_task_resume(void)
{
    UINT status = tx_thread_resume(&calib_thread);
    if ((status != TX_SUCCESS) && (status != TX_SUSPEND_LIFTED) && (status != TX_RESUME_ERROR)) {
        printf(TAG "resume failed: 0x%02x, state=%u\r\n", (unsigned)status, (unsigned)calib_thread.tx_thread_state);
    }
}

static void _calib_task_suspend(void)
{
    if (calib_thread.tx_thread_state != TX_SUSPENDED) {
        (void)tx_thread_suspend(&calib_thread);
    }
}

/* 一帧 ADC 的周期固定 125us（8kHz），按帧数分频得到上报周期。 */
static uint16_t _sensor_div(uint16_t freq)
{
    uint32_t div;

    if (freq == 0) {
        freq = KCALIB_SENSOR_FREQ_DFT;
    }
    if (freq > KCALIB_SENSOR_FRAME_HZ) {
        freq = KCALIB_SENSOR_FRAME_HZ;
    }
    div = (KCALIB_SENSOR_FRAME_HZ + freq - 1) / freq;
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

static rotsta_t _sensor_flush(uint16_t *p_offset)
{
    rotsta_t state;

    if (*p_offset == 0) {
        return rotsta_success;
    }
    state = rotcc_proto_notify(ROTCC_CMD_NOTIFY, ROTCC_NOTIFY_SENSOR, sensor_pack_buf, *p_offset);
    *p_offset = 0;
    return state;
}

/* Append one sensor_data_t record, flushing first when the frame is full. */
static rotsta_t _sensor_append(uint16_t *p_offset, uint16_t max_payload, uint8_t ki, uint8_t flags, uint16_t v1, uint16_t v2)
{
    uint8_t *p_rec;

    if ((uint32_t)*p_offset + ROTCC_SENSOR_DATA_LEN > max_payload) {
        rotsta_t state = _sensor_flush(p_offset);

        if (state != rotsta_success) {
            return state;
        }
    }

    p_rec = &sensor_pack_buf[*p_offset];
    p_rec[0] = ki;
    p_rec[1] = flags;
    rotutil_put_le16(&p_rec[2], v1);
    rotutil_put_le16(&p_rec[4], v2);
    *p_offset = (uint16_t)(*p_offset + ROTCC_SENSOR_DATA_LEN);
    return rotsta_success;
}

/*
 * One report period: pack all keys into as few frames as the CC endpoint allows.
 * The period itself does not depend on calibration.
 */
static void _sensor_report(void)
{
    keycal_sta_t *p_cal = &g_keycal_sta;
    uint16_t max_payload = rotcc_proto_payload_max();
    uint16_t offset = 0;
    uint8_t data_ty = p_cal->rpt_ty;

    if (max_payload < ROTCC_SENSOR_DATA_LEN) {
        return;
    }
    if (max_payload > sizeof(sensor_pack_buf)) {
        max_payload = (uint16_t)sizeof(sensor_pack_buf);
    }

    for (uint8_t ki = 0; ki < KBD_KEY_MAX; ki++) {
        keyevt_t *p_evt = &g_keyevt[ki];
        uint8_t flags = EVT_IS_HD(p_evt->trg) ? 0x01 : 0x00;
        uint16_t raw_val = p_evt->raw;
        uint16_t flt_val = p_evt->val;
        uint16_t v1 = 0U;
        uint16_t v2 = 0U;

        switch (data_ty) {
            case ROTCC_SENSOR_DAT_VAL:
                v1 = flt_val;
                v2 = 0;
                break;
            case ROTCC_SENSOR_DAT_DIST:
                v1 = (uint16_t)_sensor_um(p_evt->dst);
                v2 = 0;
                break;
            case ROTCC_SENSOR_DAT_CMP_VAL:
                v1 = raw_val;
                v2 = flt_val;
                break;
            case ROTCC_SENSOR_DAT_CMP_DIST:
                v1 = (uint16_t)_sensor_um(keymag_pt2du_lmt(ki, raw_val));
                v2 = (uint16_t)_sensor_um(p_evt->dst);
                break;
            default:
                break;
        }

        if (_sensor_append(&offset, max_payload, ki, (uint8_t)(flags | (data_ty << 1)), v1, v2) != rotsta_success) {
            return;
        }
    }

    (void)_sensor_flush(&offset);
}

/*
 * Thread waits for one ADC frame event. Frames arrive at 8kHz; sensor upload
 * decimates them by rpt_div so any frequency up to the frame rate is possible.
 */
static void calib_thread_entry(ULONG id)
{
    (void)id;

    for (;;) {
        ULONG events = 0;
        UINT status = tx_event_flags_get(&calib_events, KCALIB_EVT_FRAME, TX_OR_CLEAR, &events, TX_WAIT_FOREVER);

        if (status != TX_SUCCESS) {
            continue;
        }
        keycal_sta_t *p_cal = &g_keycal_sta;
        if (_keycal_active()) {
            _calib_accumulate((const uint16_t *)p_cal->frame);
        }
        if ((p_cal->rpt_en != 0) && (++p_cal->rpt_cnt >= p_cal->rpt_div)) {
            p_cal->rpt_cnt = 0;
            _sensor_report();
        }
    }
}


void keycal_post_data(uint16_t *p_buf)
{
    /*
     * The core thread hands the frame over here and only signals the task; the
     * calibration copy stays private to the consumer. Calibration and sensor
     * upload both consume frames, so signal when either one is active.
     */
    keycal_sta_t *p_cal = &g_keycal_sta;
    if (p_cal->busy == 0) {
        return;
    }
    p_cal->frame = p_buf;
    (void)tx_event_flags_set(&calib_events, KCALIB_EVT_FRAME, TX_OR);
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
        (void)tx_event_flags_set(&calib_events, 0, TX_AND);
        p_cal->busy = 1;
        p_cal->sta = KCAL_STA_START;
        _calib_task_resume();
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
        (void)tx_event_flags_set(&calib_events, 0, TX_AND);
        _calib_task_suspend();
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
        _calib_task_resume();
        printf(TAG "sensor report on, ty=%u, %u Hz\r\n", (unsigned)data_ty, (unsigned)p_cal->rpt_freq);
        return rotsta_success;
    }

    if (p_cal->rpt_en == 0) {
        return rotsta_success;
    }
    p_cal->rpt_en = 0;
    p_cal->busy = _keycal_active() ? 1 : 0;
    if (p_cal->busy == 0) {
        (void)tx_event_flags_set(&calib_events, 0, TX_AND);
        _calib_task_suspend();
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
    printf(TAG "sensor report freq=%u Hz, frame div=%u\r\n",
           (unsigned)freq, (unsigned)p_cal->rpt_div);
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
    
    result = keymag_init();
    if (result != rotsta_success) {
        printf(TAG "keymag init failed: 0x%08x, using defaults\r\n", (unsigned)result);
    }

    if (tx_event_flags_create(&calib_events, "calib_evt") != TX_SUCCESS) {
        printf(TAG "event group create failed\r\n");
        return rotsta_fail;
    }

    if (tx_thread_create(&calib_thread, "calib_thread", calib_thread_entry, 0, calib_thread_stack, sizeof(calib_thread_stack), CALIB_THREAD_PRIORITY, CALIB_THREAD_PRIORITY, TX_NO_TIME_SLICE, TX_DONT_START) != TX_SUCCESS) {
        printf(TAG "thread create failed\r\n");
        return rotsta_fail;
    }
    printf(TAG "task ready, state=%u\r\n", (unsigned)calib_thread.tx_thread_state);

    return result;
}
