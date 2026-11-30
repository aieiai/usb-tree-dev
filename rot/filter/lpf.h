#ifndef LPF_H
#define LPF_H

#include <stdint.h>


float lpf_dynamic_update(uint8_t ki, float val, float val_pre);

#endif
