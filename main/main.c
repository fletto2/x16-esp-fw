// SPDX-License-Identifier: GPL-3.0-only
#include <driver/gpio.h>
#include <esp_log.h>
#include <esp_wifi.h>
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
#include "spi.h"
#include "wifi.h"
#include "sd.h"

extern void snake_task(void *);

TaskHandle_t s_reset_task;
TaskHandle_t s_flash_task;
TaskHandle_t s_dos_task;
TaskHandle_t s_i2c_task;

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

void app_main(void)
{
    gpio_install_isr_service(ESP_INTR_FLAG_LEVEL3);
#if FW_CALYPSO == 1
    hw_calypso_init();
#elif FW_DIY == 1
    hw_diy_init();
#endif
    ESP_LOGE(TAG, "started");
    // Initialize NVS
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES
        || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    // ESP_LOGI(WIFI_TAG, "ESP_WIFI_MODE_STA");
    wifi_init_sta();

    gpio_set_level(GPIO_RESET, 0);
    xTaskCreatePinnedToCore(reset_task, "Reset task", 16384, NULL, 1, &s_reset_task, 0);
    xTaskCreatePinnedToCore(dos_task, "DOS task", 16384, NULL, 1, &s_dos_task, 0);
    xTaskCreatePinnedToCore(i2c_task, "I2C task", 16384, NULL, 1, &s_i2c_task, 1);
    //xTaskCreatePinnedToCore(flash_task, "Flash task", 16384, NULL, 1, &s_flash_task, 1);
    //xTaskCreatePinnedToCore(usb_task, "USB", 16384, NULL, 2, NULL, 1);
    //xTaskCreatePinnedToCore(snake_task, "Snake task", 16384, NULL, 1, NULL, 1);
}
