// SPDX-License-Identifier: GPL-3.0-only
#include <driver/gpio.h>
#include <esp_log.h>
#include <esp_wifi.h>
#include <mdns.h>
#include <nvs_flash.h>

#include <freertos/FreeRTOS.h>
#include <freertos/event_groups.h>
#include <freertos/task.h>
#include <sdkconfig.h>

#include <smb2/libsmb2.h>
#include <smb2/smb2.h>

#include "defs.h"
#include "dos.h"
#include "flash.h"
#include "sd.h"
#include "spi.h"
#include "wifi.h"

extern void webdav_init();
extern void snake_task(void *);
extern void screen_task(void *);

QueueHandle_t g_scr_dat_queue;

// X16 -> ESP32
// 0 - cmd
//   0 - talk
//   1 - tksa
//   2 - untlk
//   3 - listn
//   4 - secnd
//   5 - unlsn
//   6 - ciout
//   7 - acptr
//   8 - mciout
//   9 - macptr
// 1..n - data

// ESP32 -> X16
// 0..n - data
// n - status byte

static void dos_task(void *arg)
{
    dos_t *dos;
    dos = dos_init();
    dos_exec(dos);
}

static void pinit()
{
    gpio_config_t g = {
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };

#if CONFIG_X_SD_ENABLE
    gpio_hold_en(CONFIG_X_GPIO_SD_EN);
    g.pin_bit_mask = (1ULL << CONFIG_X_GPIO_SD_EN);
    g.mode = GPIO_MODE_INPUT_OUTPUT;
    gpio_config(&g);
    gpio_set_level(CONFIG_X_GPIO_SD_EN, 0);
    gpio_hold_dis(CONFIG_X_GPIO_SD_EN);

    g.pin_bit_mask = (1ULL << CONFIG_X_GPIO_SD_MOSI) | (1ULL << CONFIG_X_GPIO_SD_MISO)
        | (1ULL << CONFIG_X_GPIO_SD_SCLK) | (1ULL << CONFIG_X_GPIO_SD_CS);
    g.mode = GPIO_MODE_INPUT;
    gpio_config(&g);
#endif

#if CONFIG_X_SPI_DEV_ENABLE
    g.pin_bit_mask = (1 << CONFIG_X_GPIO_CDONE)
        | (1ULL << CONFIG_X_GPIO_FPGA_MOSI) | (1ULL << CONFIG_X_GPIO_FPGA_MISO)
        | (1ULL << CONFIG_X_GPIO_FPGA_SCLK) | (1ULL << CONFIG_X_GPIO_FPGA_CS);
    g.mode = GPIO_MODE_INPUT;
    gpio_config(&g);
    gpio_set_pull_mode(CONFIG_X_GPIO_FPGA_CS, GPIO_PULLUP_ONLY);
#endif

    g.pin_bit_mask = 1ULL << CONFIG_X_GPIO_RESET;
    g.mode = GPIO_MODE_INPUT_OUTPUT_OD;
    gpio_config(&g);
}

void app_main(void)
{
    gpio_install_isr_service(ESP_INTR_FLAG_LEVEL3);
    pinit();

    ESP_LOGE(TAG, "started");

    // Initialize NVS
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES
        || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);
    wifi_init_sta();

    gpio_set_level(CONFIG_X_GPIO_RESET, 0);
    xTaskCreatePinnedToCore(reset_task, "Reset task", 16384, NULL, 1, &g_reset_task, 0);

    ESP_ERROR_CHECK_WITHOUT_ABORT(mdns_init());
    ESP_ERROR_CHECK_WITHOUT_ABORT(mdns_hostname_set(CONFIG_X_NET_NAME));

#if CONFIG_X_SCREEN_ENABLE
    g_scr_dat_queue = xQueueCreate(8, sizeof(struct screen_data));
#endif

#if CONFIG_X_WEBDAV_ENABLE
    webdav_init();
#endif

#if CONFIG_X_DOS_ENABLE
    xTaskCreatePinnedToCore(dos_task, "DOS task", 16384, NULL, 1, &g_dos_task, 0);
#endif

#if CONFIG_X_I2C_ENABLE
    xTaskCreatePinnedToCore(i2c_task, "I2C task", 16384, NULL, 1, &g_i2c_task, 1);
#endif

#if CONFIG_X_VERA_FLASH_ENABLE
    xTaskCreatePinnedToCore(flash_task, "Flash task", 16384, NULL, 1, &g_flash_task, 1);
#endif

#if CONFIG_X_USB_HOST_ENABLE
    xTaskCreatePinnedToCore(usb_task, "USB", 16384, NULL, 2, NULL, 1);
#endif

#if CONFIG_X_SCREEN_ENABLE
    xTaskCreate(screen_task, "Screen", 16384, NULL, 5, NULL);
#endif

    // xTaskCreatePinnedToCore(snake_task, "Snake task", 16384, NULL, 1, NULL, 1);
}
