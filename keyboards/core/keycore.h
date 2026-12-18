#ifndef KEY_CORE_H
#define KEY_CORE_H

#include "rotsta.h"

#ifdef __cplusplus
extern "C" {
#endif


enum {
    KEYCORE_DIRTY_KBD = (0x01 << 0),
    KEYCORE_DIRTY_CSM = (0x01 << 1),
    KEYCORE_DIRTY_SYS = (0x01 << 2),
};

extern uint32_t core_freq_mhz;

void keycore_dirty_set(uint8_t mask);
rotsta_t keycore_init(void);

#ifdef __cplusplus
}
#endif

#endif  /* KEY_CORE_H */
