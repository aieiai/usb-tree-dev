/**
 * @author: rot
 * @brief:  Physical key code snapshot.
 * @note:   Used for routing key release events, 
 *            avoid routing to the wrong key code after layer switch or key change.
 * @date:   2024/07/02
 */
#ifndef KEY_SNAP_H
#define KEY_SNAP_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>

void keysnap_init(void);
void keysnap_give(uint8_t ki, uint32_t code);
uint32_t keysnap_take(uint8_t ki);
uint32_t keysnap_peek(uint8_t ki);
void keysnap_clear_ms(void);

#ifdef __cplusplus
}
#endif

#endif  /* KEY_SNAP_H */
