#ifndef KEY_AF_CONFIG_H
#define KEY_AF_CONFIG_H
#include <stdint.h>

typedef struct
{
    float alpha_static;
    float alpha_dynamic;
    float alpha_fast;
    float alpha_settle;

    float counts_per_mv;
    float trend_step_mv;
    float trend_total_mv;
    float fast_step_mv;

    uint16_t trend_confirm_samples;
    uint16_t motion_hold_samples;
    uint16_t settle_samples;
    uint32_t sample_rate_hz;
} keyaf_cfg_t;

extern const keyaf_cfg_t kaf_cfg;

#define KEYAF_42_CFG_INIT(conv_r, rate) \
    (keyaf_cfg_t) {                     \
        .alpha_static = 0.01f,          \
        .alpha_dynamic = 0.75f,         \
        .alpha_fast = 0.90f,            \
        .alpha_settle = 0.20f,          \
        .counts_per_mv = (conv_r),      \
        .trend_step_mv = 2.0f,          \
        .trend_total_mv = 15.0f,        \
        .fast_step_mv = 10.0f,          \
        .trend_confirm_samples = 4,     \
        .motion_hold_samples = 4,       \
        .settle_samples = 3,            \
        .sample_rate_hz = (rate),       \
    }



#endif
