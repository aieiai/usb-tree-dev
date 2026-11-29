#ifndef KEY_HID_H
#define KEY_HID_H

#include <stdint.h>
#include <stdbool.h>

void keyhid_init(void);
bool keyhid_send(const uint8_t *report, uint16_t len);
void keyhid_queue_clear(void);

#endif  /* KEY_HID_H */
