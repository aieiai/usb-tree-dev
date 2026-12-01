/*
 * KAF: Keyboard Adaptive Filter
 * Optimized 8 kHz sensor filtering implementation.
 *
 * Hot-path optimizations vs. the previous LPF implementation:
 *  - Fixed 9-comparator median-of-five sorting network (no array/loop).
 *  - Keep only the 4 previous raw samples actually used by median-5.
 *  - Replace abs/sign helper calls with direct signed threshold comparisons.
 *  - Logging statistics can be compiled out completely with KAF_ENABLE_LOG_STATS=0.
 *
 * Build recommendation: -O2 (or -O3), and use the MCU vendor's correct FPU ABI.
 * Do not enable -ffast-math unless the project has validated its NaN/Inf assumptions.
 */
#include <stdint.h>
#include <string.h>
#include "keyaf.h"
#include "kbd_config.h"


#ifndef KAF_ENABLE_LOG_STATS
#define KAF_ENABLE_LOG_STATS       1
#endif

#if KAF_ENABLE_LOG_STATS
#include <stdio.h>
#include <math.h>
#include "tx_api.h"       /* Used only by low-priority log snapshot functions. */
#endif

/* 1 = account every update (best for complete noise statistics).
 * 8 = account every 8th update (lower diagnostic overhead, decimated statistics).
 */
#ifndef KAF_LOG_DECIMATION
#define KAF_LOG_DECIMATION        1u
#endif

#if (KAF_LOG_DECIMATION < 1u)
#error "KAF_LOG_DECIMATION must be >= 1"
#endif

#ifndef KAF_LOG_PRINTF
#define KAF_LOG_PRINTF(...)       printf(__VA_ARGS__)
#endif


#define KAF_COUNTS_PER_MV         26.56f

/* Preserve the previous algorithm's tuning. */
#define KAF_ALPHA_STATIC          0.01f
#define KAF_ALPHA_DYNAMIC         0.75f
#define KAF_ALPHA_FAST            0.90f
#define KAF_ALPHA_SETTLE          0.20f

#define KAF_TREND_STEP_COUNTS     (2.0f  * KAF_COUNTS_PER_MV)  /* ~53 counts */
#define KAF_TREND_TOTAL_COUNTS    (15.0f * KAF_COUNTS_PER_MV)  /* ~398 counts */
#define KAF_TREND_CONFIRM_SAMPLES 4u
#define KAF_FAST_STEP_COUNTS      (10.0f * KAF_COUNTS_PER_MV)  /* ~266 counts */
#define KAF_MOTION_HOLD_SAMPLES   4u
#define KAF_SETTLE_SAMPLES        3u
#define KAF_LOG_MIN_SAMPLES       8000u

enum {
    KAF_MODE_STATIC = 0,
    KAF_MODE_DYNAMIC,
    KAF_MODE_FAST,
    KAF_MODE_SETTLE
};

typedef struct {
    /* Most recent raw samples: z1 is newest, z4 is oldest. */
    float raw_z1;
    float raw_z2;
    float raw_z3;
    float raw_z4;
    float median_z1;
    float trend_start;
    uint8_t trend_dir;       /* 0 = none, 1 = increasing, 2 = decreasing. */
    uint8_t trend_count;
    uint8_t motion;
    uint8_t hold_count;
    uint8_t settle_count;
    uint8_t initialized;
} kaf_state_t;

static kaf_state_t s_kaf[KBD_KEY_MAX];

/*
 * A fixed sorting network for 5 values. It performs exactly 9 compare-swaps.
 * Only x2 (the median) is needed. This replaces insertion sort + local array.
 */
#define KAF_CSWAP(a, b) do { \
    if ((a) > (b)) {          \
        float kaf_tmp_ = (a); \
        (a) = (b);            \
        (b) = kaf_tmp_;       \
    }                         \
} while (0)

static inline float kaf_median5(float a, float b, float c, float d, float e)
{
    KAF_CSWAP(a, b);
    KAF_CSWAP(d, e);
    KAF_CSWAP(c, e);
    KAF_CSWAP(c, d);
    KAF_CSWAP(a, d);
    KAF_CSWAP(a, c);
    KAF_CSWAP(b, e);
    KAF_CSWAP(b, d);
    KAF_CSWAP(b, c);
    return c;
}

#if KAF_ENABLE_LOG_STATS
/* Diagnostic accumulators are not part of the filter state. */
typedef struct {
    uint32_t n;
    float raw_min, raw_max, raw_base, raw_sum_delta, raw_sum_delta_sq;
    float out_min, out_max, out_base, out_sum_delta, out_sum_delta_sq;
    float raw_step_abs_max, out_step_abs_max;
    uint32_t static_n, dynamic_n, fast_n, settle_n;
} kaf_log_stats_t;

static kaf_log_stats_t s_kaf_log[KBD_KEY_MAX];
static uint8_t s_kaf_log_enabled[KBD_KEY_MAX];
static uint8_t s_kaf_log_cursor;
#if (KAF_LOG_DECIMATION > 1u)
static uint16_t s_kaf_log_divider[KBD_KEY_MAX];
#endif

static inline void kaf_log_accumulate(uint8_t ki,
                                      float raw,
                                      float output,
                                      uint8_t mode,
                                      float raw_step_abs,
                                      float out_step_abs)
{
    kaf_log_stats_t *s = &s_kaf_log[ki];

    if (s->n == 0u) {
        s->raw_min = s->raw_max = s->raw_base = raw;
        s->raw_sum_delta = 0.0f;
        s->raw_sum_delta_sq = 0.0f;
        s->out_min = s->out_max = s->out_base = output;
        s->out_sum_delta = 0.0f;
        s->out_sum_delta_sq = 0.0f;
        s->raw_step_abs_max = 0.0f;
        s->out_step_abs_max = 0.0f;
        s->static_n = s->dynamic_n = s->fast_n = s->settle_n = 0u;
    } else {
        if (raw < s->raw_min) s->raw_min = raw;
        if (raw > s->raw_max) s->raw_max = raw;
        if (output < s->out_min) s->out_min = output;
        if (output > s->out_max) s->out_max = output;

        float raw_delta = raw - s->raw_base;
        float out_delta = output - s->out_base;
        s->raw_sum_delta += raw_delta;
        s->raw_sum_delta_sq += raw_delta * raw_delta;
        s->out_sum_delta += out_delta;
        s->out_sum_delta_sq += out_delta * out_delta;

        if (raw_step_abs > s->raw_step_abs_max) s->raw_step_abs_max = raw_step_abs;
        if (out_step_abs > s->out_step_abs_max) s->out_step_abs_max = out_step_abs;
    }

    switch (mode) {
    case KAF_MODE_DYNAMIC: ++s->dynamic_n; break;
    case KAF_MODE_FAST:    ++s->fast_n;    break;
    case KAF_MODE_SETTLE:  ++s->settle_n;  break;
    default:               ++s->static_n;  break;
    }
    ++s->n;
}

static inline void kaf_log_sample(uint8_t ki,
                                  float raw,
                                  float output,
                                  uint8_t mode,
                                  float raw_step_abs,
                                  float out_step_abs)
{
    if (s_kaf_log_enabled[ki] == 0u) return;

#if (KAF_LOG_DECIMATION > 1u)
    ++s_kaf_log_divider[ki];
    if (s_kaf_log_divider[ki] < KAF_LOG_DECIMATION) return;
    s_kaf_log_divider[ki] = 0u;
#endif
    kaf_log_accumulate(ki, raw, output, mode, raw_step_abs, out_step_abs);
}

static uint32_t kaf_to_x10(float value)
{
    if (value <= 0.0f) return 0u;
    return (uint32_t)(value * 10.0f + 0.5f);
}

static uint32_t kaf_to_x100(float value)
{
    if (value <= 0.0f) return 0u;
    return (uint32_t)(value * 100.0f + 0.5f);
}

static uint32_t kaf_to_x1000(float value)
{
    if (value <= 0.0f) return 0u;
    return (uint32_t)(value * 1000.0f + 0.5f);
}
#endif /* KAF_ENABLE_LOG_STATS */

void kaf_init(void)
{
    memset(s_kaf, 0, sizeof(s_kaf));
#if KAF_ENABLE_LOG_STATS
    memset(s_kaf_log, 0, sizeof(s_kaf_log));
    memset(s_kaf_log_enabled, 0, sizeof(s_kaf_log_enabled));
#if (KAF_LOG_DECIMATION > 1u)
    memset(s_kaf_log_divider, 0, sizeof(s_kaf_log_divider));
#endif
    s_kaf_log_cursor = 0u;
#endif
}

float kaf_update(uint8_t ki, float val, float val_pre)
{
    if ((uint32_t)ki >= (uint32_t)KBD_KEY_MAX) return val;

    kaf_state_t *p = &s_kaf[ki];

    if (p->initialized == 0u) {
        p->raw_z1 = val;
        p->raw_z2 = val;
        p->raw_z3 = val;
        p->raw_z4 = val;
        p->median_z1 = val;
        p->trend_start = val;
        p->trend_dir = 0u;
        p->trend_count = 0u;
        p->motion = 0u;
        p->hold_count = 0u;
        p->settle_count = 0u;
        p->initialized = 1u;
#if KAF_ENABLE_LOG_STATS
        kaf_log_sample(ki, val, val, KAF_MODE_STATIC, 0.0f, 0.0f);
#endif
        return val;
    }

    /* Median of current + 4 previous raw ADC samples. */
    float prev_raw = p->raw_z1;
    float med = kaf_median5(val, p->raw_z1, p->raw_z2, p->raw_z3, p->raw_z4);

    /* Shift only the four history values used by median-5. */
    p->raw_z4 = p->raw_z3;
    p->raw_z3 = p->raw_z2;
    p->raw_z2 = p->raw_z1;
    p->raw_z1 = val;

    float step = med - p->median_z1;
    uint8_t dir;
    if (step >= KAF_TREND_STEP_COUNTS) {
        dir = 1u;
    } else if (step <= -KAF_TREND_STEP_COUNTS) {
        dir = 2u;
    } else {
        dir = 0u;
    }

    if (dir != 0u) {
        if (dir == p->trend_dir) {
            if (p->trend_count < KAF_TREND_CONFIRM_SAMPLES) ++p->trend_count;
        } else {
            p->trend_dir = dir;
            p->trend_count = 1u;
            p->trend_start = p->median_z1;
        }
    } else {
        p->trend_dir = 0u;
        p->trend_count = 0u;
        p->trend_start = med;
    }

    uint8_t trend = 0u;
    if (p->trend_count >= KAF_TREND_CONFIRM_SAMPLES) {
        if ((p->trend_dir == 1u) && ((med - p->trend_start) >= KAF_TREND_TOTAL_COUNTS)) {
            trend = 1u;
        } else if ((p->trend_dir == 2u) && ((p->trend_start - med) >= KAF_TREND_TOTAL_COUNTS)) {
            trend = 1u;
        }
    }

    if ((p->motion == 0u) && (trend != 0u)) {
        p->motion = 1u;
        p->hold_count = KAF_MOTION_HOLD_SAMPLES;
        p->settle_count = 0u;
    }

    if (p->motion != 0u) {
        if (trend != 0u) {
            p->hold_count = KAF_MOTION_HOLD_SAMPLES;
        } else if (p->hold_count > 0u) {
            --p->hold_count;
        } else {
            p->motion = 0u;
            p->settle_count = KAF_SETTLE_SAMPLES;
        }
    }

    float alpha;
    uint8_t mode;
    if (p->motion != 0u) {
        if ((step >= KAF_FAST_STEP_COUNTS) || (step <= -KAF_FAST_STEP_COUNTS)) {
            alpha = KAF_ALPHA_FAST;
            mode = KAF_MODE_FAST;
        } else {
            alpha = KAF_ALPHA_DYNAMIC;
            mode = KAF_MODE_DYNAMIC;
        }
    } else if (p->settle_count > 0u) {
        alpha = KAF_ALPHA_SETTLE;
        mode = KAF_MODE_SETTLE;
        --p->settle_count;
    } else {
        alpha = KAF_ALPHA_STATIC;
        mode = KAF_MODE_STATIC;
    }

    p->median_z1 = med;
    float output = val_pre + alpha * (med - val_pre);

#if KAF_ENABLE_LOG_STATS
    /* Logging can be fully removed at compile time for production timing tests. */
    kaf_log_sample(ki, val, output, mode,
                   (val >= prev_raw) ? (val - prev_raw) : (prev_raw - val),
                   (output >= val_pre) ? (output - val_pre) : (val_pre - output));
#else
    (void)prev_raw;
    (void)mode;
#endif
    return output;
}

#if KAF_ENABLE_LOG_STATS
void kaf_log_enable_key(uint8_t ki, uint8_t enable)
{
    if ((uint32_t)ki >= (uint32_t)KBD_KEY_MAX) return;

    UINT old_posture = tx_interrupt_control(TX_INT_DISABLE);
    s_kaf_log_enabled[ki] = (enable != 0u) ? 1u : 0u;
    memset(&s_kaf_log[ki], 0, sizeof(s_kaf_log[ki]));
#if (KAF_LOG_DECIMATION > 1u)
    s_kaf_log_divider[ki] = 0u;
#endif
    tx_interrupt_control(old_posture);
}

void kaf_log_enable_all(uint8_t enable)
{
    /* Prefer calling before scan starts. If called live, keep each IRQ-off
     * section limited to one key's accumulator rather than the whole array.
     */
    for (uint32_t i = 0; i < (uint32_t)KBD_KEY_MAX; ++i) {
        UINT old_posture = tx_interrupt_control(TX_INT_DISABLE);
        s_kaf_log_enabled[i] = (enable != 0u) ? 1u : 0u;
        memset(&s_kaf_log[i], 0, sizeof(s_kaf_log[i]));
#if (KAF_LOG_DECIMATION > 1u)
        s_kaf_log_divider[i] = 0u;
#endif
        tx_interrupt_control(old_posture);
    }
    s_kaf_log_cursor = 0u;
}

uint8_t kaf_log_dump_key(uint8_t ki)
{
    if ((uint32_t)ki >= (uint32_t)KBD_KEY_MAX) return 0u;
    if (s_kaf_log_enabled[ki] == 0u) return 0u;

    kaf_log_stats_t snap;
    UINT old_posture = tx_interrupt_control(TX_INT_DISABLE);
    if (s_kaf_log[ki].n < KAF_LOG_MIN_SAMPLES) {
        tx_interrupt_control(old_posture);
        return 0u;
    }
    snap = s_kaf_log[ki];
    memset(&s_kaf_log[ki], 0, sizeof(s_kaf_log[ki]));
    tx_interrupt_control(old_posture);

    float n = (float)snap.n;
    float raw_mean_delta = snap.raw_sum_delta / n;
    float out_mean_delta = snap.out_sum_delta / n;
    float raw_var = snap.raw_sum_delta_sq / n - raw_mean_delta * raw_mean_delta;
    float out_var = snap.out_sum_delta_sq / n - out_mean_delta * out_mean_delta;
    if (raw_var < 0.0f) raw_var = 0.0f;
    if (out_var < 0.0f) out_var = 0.0f;

    float raw_mean = snap.raw_base + raw_mean_delta;
    float out_mean = snap.out_base + out_mean_delta;
    float raw_pp = snap.raw_max - snap.raw_min;
    float out_pp = snap.out_max - snap.out_min;
    float raw_sd = sqrtf(raw_var);
    float out_sd = sqrtf(out_var);

    uint32_t r_mean = kaf_to_x10(raw_mean);
    uint32_t r_min = kaf_to_x10(snap.raw_min);
    uint32_t r_max = kaf_to_x10(snap.raw_max);
    uint32_t r_pp = kaf_to_x10(raw_pp);
    uint32_t r_pp_mv = kaf_to_x100(raw_pp / KAF_COUNTS_PER_MV);
    uint32_t r_sd = kaf_to_x100(raw_sd);
    uint32_t r_sd_mv = kaf_to_x1000(raw_sd / KAF_COUNTS_PER_MV);
    uint32_t r_step = kaf_to_x10(snap.raw_step_abs_max);

    uint32_t o_mean = kaf_to_x10(out_mean);
    uint32_t o_min = kaf_to_x10(snap.out_min);
    uint32_t o_max = kaf_to_x10(snap.out_max);
    uint32_t o_pp = kaf_to_x10(out_pp);
    uint32_t o_pp_mv = kaf_to_x100(out_pp / KAF_COUNTS_PER_MV);
    uint32_t o_sd = kaf_to_x100(out_sd);
    uint32_t o_sd_mv = kaf_to_x1000(out_sd / KAF_COUNTS_PER_MV);
    uint32_t o_step = kaf_to_x10(snap.out_step_abs_max);

    KAF_LOG_PRINTF(
        "[KAF] ki=%u n=%lu "
        "RAW mean=%lu.%01lu min=%lu.%01lu max=%lu.%01lu "
        "PP=%lu.%01lu(%lu.%02lu mV) SD=%lu.%02lu cnt(%lu.%03lu mV) dMax=%lu.%01lu | "
        "OUT mean=%lu.%01lu min=%lu.%01lu max=%lu.%01lu "
        "PP=%lu.%01lu(%lu.%02lu mV) SD=%lu.%02lu cnt(%lu.%03lu mV) dMax=%lu.%01lu | "
        "mode S/D/F/T=%lu/%lu/%lu/%lu\r\n",
        (unsigned int)ki, (unsigned long)snap.n,
        (unsigned long)(r_mean / 10u), (unsigned long)(r_mean % 10u),
        (unsigned long)(r_min / 10u), (unsigned long)(r_min % 10u),
        (unsigned long)(r_max / 10u), (unsigned long)(r_max % 10u),
        (unsigned long)(r_pp / 10u), (unsigned long)(r_pp % 10u),
        (unsigned long)(r_pp_mv / 100u), (unsigned long)(r_pp_mv % 100u),
        (unsigned long)(r_sd / 100u), (unsigned long)(r_sd % 100u),
        (unsigned long)(r_sd_mv / 1000u), (unsigned long)(r_sd_mv % 1000u),
        (unsigned long)(r_step / 10u), (unsigned long)(r_step % 10u),
        (unsigned long)(o_mean / 10u), (unsigned long)(o_mean % 10u),
        (unsigned long)(o_min / 10u), (unsigned long)(o_min % 10u),
        (unsigned long)(o_max / 10u), (unsigned long)(o_max % 10u),
        (unsigned long)(o_pp / 10u), (unsigned long)(o_pp % 10u),
        (unsigned long)(o_pp_mv / 100u), (unsigned long)(o_pp_mv % 100u),
        (unsigned long)(o_sd / 100u), (unsigned long)(o_sd % 100u),
        (unsigned long)(o_sd_mv / 1000u), (unsigned long)(o_sd_mv % 1000u),
        (unsigned long)(o_step / 10u), (unsigned long)(o_step % 10u),
        (unsigned long)snap.static_n,
        (unsigned long)snap.dynamic_n,
        (unsigned long)snap.fast_n,
        (unsigned long)snap.settle_n);

    return 1u;
}

uint8_t kaf_log_dump_next(void)
{
    for (uint32_t checked = 0; checked < (uint32_t)KBD_KEY_MAX; ++checked) {
        uint8_t ki = s_kaf_log_cursor;
        ++s_kaf_log_cursor;
        if ((uint32_t)s_kaf_log_cursor >= (uint32_t)KBD_KEY_MAX) s_kaf_log_cursor = 0u;
        if (kaf_log_dump_key(ki) != 0u) return 1u;
    }
    return 0u;
}
#endif /* KAF_ENABLE_LOG_STATS */
