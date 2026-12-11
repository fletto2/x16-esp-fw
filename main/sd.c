// SPDX-License-Identifier: GPL-3.0-only
#include <driver/sdmmc_host.h>
#include <driver/sdspi_host.h>
#include <driver/spi_common.h>
#include <esp_log.h>
#include <sdmmc_cmd.h>

#include <diskio_impl.h>
#include <esp_vfs_fat.h>
#include <ff.h>
#include <string.h>

#include <esp_rom_sys.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include "config.h"
#include "defs.h"
#include "disk.h"

esp_err_t sd_disk_read(struct disk *disk, uint8_t *buf, uint32_t sector, uint32_t count);
esp_err_t sd_disk_write(struct disk *disk, uint8_t *buf, uint32_t sector, uint32_t count);
void      sd_unmount();

static struct disk       *s_sd_disk;
static sdspi_dev_handle_t s_sdspi_handle;
static sdmmc_card_t       s_sdmmc_card;
static SemaphoreHandle_t  s_sd_lock = NULL;
// protected by s_sd_lock, queued I/O fails after unmount
static bool               s_sd_mounted = false;
// mount retry backoff, in sd_check() calls (300 ms apart)
static uint32_t           s_mount_skip = 0;
static uint32_t           s_mount_backoff = 1;
char                      fat_volume_label[12] = "";

#define SD_BACKOFF_MAX_TICKS 16   // about 5 s
#define SD_RECOVER_MAX_BYTES 4096 // drain at most ~130 ms

// bit-bang one SPI byte, about 250 kHz
static uint8_t sd_bb_xfer(uint8_t out)
{
    uint8_t in = 0;

    for (int bit = 7; bit >= 0; bit--) {
        gpio_set_level(CONFIG_X_GPIO_SD_MOSI, (out >> bit) & 1);
        esp_rom_delay_us(2);
        gpio_set_level(CONFIG_X_GPIO_SD_SCLK, 1);
        in = (uint8_t)((in << 1) | gpio_get_level(CONFIG_X_GPIO_SD_MISO));
        esp_rom_delay_us(2);
        gpio_set_level(CONFIG_X_GPIO_SD_SCLK, 0);
    }
    return in;
}

// clock 0xFF until MISO stays high
static void sd_bb_drain(void)
{
    int idle = 0;

    for (int n = 0; n < SD_RECOVER_MAX_BYTES && idle < 8; n++) {
        idle = (sd_bb_xfer(0xFF) == 0xFF) ? idle + 1 : 0;
    }
}

// the card isn't power cycled when the ESP resets and can be left
// mid transfer, so send stop-tran + CMD12 and drain before init
static void sd_bus_recover(void)
{
    gpio_config_t out = {
        .pin_bit_mask = (1ULL << CONFIG_X_GPIO_SD_MOSI) | (1ULL << CONFIG_X_GPIO_SD_SCLK)
            | (1ULL << CONFIG_X_GPIO_SD_CS),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config_t in = {
        .pin_bit_mask = 1ULL << CONFIG_X_GPIO_SD_MISO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE, // no card reads 0xFF
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    static const uint8_t cmd12[6] = { 0x4C, 0x00, 0x00, 0x00, 0x00, 0x61 };

    gpio_config(&out);
    gpio_config(&in);
    gpio_set_level(CONFIG_X_GPIO_SD_SCLK, 0);
    gpio_set_level(CONFIG_X_GPIO_SD_MOSI, 1);

    gpio_set_level(CONFIG_X_GPIO_SD_CS, 1);
    for (int i = 0; i < 10; i++)
        sd_bb_xfer(0xFF);

    gpio_set_level(CONFIG_X_GPIO_SD_CS, 0);
    sd_bb_xfer(0xFD); // stop-tran token
    sd_bb_drain();
    for (int i = 0; i < 6; i++)
        sd_bb_xfer(cmd12[i]);
    sd_bb_drain();
    gpio_set_level(CONFIG_X_GPIO_SD_CS, 1);

    for (int i = 0; i < 10; i++)
        sd_bb_xfer(0xFF);

    // back to inputs for spi_bus_initialize()
    out.mode = GPIO_MODE_INPUT;
    gpio_config(&out);
    in.pull_up_en = GPIO_PULLUP_DISABLE;
    gpio_config(&in);
}

esp_err_t sd_mount()
{
    sdspi_device_config_t dev_config;
    spi_bus_config_t      bus_config;
    sdmmc_host_t          mmc_config = SDSPI_HOST_DEFAULT();
    struct disk          *disk;
    esp_err_t             res;
    int                   retries = 3;

    if (s_sd_lock == NULL) {
        s_sd_lock = xSemaphoreCreateMutex();
    }

    sd_bus_recover();
    sdspi_host_init();

    bus_config = (spi_bus_config_t) {
        .mosi_io_num = CONFIG_X_GPIO_SD_MOSI,
        .miso_io_num = CONFIG_X_GPIO_SD_MISO,
        .sclk_io_num = CONFIG_X_GPIO_SD_SCLK,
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
    res = spi_bus_initialize(SPI3_HOST, &bus_config, SPI_DMA_CH_AUTO);
    if (res != ESP_OK)
        goto fail1;

    dev_config = (sdspi_device_config_t) {
        .host_id = SPI3_HOST,
        .gpio_cs = CONFIG_X_GPIO_SD_CS,
        .gpio_cd = SDSPI_SLOT_NO_CD,
        .gpio_wp = SDSPI_SLOT_NO_WP,
        .gpio_int = SDSPI_SLOT_NO_INT,
    };
    res = sdspi_host_init_device(&dev_config, &s_sdspi_handle);
    if (res != ESP_OK)
        goto fail2;

    mmc_config.slot = s_sdspi_handle;
    do {
        res = sdmmc_card_init(&mmc_config, &s_sdmmc_card);
        retries--;
    } while (res != ESP_OK && retries > 0);
    if (res != ESP_OK)
        goto fail3;

    disk = malloc(sizeof(struct disk));
    if (disk == NULL) {
        res = ESP_ERR_NO_MEM;
        goto fail3;
    }
    disk->name = "sd0";
    disk->sector_size = s_sdmmc_card.csd.sector_size;
    disk->size = disk->sector_size * s_sdmmc_card.csd.capacity;
    disk->read = sd_disk_read;
    disk->write = sd_disk_write;

    // disk_register() reads the MBR, so mark it mounted first
    xSemaphoreTake(s_sd_lock, portMAX_DELAY);
    s_sd_mounted = true;
    xSemaphoreGive(s_sd_lock);

    if ((res = disk_register(disk)) != ESP_OK)
        goto fail4;
    s_sd_disk = disk;

    return ESP_OK;
fail4:
    xSemaphoreTake(s_sd_lock, portMAX_DELAY);
    s_sd_mounted = false;
    xSemaphoreGive(s_sd_lock);
    free(disk);
fail3:
    sdspi_host_remove_device(s_sdspi_handle);
fail2:
    spi_bus_free(SPI3_HOST);
fail1:
    sdspi_host_deinit();
    LOG_IF(sd, "failed to init: %s", esp_err_to_name(res));
    return res;
}

esp_err_t sd_disk_read(struct disk *disk, uint8_t *buf, uint32_t sector, uint32_t count)
{
    esp_err_t res = ESP_ERR_INVALID_STATE;

    xSemaphoreTake(s_sd_lock, portMAX_DELAY);
    if (s_sd_mounted)
        res = sdmmc_read_sectors(&s_sdmmc_card, buf, sector, count);
    xSemaphoreGive(s_sd_lock);
    return res;
}

esp_err_t sd_disk_write(struct disk *disk, uint8_t *buf, uint32_t sector, uint32_t count)
{
    esp_err_t res = ESP_ERR_INVALID_STATE;

    xSemaphoreTake(s_sd_lock, portMAX_DELAY);
    if (s_sd_mounted)
        res = sdmmc_write_sectors(&s_sdmmc_card, buf, sector, count);
    xSemaphoreGive(s_sd_lock);
    return res;
}

void sd_unmount()
{
    if (s_sd_disk == NULL) {
        // Disk was already unmounted
        return;
    }
    // tear down under the lock so queued I/O sees !s_sd_mounted
    xSemaphoreTake(s_sd_lock, portMAX_DELAY);
    s_sd_mounted = false;
    ESP_ERROR_CHECK_WITHOUT_ABORT(sdspi_host_remove_device(s_sdspi_handle));
    ESP_ERROR_CHECK_WITHOUT_ABORT(sdspi_host_deinit());
    ESP_ERROR_CHECK_WITHOUT_ABORT(spi_bus_free(SPI3_HOST));
    xSemaphoreGive(s_sd_lock);

    // outside the lock: disk_unregister() can call sd_disk_write(), which takes it
    disk_unregister(s_sd_disk);
    s_sd_disk = NULL;

    gpio_config_t gpio_cfg = {
        .pin_bit_mask = ((uint64_t)1 << CONFIG_X_GPIO_SD_MOSI) | ((uint64_t)1 << CONFIG_X_GPIO_SD_MISO)
            | ((uint64_t)1 << CONFIG_X_GPIO_SD_SCLK) | ((uint64_t)1 << CONFIG_X_GPIO_SD_CS),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&gpio_cfg));

    LOG_IF(sd, "unmounted");
}

void sd_check()
{
    if (s_sd_disk == NULL) {
        // not mounted, retry with backoff (this runs in the timer task)
        if (s_mount_skip > 0) {
            s_mount_skip--;
            return;
        }
        if (sd_mount() == ESP_OK) {
            s_mount_backoff = 1;
        } else {
            s_mount_skip = s_mount_backoff;
            if (s_mount_backoff < SD_BACKOFF_MAX_TICKS)
                s_mount_backoff *= 2;
        }
    } else {
        xSemaphoreTake(s_sd_lock, portMAX_DELAY);
        esp_err_t res = sdmmc_get_status(&s_sdmmc_card);
        // We need to unlock s_sd_lock BEFORE unmounting
        // since somebody might be waiting for it to do I/O,
        // and we need that somebody to finish up and stop
        // trying to use the SD card in order to unmount it
        xSemaphoreGive(s_sd_lock);

        if (res != ESP_OK) {
            LOG(sd, "sd check failed (%s), unmounting", esp_err_to_name(res));
            sd_unmount();
        }
    }
}
