/**
 * @Author: 
 * @Brief:  key advanced.
 * @Date:   2024/07/02
 */

#ifndef KEY_ADVANCED_H
#define KEY_ADVANCED_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "rotsta.h"
#include "keycode.h"

#define MAGIC_OBA 0x41424F5FU /* "_OBA" */
#define OBA_VER   1U

/* on-board advanced */
typedef struct {
    uint32_t magic;
    uint32_t crc32;
    uint32_t version;
    uint8_t  name[32];

} __attribute__((aligned(4))) oba_t;

extern oba_t g_oba;

rotsta_t oba_db_register(void);
rotsta_t keyadv_init(void);


#endif /* KEY_ADVANCED_H */
