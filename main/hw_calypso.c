// SPDX-License-Identifier: GPL-3.0-only
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include <driver/gpio.h>
#include <driver/gpio_filter.h>
#include <esp_attr.h>
#include <esp_log.h>

#include <stdatomic.h>

#include "defs.h"
#include "sd.h"

static void IRAM_ATTR calypso_cdone_irq(void *)
{
    //gpio_set_level(GPIO_SD_EN, gpio_get_level(GPIO_CDONE));
}

void hw_calypso_init()
{
    gpio_config_t g = {
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };

    gpio_hold_en(GPIO_SD_EN);
    g.pin_bit_mask = (1ULL << GPIO_SD_EN) | (1ULL << GPIO_READY);
    g.mode = GPIO_MODE_INPUT_OUTPUT;
    gpio_config(&g);
    gpio_set_level(GPIO_SD_EN, 0);
    gpio_hold_dis(GPIO_SD_EN);
    gpio_set_level(GPIO_READY, 0);

    g.pin_bit_mask = (1 << GPIO_CDONE)
        | (1ULL << GPIO_FPGA_MOSI) | (1ULL << GPIO_FPGA_MISO)
        | (1ULL << GPIO_FPGA_SCLK) | (1ULL << GPIO_FPGA_CS)
        | (1ULL << GPIO_SD_MOSI) | (1ULL << GPIO_SD_MISO)
        | (1ULL << GPIO_SD_SCLK) | (1ULL << GPIO_SD_CS);
    g.mode = GPIO_MODE_INPUT;
    gpio_config(&g);

    g.pin_bit_mask = 1ULL << GPIO_RESET;
    g.mode = GPIO_MODE_INPUT_OUTPUT_OD;

    gpio_set_pull_mode(GPIO_FPGA_CS, GPIO_PULLUP_ONLY);

    gpio_set_intr_type(GPIO_CDONE, GPIO_INTR_ANYEDGE);
    gpio_isr_handler_add(GPIO_CDONE, calypso_cdone_irq, NULL);
    gpio_intr_enable(GPIO_CDONE);
}
