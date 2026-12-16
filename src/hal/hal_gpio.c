#include "hal_gpio.h"

#include "_pin_defs.h"
#include "gpio.h"


void hal_gpio_rgb_power_en(bool en) 
{
    gpio_write_pin(B3, en ? 1 : 0);
}

void hal_gpio_hall_power_en(bool en) 
{
    gpio_write_pin(C14, en ? 1 : 0);
    gpio_write_pin(C15, en ? 1 : 0);
}

void hal_gpio_init(void)
{
    // rgb power pin
    gpio_write_pin_low(B3);
    gpio_set_pin_output(B3);

    
    // hall power
    gpio_write_pin_low(C14);
    gpio_set_pin_output(C14);

    gpio_write_pin_low(C15);
    gpio_set_pin_output(C15);

    
    hal_gpio_rgb_power_en(false);
    hal_gpio_hall_power_en(true);
}
