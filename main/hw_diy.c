// SPDX-License-Identifier: GPL-3.0-only
#include <driver/gpio.h>

#include "spitest.h"

void hw_diy_init()
{
    gpio_config_t g = {
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    g.pin_bit_mask = (1 << GPIO_CDONE) | (1 << GPIO_RESET)
        | (1 << GPIO_FPGA_MOSI) | (1 << GPIO_FPGA_MISO)
        | (1 << GPIO_FPGA_SCLK) | (1 << GPIO_FPGA_CS);
    g.mode = GPIO_MODE_INPUT;
    gpio_config(&g);
}
