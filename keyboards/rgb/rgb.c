/**
 * @Author: wj
 * @Brief:  rgb .
 * @Date:   2024/07/02
 */
#include "rgb.h"
#include "db.h"
#include "board.h"
#include "drv_ws2812.h"
#include "rgb_effect.h"
#include "hal_gpio.h"

#define TAG "rgb: "

obr_t g_obr;

static bool _obr_valid(void)
{
    return (g_obr.magic == MAGIC_OBR) &&
           (g_obr.version == OBR_VER) &&
           (memchr(g_obr.name, 0, sizeof(g_obr.name)) != NULL);
}

static void _obr_load_defaults(void)
{
    memset(&g_obr, 0, sizeof(g_obr));
    g_obr.magic = MAGIC_OBR;
    g_obr.version = OBR_VER;
    (void)strncpy((char *)g_obr.name, "RGB", sizeof(g_obr.name) - 1U);
}

/**
 * @brief:  
 * @param:  None
 * @return: None
 */
rotsta_t obr_db_register(void)
{
    rotsta_t result = rotsta_success;
    result = db_register(DB_ITEM_OBR, &g_obr, (uint32_t)sizeof(g_obr));
    if (result != rotsta_success) {
        printf(TAG "obr register failed: 0x%08x\r\n", (unsigned)result);
        return result;
    }

    if (!_obr_valid()) {
        printf(TAG "obr invalid (magic=0x%08x ver=%u), write defaults\r\n", (unsigned)g_obr.magic, (unsigned)g_obr.version);
        _obr_load_defaults();
        result = db_update(DB_ITEM_OBR, DB_SAVE_TY_NOW);
        if (result != rotsta_success) {
            printf(TAG "obr default save failed: 0x%08x\r\n", (unsigned)result);
        }
    }

    return result;
}

rotsta_t rgb_init(void)
{
    hpm_stat_t stat;

    stat = drv_ws2812_init();
    if (stat != status_success) {
        printf(TAG "ws2812 init failed: 0x%08x\r\n", (unsigned)stat);
        return rotsta_fail;
    }

    hal_gpio_rgb_power_en(true);
    /* 灯珠上电后需要一小段复位时间才能接收第一帧数据 */
    board_delay_ms(2);

    return rgb_effect_init();
}
