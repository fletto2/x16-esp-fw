// SPDX-License-Identifier: GPL-3.0-only
#include <driver/gpio.h>
#include <esp_attr.h>

#include "spitest.h"

static void IRAM_ATTR calypso_cdone_irq(void *)
{
    gpio_set_level(GPIO_SD_EN, gpio_get_level(GPIO_CDONE));
}

void hw_calypso_init()
{
    gpio_config_t g = {
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };

    gpio_hold_en(GPIO_SD_EN);
    g.pin_bit_mask = 1 << GPIO_SD_EN;
    g.mode = GPIO_MODE_OUTPUT;
    gpio_config(&g);
    gpio_set_level(GPIO_SD_EN, 0);
    gpio_hold_dis(GPIO_SD_EN);

    g.pin_bit_mask = (1 << GPIO_CDONE) | (1 << GPIO_RESET)
        | (1 << GPIO_FPGA_MOSI) | (1 << GPIO_FPGA_MISO)
        | (1 << GPIO_FPGA_SCLK) | (1 << GPIO_FPGA_CS);
    g.mode = GPIO_MODE_INPUT;
    gpio_config(&g);

    gpio_set_intr_type(GPIO_CDONE, GPIO_INTR_ANYEDGE);
    gpio_isr_handler_add(GPIO_CDONE, calypso_cdone_irq, NULL);
    gpio_intr_enable(GPIO_CDONE);
}
