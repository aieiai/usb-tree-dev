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
#include "keyaf_config.h"
#include "kbd_config.h"


typedef struct {
    /* Most recent raw samples: v1 is newest, v4 is oldest. */
    float   v1, v2, v3, v4, median_v;
    float   trend_start;
    uint8_t trend_dir;       /* 0 = none, 1 = increasing, 2 = decreasing. */
    uint8_t trend_count;
    uint8_t motion;
    uint8_t hold_count;
    uint8_t settle_count;
    uint8_t mode;
    uint8_t initialized;
} kaf_state_t;

static kaf_state_t s_kaf[KBD_KEY_MAX];


/*
 * A fixed sorting network for 5 values. It performs exactly 9 compare-swaps.
 * Only x2 (the median) is needed. This replaces insertion sort + local array.
 */
#define KAF_CSWAP(a, b) do { if ((a) > (b)) { float kaf_tmp_ = (a); (a) = (b); (b) = kaf_tmp_; } } while (0)

static inline float kaf_median5(float a, float b, float c, float d, float e)
{
    KAF_CSWAP(a, b); KAF_CSWAP(d, e); KAF_CSWAP(c, e);
    KAF_CSWAP(c, d); KAF_CSWAP(a, d); KAF_CSWAP(a, c);
    KAF_CSWAP(b, e); KAF_CSWAP(b, d); KAF_CSWAP(b, c);
    return c;
}

void keyaf_init(void)
{
    memset(s_kaf, 0, sizeof(s_kaf));
}

float keyaf_update(uint8_t ki, float v, float vpre)
{
    kaf_state_t *p = &s_kaf[ki];
    const keyaf_cfg_t *pcfg = &kaf_cfg;

    if (p->initialized == 0) {
        p->v1 = p->v2 = p->v3 = p->v4 = v;
        p->median_v = p->trend_start = v;
        p->trend_dir = p->trend_count = p->motion = 0;
        p->hold_count = p->settle_count = 0;
        p->mode = (uint8_t)KAF_MODE_STATIC;
        p->initialized = 1;
        return v;
    }

    /* Median of current + 4 previous raw ADC samples. */
    float med = kaf_median5(v, p->v1, p->v2, p->v3, p->v4);

    /* Shift only the four history values used by median-5. */
    p->v4 = p->v3;
    p->v3 = p->v2;
    p->v2 = p->v1;
    p->v1 = v;

    float step = med - p->median_v;
    uint8_t dir = (step >= (pcfg->trend_step_mv * pcfg->counts_per_mv)) ? 1u :
                  ((step <= (-1 * pcfg->trend_step_mv * pcfg->counts_per_mv)) ? 2u : 0u);
    if (dir != 0u) {
        if (dir == p->trend_dir) {
            if (p->trend_count < pcfg->trend_confirm_samples) ++p->trend_count;
        }
        else {
            p->trend_dir = dir;
            p->trend_count = 1;
            p->trend_start = p->median_v;
        }
    }
    else {
        p->trend_dir = 0;
        p->trend_count = 0;
        p->trend_start = med;
    }

    uint8_t trend = 0;
    if (p->trend_count >= pcfg->trend_confirm_samples) {
        if ((p->trend_dir == 1) && ((med - p->trend_start) >= (pcfg->trend_total_mv* pcfg->counts_per_mv))) {
            trend = 1;
        }
        else if ((p->trend_dir == 2) && ((p->trend_start - med) >= (pcfg->trend_total_mv* pcfg->counts_per_mv))) {
            trend = 1;
        }
    }

    if ((p->motion == 0) && (trend != 0)) {
        p->motion = 1;
        p->hold_count = pcfg->motion_hold_samples;
        p->settle_count = 0;
    }

    if (p->motion != 0) {
        if (trend != 0) {
            p->hold_count = pcfg->motion_hold_samples;
        }
        else if (p->hold_count > 0) {
            --p->hold_count;
        }
        else {
            p->motion = 0;
            p->settle_count = pcfg->settle_samples;
        }
    }

    float alpha;
    if (p->motion != 0) {
        if ((step >= (pcfg->fast_step_mv * pcfg->counts_per_mv)) || (step <= (-1 * pcfg->fast_step_mv * pcfg->counts_per_mv))) {
            alpha = pcfg->alpha_fast;
            p->mode = (uint8_t)KAF_MODE_FAST;
        }
        else {
            alpha = pcfg->alpha_dynamic;
            p->mode = (uint8_t)KAF_MODE_DYNAMIC;
        }
    }
    else if (p->settle_count > 0) {
        alpha = pcfg->alpha_settle;
        p->mode = (uint8_t)KAF_MODE_SETTLE;
        --p->settle_count;
    }
    else {
        alpha = pcfg->alpha_static;
        p->mode = (uint8_t)KAF_MODE_STATIC;
    }

    p->median_v = med;
    return vpre + alpha * (med - vpre);
}

kaf_mode_t keyaf_get_mode(uint8_t ki)
{
    return (kaf_mode_t)s_kaf[ki].mode;
}

