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

static SemaphoreHandle_t s_sdcard_mutex;
static _Atomic uint8_t   s_sdcard_clients = 0;

static void IRAM_ATTR calypso_cdone_irq(void *)
{
    if (gpio_get_level(GPIO_CDONE) == 0) {
        gpio_set_level(GPIO_SD_EN, 0);
    } else if (atomic_load(&s_sdcard_clients) == 0) {
        gpio_set_level(GPIO_SD_EN, 1);
    }
}

void calypso_request_sdcard()
{
    ESP_LOGE("sd", "requesting sdcard");
    xSemaphoreTake(s_sdcard_mutex, portMAX_DELAY);
    if (atomic_fetch_add(&s_sdcard_clients, 1) == 0) {
        gpio_set_level(GPIO_SD_EN, 0);
        //sd_mount();
    }
    xSemaphoreGive(s_sdcard_mutex);
    ESP_LOGE("sd", "done");
}

void calypso_return_sdcard()
{
    ESP_LOGE("sd", "returning sdcard");
    xSemaphoreTake(s_sdcard_mutex, portMAX_DELAY);
    if (atomic_fetch_sub(&s_sdcard_clients, 1) == 1) {
        gpio_set_level(GPIO_SD_EN, 1);
        //sd_unmount();
    }
    xSemaphoreGive(s_sdcard_mutex);
    ESP_LOGE("sd", "done");
}

void hw_calypso_init()
{
    gpio_config_t g = {
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };

    gpio_hold_en(GPIO_SD_EN);
    g.pin_bit_mask = ((uint64_t)1 << GPIO_SD_EN);
    g.mode = GPIO_MODE_OUTPUT;
    gpio_config(&g);
    gpio_set_level(GPIO_SD_EN, 0);
    gpio_hold_dis(GPIO_SD_EN);

    g.pin_bit_mask = (1 << GPIO_CDONE) | ((uint64_t)1 << GPIO_RESET)
        | ((uint64_t)1 << GPIO_FPGA_MOSI) | ((uint64_t)1 << GPIO_FPGA_MISO)
        | ((uint64_t)1 << GPIO_FPGA_SCLK) | ((uint64_t)1 << GPIO_FPGA_CS)
        | ((uint64_t)1 << GPIO_SD_MOSI) | ((uint64_t)1 << GPIO_SD_MISO)
        | ((uint64_t)1 << GPIO_SD_SCLK) | ((uint64_t)1 << GPIO_SD_CS);
    g.mode = GPIO_MODE_INPUT;
    gpio_config(&g);

    gpio_set_pull_mode(GPIO_FPGA_CS, GPIO_PULLUP_ONLY);

    gpio_set_intr_type(GPIO_CDONE, GPIO_INTR_ANYEDGE);
    gpio_isr_handler_add(GPIO_CDONE, calypso_cdone_irq, NULL);
    gpio_intr_enable(GPIO_CDONE);

    s_sdcard_mutex = xSemaphoreCreateMutex();
}
