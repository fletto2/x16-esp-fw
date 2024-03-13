// SPDX-License-Identifier: GPL-3.0-only
#include <unistd.h>

#include <driver/gpio.h>
#include <driver/spi_common.h>
#include <esp_flash_spi_init.h>
#include <esp_http_server.h>
#include <esp_log.h>
#include <mdns.h>

#include "flash.h"
#include "spitest.h"

#define SPI_HOST SPI3_HOST

const UBaseType_t   ARRAY_INDEX = 0;
static TaskHandle_t s_task_to_notify = NULL;
static esp_flash_t *chip;

static void flash_begin()
{
    gpio_config_t gpio_cfg = {
        .pin_bit_mask = (1 << GPIO_RESET),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&gpio_cfg));
    ESP_ERROR_CHECK(gpio_set_level(GPIO_RESET, 0));

    while (gpio_get_level(GPIO_CDONE) == 1) {
        ESP_LOGE(TAG, "cdone high");
    }

    ESP_LOGE(TAG, "cdone low");

    spi_bus_config_t bus_config = {
        .mosi_io_num = GPIO_FLASH_MOSI,
        .miso_io_num = GPIO_FLASH_MISO,
        .sclk_io_num = GPIO_FLASH_SCLK,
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
    ESP_ERROR_CHECK(spi_bus_initialize(SPI_HOST, &bus_config, SPI_DMA_CH_AUTO));
    // chip = malloc(sizeof(esp_flash_t));
    esp_flash_spi_device_config_t flash_config = {
        .host_id = SPI_HOST,
        .cs_io_num = GPIO_FLASH_CS,
        .io_mode = SPI_FLASH_FASTRD,
        .input_delay_ns = 0,
        .freq_mhz = 12,
    };
    ESP_ERROR_CHECK(spi_bus_add_flash_device(&chip, &flash_config));
    ESP_ERROR_CHECK(esp_flash_init(chip));
    ESP_LOGE(TAG, "flash_begin done");
}

static void flash_end()
{
    spi_bus_remove_flash_device(chip);
    spi_bus_free(SPI_HOST);
    gpio_config_t gpio_cfg = {
        .pin_bit_mask = (1 << GPIO_RESET) | (1 << GPIO_FLASH_MOSI)
            | (1 << GPIO_FLASH_MISO) | (1 << GPIO_FLASH_SCLK)
            | (1 << GPIO_FLASH_CS),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&gpio_cfg));
    ESP_LOGE(TAG, "flash_end done");
}

esp_err_t firmware_post_handler(httpd_req_t *req)
{
    char *fw_bin = malloc(131072);

    int ret = httpd_req_recv(req, fw_bin, 4);
    if (ret <= 0) {
        if (ret == HTTPD_SOCK_ERR_TIMEOUT) {
            httpd_resp_send_408(req);
        }
        return ESP_FAIL;
    }

    flash_begin();
    ESP_ERROR_CHECK(esp_flash_erase_region(chip, 0, 131072));
    ESP_ERROR_CHECK(esp_flash_write(chip, fw_bin, 0, 131072));
    flash_end();

    const char resp[] = "VERA flash complete";
    httpd_resp_send(req, resp, HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

esp_err_t firmware_get_handler(httpd_req_t *req)
{
    char *fw_bin = calloc(104156, 1);
    flash_begin();
    ESP_ERROR_CHECK(esp_flash_read(chip, fw_bin, 0, 104156));
    flash_end();

    ESP_LOGE(TAG, "first byte %x", (unsigned)fw_bin[0]);

    httpd_resp_set_type(req, "application/octet-stream");
    httpd_resp_send(req, fw_bin, 104156);
    return ESP_OK;
}

esp_err_t get_handler(httpd_req_t *req)
{
    xTaskNotifyGiveIndexed(
        s_task_to_notify,
        ARRAY_INDEX);
    return ESP_FAIL;
}

httpd_uri_t uri_get = {
    .uri = "/quit",
    .method = HTTP_GET,
    .handler = get_handler,
    .user_ctx = NULL,
};

httpd_uri_t uri_post = {
    .uri = "/firmware",
    .method = HTTP_POST,
    .handler = firmware_post_handler,
    .user_ctx = NULL,
};

httpd_uri_t uri_fw_get = {
    .uri = "/firmware",
    .method = HTTP_GET,
    .handler = firmware_get_handler,
    .user_ctx = NULL,
};

void flash_task(void *arg)
{
    gpio_config_t gpio_cfg = {
        .pin_bit_mask = (1 << GPIO_RESET) | (1 << GPIO_CDONE)
            | (1 << GPIO_FLASH_MOSI) | (1 << GPIO_FLASH_MISO)
            | (1 << GPIO_FLASH_SCLK) | (1 << GPIO_FLASH_CS),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };

    ESP_ERROR_CHECK(gpio_config(&gpio_cfg));

    httpd_config_t config;
    httpd_handle_t server;
    esp_err_t      err = mdns_init();
    if (err) {
        ESP_LOGE(TAG, "mDNS init failed: %d\n", err);
        return;
    }

    mdns_hostname_set(NET_NAME);
    ESP_LOGE(TAG, "mDNS init successful");

    s_task_to_notify = xTaskGetCurrentTaskHandle();

    config = (httpd_config_t)HTTPD_DEFAULT_CONFIG();
    config.core_id = 1;
    config.server_port = 8080;
    config.ctrl_port = 8081;

    ESP_ERROR_CHECK(httpd_start(&server, &config));
    httpd_register_uri_handler(server, &uri_post);
    httpd_register_uri_handler(server, &uri_get);
    httpd_register_uri_handler(server, &uri_fw_get);
    ESP_LOGE(TAG, "HTTPD started");

    ulTaskNotifyTakeIndexed(ARRAY_INDEX, pdTRUE, portMAX_DELAY);
    httpd_stop(server);
    ESP_LOGE(TAG, "HTTPD stopped");
    while (1) {
        sleep(100);
    }
}
