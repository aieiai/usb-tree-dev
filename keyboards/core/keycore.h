#ifndef KEY_CORE_H
#define KEY_CORE_H

#include "rotsta.h"

#ifdef __cplusplus
extern "C" {
#endif


extern uint32_t core_freq_mhz;
rotsta_t keycore_init(void);

#ifdef __cplusplus
}
#endif

#endif  /* KEY_CORE_H */
