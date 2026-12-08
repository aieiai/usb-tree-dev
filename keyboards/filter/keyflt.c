/*
 * Keyboard ADC filter
 * 5-point median + residual-adaptive Q8 LPF + trend-confirmed raw fast path.
 *
 * Normal mode:
 *   5-point median -> residual-adaptive Q8 low-pass.
 *
 * Fast mode:
 *   Detect a consistent movement direction using:
 *     1) median3 - median5 (short-window trend),
 *     2) current raw sample - previous filter output,
 *     3) current raw sample - previous raw sample.
 *   Two consecutive qualifying samples with the same direction enter the
 *   raw direct path. The direct path is held for FAST_HOLD_CNT samples after
 *   the last confirmed trend pair. During fast mode the Q8 state is synced to
 *   raw ADC so the filter can resume without a stale-state jump.
 *
 * All thresholds are global. No per-key noise parameters are added.
 */

#include "keyflt.h"

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>

#include "hpm_common.h"
#include "kbd_config.h"

/* Set to 1 to collect per-key path counters; set to 0 for zero hot-path overhead. */
#ifndef KEY_FLT_DIAG_ENABLE
#    define KEY_FLT_DIAG_ENABLE        (1u)
#endif

#ifndef KEY_FLT_STATIC_SHIFT
#    define KEY_FLT_STATIC_SHIFT       (6u)      /* static alpha = 1/64 */
#endif
#ifndef KEY_FLT_DYN_TH
#    define KEY_FLT_DYN_TH             (450u)
#endif
#ifndef KEY_FLT_RAMP
#    define KEY_FLT_RAMP               (200u)
#endif
#ifndef KEY_FLT_HOLD_CNT
#    define KEY_FLT_HOLD_CNT           (24u)     /* 3ms @ 8kHz */
#endif
#ifndef KEY_FLT_ALPHA_HOLD
#    define KEY_FLT_ALPHA_HOLD         (24u)     /* 3/32 in Q8 */
#endif

/*
 * Data-driven fast-entry thresholds (global):
 *   FAST_RAW_TH: raw displacement from the previous filter state.
 *   FAST_TREND_TH: abs(median3 - median5), with trend/raw/step signs aligned.
 * Two consecutive qualifying samples of the same direction are required.
 */
#ifndef KEY_FLT_FAST_RAW_TH
#    define KEY_FLT_FAST_RAW_TH        (500u)
#endif
#ifndef KEY_FLT_FAST_TREND_TH
#    define KEY_FLT_FAST_TREND_TH      (350u)
#endif
#ifndef KEY_FLT_FAST_HOLD_CNT
#    define KEY_FLT_FAST_HOLD_CNT     (24u)     /* 3ms @ 8kHz (original behavior) */
#endif

#define KEY_FLT_ALPHA_Q8               (256u)
#define KEY_FLT_ALPHA_MIN              (KEY_FLT_ALPHA_Q8 >> KEY_FLT_STATIC_SHIFT)
#define KEY_FLT_NOISE_N                (KEY_FLT_DYN_TH - KEY_FLT_RAMP)
#define KEY_FLT_SIGN_POS               (1u)
#define KEY_FLT_SIGN_NEG               (2u)

/* Compile-time slope: no run-time division in the sampling hot path. */
#define KEY_FLT_ALPHA_SLOPE_Q8 \
    (((KEY_FLT_ALPHA_Q8 - KEY_FLT_ALPHA_MIN) * 256u + KEY_FLT_RAMP - 1u) / KEY_FLT_RAMP)

#if (KEY_FLT_DYN_TH <= KEY_FLT_RAMP)
#    error "KEY_FLT_DYN_TH must be greater than KEY_FLT_RAMP"
#endif
#if (KEY_FLT_STATIC_SHIFT > 8u)
#    error "KEY_FLT_STATIC_SHIFT must be <= 8"
#endif
#if (KEY_FLT_FAST_RAW_TH == 0u) || (KEY_FLT_FAST_RAW_TH > 65535u)
#    error "KEY_FLT_FAST_RAW_TH must be in range 1..65535"
#endif
#if (KEY_FLT_FAST_TREND_TH == 0u) || (KEY_FLT_FAST_TREND_TH > 65535u)
#    error "KEY_FLT_FAST_TREND_TH must be in range 1..65535"
#endif
#if (KEY_FLT_FAST_HOLD_CNT == 0u) || (KEY_FLT_FAST_HOLD_CNT > 255u)
#    error "KEY_FLT_FAST_HOLD_CNT must be in range 1..255"
#endif

typedef struct {
    /* Four previous raw ADC samples, newest first. */
    uint16_t h1;
    uint16_t h2;
    uint16_t h3;
    uint16_t h4;

    int32_t  y_q8;
    uint8_t  init;
    uint8_t  hold;

    /* Motion confirmation / raw fast-path state. */
    uint8_t  motion_pending;
    uint8_t  motion_sign;
    uint8_t  fast_active;
    uint8_t  fast_hold;
} key_flt_t;

static key_flt_t m_key_flt[KBD_KEY_MAX];
#if (KEY_FLT_DIAG_ENABLE != 0u)
static keyflt_diag_t m_key_flt_diag[KBD_KEY_MAX];
#endif

#define _cswap_u16(a, b) do { if ((a) > (b)) { uint16_t t_ = (a); (a) = (b); (b) = t_; } } while (0)

/* 3-point median: three compare-swaps. */
static inline uint16_t _median3(uint16_t a, uint16_t b, uint16_t c)
{
    _cswap_u16(a, b);
    _cswap_u16(b, c);
    _cswap_u16(a, b);
    return b;
}

/* 5-point median: fixed 9-comparator sorting network. */
static inline uint16_t _median5(uint16_t a, uint16_t b, uint16_t c, uint16_t d, uint16_t e)
{
    _cswap_u16(a, b);
    _cswap_u16(d, e);
    _cswap_u16(c, e);
    _cswap_u16(c, d);
    _cswap_u16(a, d);
    _cswap_u16(a, c);
    _cswap_u16(b, e);
    _cswap_u16(b, d);
    _cswap_u16(b, c);
    return c;
}

static inline uint32_t _abs_i32(int32_t value)
{
    return (value < 0) ? (uint32_t)(-value) : (uint32_t)value;
}

static inline uint8_t _sign_i32(int32_t value)
{
    return (value >= 0) ? KEY_FLT_SIGN_POS : KEY_FLT_SIGN_NEG;
}

void keyflt_diag_reset(uint8_t ki)
{
#if (KEY_FLT_DIAG_ENABLE != 0u)
    if (ki < KBD_KEY_MAX) {
        (void)memset(&m_key_flt_diag[ki], 0, sizeof(m_key_flt_diag[ki]));
    }
#else
    (void)ki;
#endif
}

void keyflt_diag_get(uint8_t ki, keyflt_diag_t *out)
{
    if (out == NULL) {
        return;
    }
#if (KEY_FLT_DIAG_ENABLE != 0u)
    if (ki < KBD_KEY_MAX) {
        *out = m_key_flt_diag[ki];
    } else {
        (void)memset(out, 0, sizeof(*out));
    }
#else
    (void)ki;
    (void)memset(out, 0, sizeof(*out));
#endif
}

void keyflt_init(uint8_t ki, uint16_t x)
{
    key_flt_t *p;

    if (ki >= KBD_KEY_MAX) {
        return;
    }

    p = &m_key_flt[ki];
    keyflt_diag_reset(ki);

    p->h1 = x;
    p->h2 = x;
    p->h3 = x;
    p->h4 = x;
    p->y_q8 = ((int32_t)x << 8);
    p->init = 1u;
    p->hold = 0u;
    p->motion_pending = 0u;
    p->motion_sign = 0u;
    p->fast_active = 0u;
    p->fast_hold = 0u;
}

uint16_t keyflt_update(uint8_t ki, uint16_t x)
{
    key_flt_t *p;
    uint16_t med5;
    uint16_t med3 = 0u;
    uint16_t prev_raw;
    int32_t y_int;
    int32_t raw_r;
    int32_t trend = 0;
    int32_t step = 0;
    int32_t r;
    uint32_t raw_e;
    uint32_t trend_e = 0u;
    uint32_t e;
    uint32_t z;
    uint32_t aq;
    uint8_t trend_sign = 0u;
    uint8_t candidate = 0u;
    uint8_t confirmed = 0u;

    if (ki >= KBD_KEY_MAX) {
        return x;
    }

    p = &m_key_flt[ki];
#if (KEY_FLT_DIAG_ENABLE != 0u)
    m_key_flt_diag[ki].update_count++;
#endif

    if (p->init == 0u) {
        p->init = 1u;
        p->h1 = x;
        p->h2 = x;
        p->h3 = x;
        p->h4 = x;
        p->y_q8 = ((int32_t)x << 8);
        p->hold = 0u;
        p->motion_pending = 0u;
        p->motion_sign = 0u;
        p->fast_active = 0u;
        p->fast_hold = 0u;
        return x;
    }
 
    if ((x == p->h1) && (x == p->h2) && (x == p->h3) && (x == p->h4) &&
        (p->y_q8 == ((int32_t)x << 8)) &&
        (p->fast_active == 0u) && (p->motion_pending == 0u)) {
        if (p->hold > 0u) {
            p->hold--;
        }
        return x;
    }

    prev_raw = p->h1;
    med5 = _median5(x, p->h1, p->h2, p->h3, p->h4);

    /* Previous filter state is used for the raw displacement test. */
    y_int = (p->y_q8 >> 8);
    raw_r = (int32_t)x - y_int;
    raw_e = _abs_i32(raw_r);

    /*
     * Compute median3 only when needed: on the fast path or when the raw
     * displacement is large enough to be a possible fast-entry sample.
     */
    if ((p->fast_active != 0u) || (raw_e >= KEY_FLT_FAST_RAW_TH)) {
        med3 = _median3(x, p->h1, p->h2);
        trend = (int32_t)med3 - (int32_t)med5;
        step = (int32_t)x - (int32_t)prev_raw;
        trend_e = _abs_i32(trend);
        trend_sign = _sign_i32(trend);

        if ((trend_e >= KEY_FLT_FAST_TREND_TH) &&
            (trend != 0) &&
            (step != 0) &&
            (_sign_i32(step) == trend_sign)) {
            if (p->fast_active != 0u) {
                /* Once in fast mode, trend + raw-step direction renew the hold. */
                candidate = 1u;
            } else if ((raw_e >= KEY_FLT_FAST_RAW_TH) &&
                       (_sign_i32(raw_r) == trend_sign)) {
                candidate = 1u;
            }
        }
    }
#if (KEY_FLT_DIAG_ENABLE != 0u)
    if (candidate != 0u) {
        m_key_flt_diag[ki].fast_candidate_count++;
    }
    if (raw_e > m_key_flt_diag[ki].max_raw_residual) {
        m_key_flt_diag[ki].max_raw_residual = raw_e;
    }
#endif

    /* Shift raw history after all current-sample median calculations. */
    p->h4 = p->h3;
    p->h3 = p->h2;
    p->h2 = p->h1;
    p->h1 = x;

    /* Require two consecutive qualifying samples in the same direction. */
    if (candidate != 0u) {
        if ((p->motion_pending != 0u) && (p->motion_sign == trend_sign)) {
            p->motion_pending = 0u;
            p->motion_sign = 0u;
            confirmed = 1u;
        } else {
            p->motion_pending = 1u;
            p->motion_sign = trend_sign;
        }
    } else {
        p->motion_pending = 0u;
        p->motion_sign = 0u;
    }

    if (confirmed != 0u) {
#if (KEY_FLT_DIAG_ENABLE != 0u)
        m_key_flt_diag[ki].fast_enter_count++;
#endif
        p->fast_active = 1u;
        p->fast_hold = KEY_FLT_FAST_HOLD_CNT;
    }

    /*
     * Original fast path: raw ADC direct output. A renewed confirmed trend
     * restarts the hold timer; otherwise the path expires after FAST_HOLD_CNT.
     */
    if (p->fast_active != 0u) {
        if ((confirmed == 0u) && (p->fast_hold > 0u)) {
            p->fast_hold--;
        }

        if ((p->fast_hold > 0u) || (confirmed != 0u)) {
#if (KEY_FLT_DIAG_ENABLE != 0u)
            m_key_flt_diag[ki].fast_direct_count++;
#endif
            p->y_q8 = ((int32_t)x << 8);
            p->hold = KEY_FLT_HOLD_CNT;
            return x;
        }

        p->fast_active = 0u;
        p->motion_pending = 0u;
        p->motion_sign = 0u;
        /* Keep the original post-motion faster convergence behavior. */
        p->hold = KEY_FLT_HOLD_CNT;
    }

    /* Normal path: residual-adaptive Q8 first-order low-pass. */
    r = (int32_t)med5 - y_int;
    e = _abs_i32(r);
    z = (e > KEY_FLT_NOISE_N) ? (e - KEY_FLT_NOISE_N) : 0u;
#if (KEY_FLT_DIAG_ENABLE != 0u)
    if (e > m_key_flt_diag[ki].max_filter_residual) {
        m_key_flt_diag[ki].max_filter_residual = e;
    }
#endif

    if (z >= KEY_FLT_RAMP) {
        aq = KEY_FLT_ALPHA_Q8;  /* exact alpha = 1.0 */
#if (KEY_FLT_DIAG_ENABLE != 0u)
        m_key_flt_diag[ki].alpha_full_count++;
#endif
    } else {
        aq = KEY_FLT_ALPHA_MIN + ((z * KEY_FLT_ALPHA_SLOPE_Q8 + 128u) >> 8);
        if (aq > KEY_FLT_ALPHA_Q8) {
            aq = KEY_FLT_ALPHA_Q8;
        }
    }

    /* Original HOLD behavior is intentionally unchanged in this patch. */
    if (e > KEY_FLT_NOISE_N) {
        p->hold = KEY_FLT_HOLD_CNT;
#if (KEY_FLT_DIAG_ENABLE != 0u)
        m_key_flt_diag[ki].hold_reload_count++;
#endif
    } else if (p->hold > 0u) {
        p->hold--;
    }

    if ((p->hold > 0u) && (aq < KEY_FLT_ALPHA_HOLD)) {
        aq = KEY_FLT_ALPHA_HOLD;
#if (KEY_FLT_DIAG_ENABLE != 0u)
        m_key_flt_diag[ki].hold_alpha_count++;
#endif
    }

    p->y_q8 += r * (int32_t)aq;
    return (uint16_t)((p->y_q8 + 128) >> 8);
}
