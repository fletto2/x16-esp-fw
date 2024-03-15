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

#include "dos.h"
#include "flash.h"
#include "spi.h"
#include "defs.h"
#include "wifi.h"

TaskHandle_t s_flash_task;
TaskHandle_t s_dos_task;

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
    dos_t               *dos;
//#if 0
    struct smb2_context *smb = smb2_init_context();
    struct smb2_url     *url
        = smb2_parse_url(smb, "smb://alsdkjflajsdf@192.168.1.77/guest_share");
    if (url == NULL) {
        ESP_LOGE(DOS_TAG, "failed to parse url: %s", smb2_get_error(smb));
    }

    smb2_set_version(smb, SMB2_VERSION_ANY2);
    // smb2_set_security_mode(smb, SMB2_NEGOTIATE_SIGNING_ENABLED);
    if (smb2_connect_share(smb, url->server, url->share, url->user) != 0) {
        ESP_LOGE(DOS_TAG, "smb2_connect_share failed: %s", smb2_get_error(smb));
    }
    smb2_set_timeout(smb, 1);
    ESP_LOGE(DOS_TAG, "smb success");
//#endif

    spi_init();
    dos = dos_init(smb, url);
    //dos = dos_init(NULL, NULL);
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

    ESP_LOGI(WIFI_TAG, "ESP_WIFI_MODE_STA");
    wifi_init_sta();

    xTaskCreatePinnedToCore(dos_task, "DOS task", 16384, NULL, 1, &s_dos_task, 0);
    xTaskCreatePinnedToCore(flash_task, "Flash task", 16384, NULL, 1, &s_flash_task, 1);
}
