/*
 * Keyboard ADC filter
 * 5-point median + residual-adaptive Q8 LPF + raw fast-bypass.
 *
 * Design:
 *   1) The normal path uses a 5-point median to reject isolated random spikes.
 *   2) The median output is smoothed by the original residual-adaptive Q8 LPF.
 *   3) A large raw displacement is confirmed by two consecutive samples on
 *      the same side of the current output. The confirming sample enters the
 *      fast path and is output directly. This avoids reacting to one isolated
 *      raw spike while limiting fast-path detection to one sample interval
 *      after the first over-threshold sample.
 *   4) While fast mode is active, raw samples are passed through until the
 *      5-point median catches up within FAST_EXIT_TH.
 *   5) The original HOLD behavior is retained after movement.
 *
 * All thresholds are global. There are no per-key noise parameters.
 */

#include "keyflt.h"

#include <string.h>
#include <stdbool.h>

#include "hpm_common.h"
#include "kbd_config.h"

#define KEY_FLT_ALPHA_Q8        (256)
#define KEY_FLT_STATIC_SHIFT    (6)      /* static smoothing, alpha = 1 / ( 1 << KEY_FLT_STATIC_SHIFT ). */
#define KEY_FLT_DYN_TH          (450)    /* adaptive follow threshold */
#define KEY_FLT_RAMP            (200)    /* Adaptive ramp width, alpha */
#define KEY_FLT_HOLD_CNT        (24)     /* Dynamically hold the number of samples, 3ms at 8kHz */
#define KEY_FLT_ALPHA_MIN       (KEY_FLT_ALPHA_Q8 >> KEY_FLT_STATIC_SHIFT)
#define KEY_FLT_ALPHA_HOLD      (24)     /* Minimum hold period coefficient, 3/32 in Q8 */
#define KEY_FLT_NOISE_N         (KEY_FLT_DYN_TH - KEY_FLT_RAMP)

/*
 * The largest measured 1-second static peak-to-peak noise is 1835 LSB.
 * 2048 LSB is deliberately above that measured envelope. A raw event must
 * exceed this threshold on two consecutive samples with the same polarity.
 * This is a shared/global threshold, not a per-key setting.
 */
#define KEY_FLT_FAST_BYPASS_TH     (2048)

/* Exit fast mode after the 5-point median has caught up sufficiently. */
#define KEY_FLT_FAST_EXIT_TH       (250)


/* Compile-time reciprocal slope; no run-time division in the hot path. */
#define KEY_FLT_ALPHA_SLOPE_Q8      (((KEY_FLT_ALPHA_Q8 - KEY_FLT_ALPHA_MIN) * 256u + KEY_FLT_RAMP - 1) / KEY_FLT_RAMP)

#if (KEY_FLT_DYN_TH <= KEY_FLT_RAMP)
#    error "KEY_FLT_DYN_TH must be greater than KEY_FLT_RAMP"
#endif
#if (KEY_FLT_STATIC_SHIFT > 8)
#    error "KEY_FLT_STATIC_SHIFT must be <= 8"
#endif
#if (KEY_FLT_FAST_BYPASS_TH == 0) || (KEY_FLT_FAST_BYPASS_TH > 65535)
#    error "KEY_FLT_FAST_BYPASS_TH must be in range 1..65535"
#endif
#if (KEY_FLT_FAST_EXIT_TH == 0) || (KEY_FLT_FAST_EXIT_TH > 65535)
#    error "KEY_FLT_FAST_EXIT_TH must be in range 1..65535"
#endif

#define KEY_FLT_SIGN_POS              (1)
#define KEY_FLT_SIGN_NEG              (2)

typedef struct {
    /* Four previous raw samples, newest first. */
    uint16_t h1, h2, h3, h4; // x[n-1] ~ x[n-4]
    int32_t  y_q8; // filter output in Q8 fixed point, Avoid small residuals being truncated by the integer type
    uint8_t  init;
    uint8_t  hold; // Dynamic hold count
    uint8_t  bypass_pending; // first over-threshold raw sample observed */
    uint8_t  bypass_sign; // polarity of pending raw displacement */
    uint8_t  fast_active; // raw direct path active */
} keyflt_t;

static keyflt_t m_key_flt[KBD_KEY_MAX];

#define SWAP_U16(a, b) if ((a) > (b)) { uint16_t t_ = (a); (a) = (b); (b) = t_; }
#define ABS_I32(value) ((value < 0) ? (uint32_t)(-value) : (uint32_t)value)

/* Fixed 9-comparator network; returns the median of five uint16_t values. */

static inline uint16_t _keyflt_median5(uint16_t a, uint16_t b, uint16_t c, uint16_t d, uint16_t e)
{
    SWAP_U16(a, b); SWAP_U16(d, e); SWAP_U16(c, e);
    SWAP_U16(c, d); SWAP_U16(a, d); SWAP_U16(a, c);
    SWAP_U16(b, e); SWAP_U16(b, d); SWAP_U16(b, c);
    return c;
}

uint16_t keyflt_update(uint8_t ki, uint16_t x)
{
    keyflt_t *p = &m_key_flt[ki];
    uint8_t raw_sign;
    uint16_t med;
    int32_t r, raw_r, y_int;
    uint32_t raw_e, e, z, aq;

    /* 5-point median: current sample + four previous raw samples. */
    med = _keyflt_median5(x, p->h1, p->h2, p->h3, p->h4);

    /* Update raw history regardless of the selected output path. */
    p->h4 = p->h3;
    p->h3 = p->h2;
    p->h2 = p->h1;
    p->h1 = x;

    /* Use the integer part of the Q8 state for residual comparisons. */
    y_int = (p->y_q8 >> 8);
    raw_r = (int32_t)x - y_int;
    raw_e = ABS_I32(raw_r);

    /*
     * Fast path already active: keep passing raw samples while the current
     * raw value is still sufficiently far from the median pipeline. Once the
     * median catches up, return to the normal adaptive filter path.
     */
    if (p->fast_active != 0) {
        if (ABS_I32((int32_t)x - (int32_t)med) >= KEY_FLT_FAST_EXIT_TH) {
            p->y_q8 = ((int32_t)x << 8);
            p->hold = KEY_FLT_HOLD_CNT;
            return x;
        }
        p->fast_active = 0;
    }

    /*
     * Large raw displacement fast path.
     * Require two consecutive samples beyond the global threshold and on
     * the same side of the filtered output. A one-sample random spike is
     * therefore still handled by the 5-point median.
     */
    if (raw_e >= KEY_FLT_FAST_BYPASS_TH) {
        raw_sign = (raw_r >= 0) ? KEY_FLT_SIGN_POS : KEY_FLT_SIGN_NEG;
        if ((p->bypass_pending != 0) && (p->bypass_sign == raw_sign)) {
            p->bypass_pending = 0;
            p->bypass_sign = 0;
            p->fast_active = 1;
            p->y_q8 = ((int32_t)x << 8);
            p->hold = KEY_FLT_HOLD_CNT;
            return x;
        }

        p->bypass_pending = 1;
        p->bypass_sign = raw_sign;
    }
    else {
        p->bypass_pending = 0;
        p->bypass_sign = 0;
    }

    /* Normal path: residual-adaptive Q8 first-order low-pass. */
    r = (int32_t)med - y_int;
    e = ABS_I32(r);

    z = (e > KEY_FLT_NOISE_N) ? (e - KEY_FLT_NOISE_N) : 0;
    if (z >= KEY_FLT_RAMP) {
        aq = KEY_FLT_ALPHA_Q8;  // exact alpha = 1.0, KEY_FLT_RAMP
    }
    else {
        aq = KEY_FLT_ALPHA_MIN + ((z * KEY_FLT_ALPHA_SLOPE_Q8 + 128) >> 8);
        if (aq > KEY_FLT_ALPHA_Q8) {
            aq = KEY_FLT_ALPHA_Q8;
        }
    }

    /* Original HOLD behavior: faster convergence after detected movement. */
    if (e > KEY_FLT_NOISE_N) {
        p->hold = KEY_FLT_HOLD_CNT;
    }
    else if (p->hold > 0) {
        p->hold--;
    }

    if ((p->hold > 0) && (aq < KEY_FLT_ALPHA_HOLD)) {
        aq = KEY_FLT_ALPHA_HOLD;
    }

    p->y_q8 += r * (int32_t)aq;

    return (uint16_t)((p->y_q8 + 128) >> 8);
}

void keyflt_init(uint8_t ki, uint16_t x)
{
    keyflt_t *p = &m_key_flt[ki];
    p->y_q8 = ((int32_t)x << 8);
    p->h1 = p->h2 = p->h3 = p->h4 = x;
    p->hold = p->bypass_pending = p->bypass_sign = p->fast_active = 0;
}
