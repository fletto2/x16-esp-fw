// SPDX-License-Identifier: GPL-3.0-only
#include <unistd.h>

#include <driver/gpio.h>
#include <driver/spi_common.h>
#include <esp_flash_spi_init.h>
#include <esp_http_server.h>
#include <esp_log.h>
#include <mdns.h>

#include "defs.h"
#include "flash.h"

#define SPI_HOST SPI3_HOST

const UBaseType_t   ARRAY_INDEX = 0;
static TaskHandle_t s_task_to_notify = NULL;
static esp_flash_t *s_chip;
static httpd_req_t *s_req;

static void flash_begin()
{
    ESP_ERROR_CHECK(gpio_set_level(GPIO_RESET, 0));
    gpio_set_level(GPIO_SD_EN, 0);

    while (gpio_get_level(GPIO_CDONE) == 1) {
        ESP_LOGE(TAG, "cdone high");
    }

    ESP_LOGE(TAG, "cdone low");

    spi_bus_config_t bus_config = {
        .mosi_io_num = GPIO_FPGA_MOSI,
        .miso_io_num = GPIO_FPGA_MISO,
        .sclk_io_num = GPIO_FPGA_SCLK,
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
    esp_flash_spi_device_config_t flash_config = {
        .host_id = SPI_HOST,
        .cs_io_num = GPIO_FPGA_CS,
        .io_mode = SPI_FLASH_FASTRD,
        .input_delay_ns = 0,
        // #if FW_CALYPSO == 1
        //.freq_mhz = 80,
        // #else
        .freq_mhz = 15,
        // #endif
    };
    ESP_ERROR_CHECK(spi_bus_add_flash_device(&s_chip, &flash_config));
    ESP_ERROR_CHECK(esp_flash_init(s_chip));
    ESP_LOGE(TAG, "flash_begin done");
}

static void flash_end()
{
    spi_bus_remove_flash_device(s_chip);
    spi_bus_free(SPI_HOST);
    gpio_config_t gpio_cfg = {
        .pin_bit_mask = ((uint64_t)1 << GPIO_FPGA_MOSI)
            | ((uint64_t)1 << GPIO_FPGA_MISO) | ((uint64_t)1 << GPIO_FPGA_SCLK)
            | ((uint64_t)1 << GPIO_FPGA_CS),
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
    httpd_req_async_handler_begin(req, &s_req);
    xTaskNotifyIndexed(
        g_flash_task,
        FLASH_MAILBOX,
        FLASH_MSG_START_WRITE, eSetValueWithOverwrite);

    return ESP_OK;
}

esp_err_t firmware_get_handler(httpd_req_t *req)
{
    httpd_req_async_handler_begin(req, &s_req);
    xTaskNotifyIndexed(
        g_flash_task,
        FLASH_MAILBOX,
        FLASH_MSG_START_READ, eSetValueWithOverwrite);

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

    while (1) {
        uint32_t msg = ulTaskNotifyTakeIndexed(FLASH_MAILBOX, pdTRUE, portMAX_DELAY);
        xTaskNotifyIndexed(g_dos_task,
            DOS_MAILBOX,
            DOS_MSG_STOP_FLASH,
            eSetValueWithOverwrite);
        assert(ulTaskNotifyTakeIndexed(FLASH_MAILBOX, pdTRUE, portMAX_DELAY) == FLASH_MSG_ACK);
        xTaskNotifyIndexed(g_reset_task,
            RESET_MAILBOX,
            RESET_MSG_STOP_FLASH,
            eSetValueWithOverwrite);
        assert(ulTaskNotifyTakeIndexed(FLASH_MAILBOX, pdTRUE, portMAX_DELAY) == FLASH_MSG_ACK);

        switch (msg) {
        case FLASH_MSG_START_READ: {
            char *fw_bin = calloc(131072, 1);
            flash_begin();
            ESP_LOGE("flash", "%u %u", (unsigned)fw_bin, s_chip->size);
            ESP_ERROR_CHECK(esp_flash_read(s_chip, fw_bin, 0, 104156));
            flash_end();

            ESP_LOGE(TAG, "first byte %x", (unsigned)fw_bin[0]);

            httpd_resp_set_type(s_req, "application/octet-stream");
            httpd_resp_send(s_req, fw_bin, 104156);
            break;
        }
        case FLASH_MSG_START_WRITE: {
            flash_begin();
            char *fw_bin = malloc(131072);

            int ret = httpd_req_recv(s_req, fw_bin, 131072);
            if (ret <= 0) {
                if (ret == HTTPD_SOCK_ERR_TIMEOUT) {
                    httpd_resp_send_408(s_req);
                }
            }

            flash_begin();
            ESP_ERROR_CHECK(esp_flash_erase_region(s_chip, 0, 131072));
            ESP_ERROR_CHECK(esp_flash_write(s_chip, fw_bin, 0, 131072));
            flash_end();

            const char resp[] = "VERA flash complete";
            httpd_resp_send(s_req, resp, HTTPD_RESP_USE_STRLEN);
            break;
        }
        default:
            break;
        }

        xTaskNotifyIndexed(g_reset_task, RESET_MAILBOX, RESET_MSG_START, eSetValueWithOverwrite);
    }
}
