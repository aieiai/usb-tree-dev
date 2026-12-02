#include "kaf_log.h"
#include <stdio.h>
#include <string.h>
#include <math.h>

typedef struct {
    uint32_t n;
    float raw_min, raw_max, raw_base, raw_sum, raw_sum_sq;
    float out_min, out_max, out_base, out_sum, out_sum_sq;
    float raw_step_max, out_step_max;
    uint32_t mode_n[4];
    float previous_raw;
    float previous_out;
    uint8_t have_previous;
} keyaf_log_stats_t;

static keyaf_log_stats_t s_stats[KAF_KEY_COUNT];
static uint8_t s_enabled[KAF_KEY_COUNT];
static uint8_t s_cursor;
static kaf_log_write_fn s_write;
static kaf_log_lock_fn s_lock;
static kaf_log_unlock_fn s_unlock;

static uint32_t kaf_log_lock(void) { return s_lock ? s_lock() : 0u; }
static void kaf_log_unlock(uint32_t key) { if (s_unlock) s_unlock(key); }

void kaf_log_init(kaf_log_write_fn write_fn, kaf_log_lock_fn lock_fn, kaf_log_unlock_fn unlock_fn)
{
    uint32_t key = kaf_log_lock();
    memset(s_stats, 0, sizeof(s_stats));
    memset(s_enabled, 0, sizeof(s_enabled));
    s_cursor = 0u;
    s_write = write_fn;
    s_lock = lock_fn;
    s_unlock = unlock_fn;
    kaf_log_unlock(key);
}

void kaf_log_enable_key(uint8_t ki, uint8_t enable)
{
    if ((uint32_t)ki >= (uint32_t)KAF_KEY_COUNT) return;
    uint32_t key = kaf_log_lock();
    memset(&s_stats[ki], 0, sizeof(s_stats[ki]));
    s_enabled[ki] = enable ? 1u : 0u;
    kaf_log_unlock(key);
}

void kaf_log_enable_all(uint8_t enable)
{
    for (uint32_t i = 0; i < (uint32_t)KAF_KEY_COUNT; ++i) kaf_log_enable_key((uint8_t)i, enable);
    s_cursor = 0u;
}

float kaf_update_logged(uint8_t ki, float raw, float previous_output)
{
    float output = kaf_update(ki, raw, previous_output);
    if ((uint32_t)ki >= (uint32_t)KAF_KEY_COUNT || s_enabled[ki] == 0u) return output;

    keyaf_log_stats_t *s = &s_stats[ki];
    float raw_step = 0.0f, out_step = 0.0f;
    if (s->have_previous) {
        raw_step = raw - s->previous_raw; if (raw_step < 0.0f) raw_step = -raw_step;
        out_step = output - s->previous_out; if (out_step < 0.0f) out_step = -out_step;
    }
    s->previous_raw = raw; s->previous_out = output; s->have_previous = 1u;

    if (s->n == 0u) {
        s->raw_min = s->raw_max = s->raw_base = raw;
        s->out_min = s->out_max = s->out_base = output;
    } else {
        if (raw < s->raw_min) s->raw_min = raw;
        if (raw > s->raw_max) s->raw_max = raw;
        if (output < s->out_min) s->out_min = output;
        if (output > s->out_max) s->out_max = output;
        float rd = raw - s->raw_base, od = output - s->out_base;
        s->raw_sum += rd; s->raw_sum_sq += rd * rd;
        s->out_sum += od; s->out_sum_sq += od * od;
    }
    if (raw_step > s->raw_step_max) s->raw_step_max = raw_step;
    if (out_step > s->out_step_max) s->out_step_max = out_step;
    ++s->mode_n[(unsigned)kaf_get_mode(ki)];
    ++s->n;
    return output;
}

uint8_t kaf_log_dump_key(uint8_t ki)
{
    if ((uint32_t)ki >= (uint32_t)KAF_KEY_COUNT || s_write == 0) return 0u;
    keyaf_log_stats_t snap;
    uint32_t key = kaf_log_lock();
    if (s_stats[ki].n < KAF_LOG_MIN_SAMPLES) { kaf_log_unlock(key); return 0u; }
    snap = s_stats[ki];
    memset(&s_stats[ki], 0, sizeof(s_stats[ki]));
    kaf_log_unlock(key);

    float n = (float)snap.n;
    float rm = snap.raw_base + snap.raw_sum / n;
    float om = snap.out_base + snap.out_sum / n;
    float rv = snap.raw_sum_sq / n - (snap.raw_sum / n) * (snap.raw_sum / n);
    float ov = snap.out_sum_sq / n - (snap.out_sum / n) * (snap.out_sum / n);
    if (rv < 0.0f) rv = 0.0f;
    if (ov < 0.0f) ov = 0.0f;
    float rpp = snap.raw_max - snap.raw_min, opp = snap.out_max - snap.out_min;
    float rsd = sqrtf(rv), osd = sqrtf(ov);
    char line[320];
    (void)snprintf(line, sizeof(line),
        "[KAF] ki=%u n=%lu RAW mean=%.1f PP=%.1f(%.2fmV) SD=%.2f(%.3fmV) dMax=%.1f | OUT mean=%.1f PP=%.1f(%.2fmV) SD=%.2f(%.3fmV) dMax=%.1f | mode S/D/F/T=%lu/%lu/%lu/%lu\r\n",
        (unsigned)ki, (unsigned long)snap.n, rm, rpp, rpp / KAF_COUNTS_PER_MV,
        rsd, rsd / KAF_COUNTS_PER_MV, snap.raw_step_max, om, opp,
        opp / KAF_COUNTS_PER_MV, osd, osd / KAF_COUNTS_PER_MV, snap.out_step_max,
        (unsigned long)snap.mode_n[KAF_MODE_STATIC], (unsigned long)snap.mode_n[KAF_MODE_DYNAMIC],
        (unsigned long)snap.mode_n[KAF_MODE_FAST], (unsigned long)snap.mode_n[KAF_MODE_SETTLE]);
    s_write(line);
    return 1u;
}

uint8_t kaf_log_dump_next(void)
{
    for (uint32_t n = 0; n < (uint32_t)KAF_KEY_COUNT; ++n) {
        uint8_t ki = s_cursor++;
        if ((uint32_t)s_cursor >= (uint32_t)KAF_KEY_COUNT) s_cursor = 0u;
        if (kaf_log_dump_key(ki)) return 1u;
    }
    return 0u;
}
