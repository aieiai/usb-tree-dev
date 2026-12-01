#ifndef KEY_AF_H
#define KEY_AF_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Call once before starting the sensor scan task. */
void kaf_init(void);

/* Main 8 kHz update: ki = key index, val = current raw ADC value,
 * val_pre = previous filtered output. Returns the new filtered output.
 */
float kaf_update(uint8_t ki, float val, float val_pre);


#ifndef KAF_ENABLE_LOG_STATS
#define KAF_ENABLE_LOG_STATS 1
#endif

#if KAF_ENABLE_LOG_STATS
void kaf_log_enable_key(uint8_t ki, uint8_t enable);
void kaf_log_enable_all(uint8_t enable);
uint8_t kaf_log_dump_key(uint8_t ki);
uint8_t kaf_log_dump_next(void);
#endif

#ifdef __cplusplus
}
#endif

#endif /* KEY_AF_H */
