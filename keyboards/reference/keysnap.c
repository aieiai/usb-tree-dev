/**
 * @author: rot
 * @brief:  Physical key code snapshot.
 * @note:   Used for routing key release events, 
 *            avoid routing to the wrong key code after layer switch or key change.
 * @date:   2024/07/02
 */
#include "keysnap.h"
#include "keycode.h"
#include "kbd_config.h"
#include <string.h>

static uint32_t keysnapshot[KBD_KEY_MAX];

void keysnap_init(void)
{
    memset(keysnapshot, 0, sizeof(keysnapshot));
}

void keysnap_give(uint8_t ki, uint32_t code)
{
    keysnapshot[ki] = code;
}

uint32_t keysnap_take(uint8_t ki)
{
    uint32_t code = keysnapshot[ki];
    keysnapshot[ki] = 0U;
    return code;
}

uint32_t keysnap_peek(uint8_t ki)
{
    return keysnapshot[ki];
}

void keysnap_clear_ms(void)
{
    for (uint8_t ki = 0U; ki < KBD_KEY_MAX; ki++) {
        rotkc_t *pkc = (rotkc_t *)&keysnapshot[ki];
        if ((pkc->code != 0U) && (pkc->ty == KCT_MS)) {
            pkc->code = 0U;
        }
    }
}
