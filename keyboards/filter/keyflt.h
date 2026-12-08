#ifndef KEY_FILTER_H
#define KEY_FILTER_H

#include <stdint.h>

typedef struct {
    uint32_t update_count;
    uint32_t fast_candidate_count;
    uint32_t fast_enter_count;
    uint32_t fast_direct_count;
    uint32_t hold_reload_count;
    uint32_t hold_alpha_count;
    uint32_t alpha_full_count;
    uint32_t max_raw_residual;
    uint32_t max_filter_residual;
} keyflt_diag_t;

void keyflt_init(uint8_t ki, uint16_t x);
uint16_t keyflt_update(uint8_t ki, uint16_t x);

void keyflt_diag_reset(uint8_t ki);
void keyflt_diag_get(uint8_t ki, keyflt_diag_t *out);

#endif /* KEY_FILTER_H */
