// SPDX-License-Identifier: GPL-3.0-only
#include <driver/sdmmc_host.h>
#include <driver/sdspi_host.h>
#include <driver/spi_common.h>
#include <sdmmc_cmd.h>
#include <esp_log.h>

#include "defs.h"

static sdspi_dev_handle_t s_sdspi_handle;
static sdmmc_card_t       s_sdmmc_card;

void sd_mount()
{
    sdspi_host_init();

    spi_bus_config_t bus_config = {
        .mosi_io_num = GPIO_SD_MOSI,
        .miso_io_num = GPIO_SD_MISO,
        .sclk_io_num = GPIO_SD_SCLK,
        .data2_io_num = -1,
        .data3_io_num = -1,
        .data4_io_num = -1,
        .data5_io_num = -1,
        .data6_io_num = -1,
        .data7_io_num = -1,
        .max_transfer_sz = 0,
        .flags = 0,
        .isr_cpu_id = 1,
    };
    ESP_ERROR_CHECK(spi_bus_initialize(SPI3_HOST, &bus_config, SPI_DMA_CH_AUTO));

    sdspi_device_config_t dev_config = {
        .host_id = SPI3_HOST,
        .gpio_cs = GPIO_SD_CS,
        .gpio_cd = SDSPI_SLOT_NO_CD,
        .gpio_wp = SDSPI_SLOT_NO_WP,
        .gpio_int = SDSPI_SLOT_NO_INT,
    };
    ESP_ERROR_CHECK(sdspi_host_init_device(&dev_config, &s_sdspi_handle));

    sdmmc_host_t mmc_config = SDSPI_HOST_DEFAULT();
    mmc_config.slot = s_sdspi_handle;
    ESP_ERROR_CHECK(sdmmc_card_init(&mmc_config, &s_sdmmc_card));

    uint8_t *buf = malloc(512);
    ESP_ERROR_CHECK(sdmmc_read_sectors(&s_sdmmc_card, buf, 0, 1));
    ESP_LOG_BUFFER_HEXDUMP("sd", buf, 512, ESP_LOG_ERROR);
}

void sd_unmount()
{
    ESP_ERROR_CHECK(s_sdmmc_card.host.deinit_p(s_sdspi_handle));
    ESP_ERROR_CHECK(sdspi_host_deinit());
    ESP_ERROR_CHECK(spi_bus_free(SPI3_HOST));

    gpio_config_t gpio_cfg = {
        .pin_bit_mask = ((uint64_t)1 << GPIO_SD_MOSI) | ((uint64_t)1 << GPIO_SD_MISO)
            | ((uint64_t)1 << GPIO_SD_SCLK) | ((uint64_t)1 << GPIO_SD_CS),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&gpio_cfg));
}
