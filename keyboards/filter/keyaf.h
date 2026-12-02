#ifndef KEY_AF_H
#define KEY_AF_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    KAF_MODE_STATIC = 0,
    KAF_MODE_DYNAMIC = 1,
    KAF_MODE_FAST = 2,
    KAF_MODE_SETTLE = 3
} kaf_mode_t;

/* Call once before enabling the sensor scan task. */
void keyaf_init(void);
/* Per-key update. Input/output values are ADC counts. */
float keyaf_update(uint8_t ki, float v, float vpre);
/* Last mode selected by keyaf_update(), useful for optional diagnostics. */
kaf_mode_t keyaf_get_mode(uint8_t ki);


#ifdef __cplusplus
}
#endif

#endif /* KEY_AF_H */
