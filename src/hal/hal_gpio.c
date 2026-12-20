#include "hal_gpio.h"

#include "_pin_defs.h"
#include "gpio.h"

/*
 * 电源控制引脚按芯片平台区分：
 * - HPM5100 板型：RGB 电源 B3，霍尔左右电源 C14/C15；
 * - HPM5300 板型：B0~B11 已作为霍尔 ADC 输入且没有 GPIOC 端口，硬件无这两路
 *   电源控制引脚（常开），相关函数保持空操作。
 */
#if defined(CHIP_SERIES_HPM5100)
#define HAL_GPIO_RGB_PWR_PIN  B3
#define HAL_GPIO_HALL_PWR_PIN1   C14
#define HAL_GPIO_HALL_PWR_PIN2   C15
#elif defined(CHIP_SERIES_HPM5300)
#endif

void hal_gpio_rgb_power_en(bool en)
{
    (void)en;
#ifdef HAL_GPIO_RGB_PWR_PIN
    gpio_write_pin(HAL_GPIO_RGB_PWR_PIN, en ? 1 : 0);
#endif
}

void hal_gpio_hall_power_en(bool en)
{
    (void)en;
#ifdef HAL_GPIO_HALL_PWR_PIN1
    gpio_write_pin(HAL_GPIO_HALL_PWR_PIN1, en ? 1 : 0);
#endif
#ifdef HAL_GPIO_HALL_PWR_PIN2
    gpio_write_pin(HAL_GPIO_HALL_PWR_PIN2, en ? 1 : 0);
#endif
}

void hal_gpio_init(void)
{
#ifdef HAL_GPIO_RGB_PWR_PIN
    // rgb power pin
    gpio_write_pin_low(HAL_GPIO_RGB_PWR_PIN);
    gpio_set_pin_output(HAL_GPIO_RGB_PWR_PIN);
#endif

#ifdef HAL_GPIO_HALL_PWR_PIN1
    // hall power
    gpio_write_pin_low(HAL_GPIO_HALL_PWR_PIN1);
    gpio_set_pin_output(HAL_GPIO_HALL_PWR_PIN1);
#endif

#ifdef HAL_GPIO_HALL_PWR_PIN2
    gpio_write_pin_low(HAL_GPIO_HALL_PWR_PIN2);
    gpio_set_pin_output(HAL_GPIO_HALL_PWR_PIN2);
#endif

    hal_gpio_rgb_power_en(false);
    hal_gpio_hall_power_en(true);
}
