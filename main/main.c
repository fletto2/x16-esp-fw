// SPDX-License-Identifier: GPL-3.0-only
#include <driver/gpio.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_system.h>
#include <esp_wifi.h>
#include <mdns.h>
#include <nvs_flash.h>

#include <freertos/FreeRTOS.h>
#include <freertos/event_groups.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <sdkconfig.h>

#include <smb2/libsmb2.h>
#include <smb2/smb2.h>

#include "cfs.h"
#include "config.h"
#include "ble.h"
#include "defs.h"
#include "disk.h"
#include "dos.h"
#include "flash.h"
#include "hid.h"
#include "remote.h"
#include "sd.h"
#include "spi.h"
#include "wifi.h"

extern void webdav_init();
extern void config_task(void *);
extern void serial_task(void *);

QueueHandle_t g_scr_dat_queue;

static void pinit()
{
    gpio_config_t g = {
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };

    // SD Card
    // FPGA_SD_EN on EV2, RS_STATUS on DV1/DV2: input + pulldown suits both
    g.pin_bit_mask = (1ULL << CONFIG_X_GPIO_SD_EN);
    g.mode = GPIO_MODE_INPUT;
    g.pull_down_en = GPIO_PULLDOWN_ENABLE;
    gpio_config(&g);
    g.pull_down_en = GPIO_PULLDOWN_DISABLE;

    g.pin_bit_mask = (1ULL << CONFIG_X_GPIO_SD_MOSI) | (1ULL << CONFIG_X_GPIO_SD_MISO)
        | (1ULL << CONFIG_X_GPIO_SD_SCLK) | (1ULL << CONFIG_X_GPIO_SD_CS);
    g.mode = GPIO_MODE_INPUT;
    gpio_config(&g);

    // Device mode SPI
    g.pin_bit_mask = (1ULL << CONFIG_X_GPIO_FPGA_MOSI) | (1ULL << CONFIG_X_GPIO_FPGA_MISO)
        | (1ULL << CONFIG_X_GPIO_FPGA_SCLK) | (1ULL << CONFIG_X_GPIO_FPGA_CS);
    g.mode = GPIO_MODE_INPUT;
    gpio_config(&g);
    gpio_set_pull_mode(CONFIG_X_GPIO_FPGA_CS, GPIO_PULLUP_ONLY);

    // Reset & CDONE
    g.pin_bit_mask = (1ULL << CONFIG_X_GPIO_RESET) | (1ULL << CONFIG_X_GPIO_CDONE);
    g.mode = GPIO_MODE_INPUT_OUTPUT_OD;
    gpio_config(&g);
    gpio_set_level(CONFIG_X_GPIO_CDONE, 1);
}

void app_main(void)
{
    logbuf_init();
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

    ESP_ERROR_CHECK_WITHOUT_ABORT(mdns_init());

    cfs_init();
    config_load();
    disk_init();

    xTaskCreate(lp_task, "Low Priority", 8192, NULL, 1, &g_lp_task);
    xTaskCreate(config_task, "Config", 4096, NULL, 1, &g_config_task);

    webdav_init();
    hid_init();
    // no Bluetooth after a panic or watchdog reset, so a crash in the BLE
    // stack can't cause a boot loop
    esp_reset_reason_t rr = esp_reset_reason();
    if (rr == ESP_RST_PANIC || rr == ESP_RST_INT_WDT || rr == ESP_RST_TASK_WDT || rr == ESP_RST_WDT) {
        LOG(ble, "previous boot crashed (reset reason %d): Bluetooth not started", (int)rr);
    } else {
        ble_init();
    }

    xTaskCreate(device_task, "Device", 8192, NULL, 3, &g_dos_task);
    xTaskCreate(usb_task, "USB", 4096, NULL, 2, NULL);

    xTaskCreate(serial_task, "Serial", 4096, NULL, 1, NULL);

    remote_init();
    ntp_init();

    // SD DMA and WiFi need internal RAM
    LOG(main, "internal free %u (largest %u), DMA free %u, PSRAM free %u",
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
        (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA),
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}
