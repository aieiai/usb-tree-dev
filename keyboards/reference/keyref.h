/**
 * @author: rot
 * @brief:  Key reference count.
 * @note:   Used for tracking key press and release events.
 * @date:   2024/07/02
 */
#ifndef KEY_REF_H
#define KEY_REF_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>

void keyref_init(void);
bool keyref_clr(void);
bool keyref_inc(uint8_t code);
bool keyref_dec(uint8_t code);
uint16_t keyref_get_cnt(void);
const uint8_t *keyref_get_list(void);
uint32_t keyref_get_edge(void);

#ifdef __cplusplus
}
#endif

#endif  /* KEY_REF_H */
