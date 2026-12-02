#ifndef KEY_AF_LOG_H
#define KEY_AF_LOG_H
#include <stdint.h>
#include "kaf_core.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Platform supplies these callbacks. Keep them short; no RTOS dependency here. */
typedef void (*kaf_log_write_fn)(const char *text);
typedef uint32_t (*kaf_log_lock_fn)(void);
typedef void (*kaf_log_unlock_fn)(uint32_t key);

void kaf_log_init(kaf_log_write_fn write_fn, kaf_log_lock_fn lock_fn, kaf_log_unlock_fn unlock_fn);
void kaf_log_enable_key(uint8_t ki, uint8_t enable);
void kaf_log_enable_all(uint8_t enable);
/* Diagnostic wrapper: call instead of kaf_update() while collecting logs. */
float kaf_update_logged(uint8_t ki, float raw_value, float previous_output);
/* Call from a low-priority task; emits at most one completed key window. */
uint8_t kaf_log_dump_key(uint8_t ki);
uint8_t kaf_log_dump_next(void);

#ifdef __cplusplus
}
#endif

#endif /* KEY_AF_LOG_H */
