#ifndef KEY_FILTER_H
#define KEY_FILTER_H

#include <stdint.h>


void keyflt_init(uint8_t ki, uint16_t x);
uint16_t keyflt_update(uint8_t ki, uint16_t x);

#endif /* KEY_FILTER_H */
