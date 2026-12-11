// SPDX-License-Identifier: GPL-3.0-only
#include <stdatomic.h>
#include <sys/param.h>
#include <unistd.h>

#include <driver/gpio.h>
#include <esp_rom_sys.h>
#include <driver/spi_common.h>
#include <driver/spi_slave_hd.h>
#include <esp_flash_spi_init.h>
#include <esp_http_server.h>
#include <esp_log.h>
#include <esp_ota_ops.h>
#include <mdns.h>

#include "config.h"
#include "defs.h"
#include "flash.h"
#include "freertos/idf_additions.h"
#include "hal/spi_types.h"
#include "spi.h"

#define SPI_HOST SPI2_HOST

esp_err_t vera_post(httpd_req_t *req);
esp_err_t vera_get(httpd_req_t *req);
esp_err_t esp32_post(httpd_req_t *req);
esp_err_t run_post(httpd_req_t *req);
esp_err_t runh_post(httpd_req_t *req);
esp_err_t i2c_post(httpd_req_t *req);
esp_err_t cdone_get(httpd_req_t *req);
esp_err_t log_get(httpd_req_t *req);

const httpd_uri_t VERA_POST = {
    .uri = "/vera.bin",
    .method = HTTP_POST,
    .handler = vera_post,
    .user_ctx = NULL,
};

const httpd_uri_t VERA_GET = {
    .uri = "/vera.bin",
    .method = HTTP_GET,
    .handler = vera_get,
    .user_ctx = NULL,
};

const httpd_uri_t ESP32_POST = {
    .uri = "/esp32.bin",
    .method = HTTP_POST,
    .handler = esp32_post,
    .user_ctx = NULL
};

const httpd_uri_t RUN_POST = {
    .uri = "/run.prg",
    .method = HTTP_POST,
    .handler = run_post,
    .user_ctx = NULL
};

const httpd_uri_t RUNH_POST = {
    .uri = "/runh.prg",
    .method = HTTP_POST,
    .handler = runh_post,
    .user_ctx = NULL
};

const httpd_uri_t CDONE_GET = {
    .uri = "/cdone",
    .method = HTTP_GET,
    .handler = cdone_get,
    .user_ctx = NULL
};

const httpd_uri_t LOG_GET = {
    .uri = "/log",
    .method = HTTP_GET,
    .handler = log_get,
    .user_ctx = NULL
};

const httpd_uri_t I2C_POST = {
    .uri = "/i2c",
    .method = HTTP_POST,
    .handler = i2c_post,
    .user_ctx = NULL
};

static esp_flash_t     *s_chip;
httpd_req_t            *s_req;
static atomic_bool      s_req_busy;
static uint8_t         *s_vera_fw_dat;
static size_t           s_vera_fw_len;
extern union i2c_access i2c_access;

// Bit-banged wake-up of VERA's W25Q16 before the SPI driver probes it: leave continuous
// read (16 ones), exit QPI ($FF), reset ($66 $99), release deep power-down ($AB). A flash
// left in one of those modes by stray traffic answers the JEDEC probe with junk. Then log
// the raw ID and status registers for the record.
static void flash_bb_cs(int level)
{
    gpio_set_level(CONFIG_X_GPIO_FPGA_CS, level);
    esp_rom_delay_us(2);
}

static uint8_t flash_bb_byte(uint8_t out)
{
    uint8_t in = 0;
    for (int i = 7; i >= 0; i--) {
        gpio_set_level(CONFIG_X_GPIO_FPGA_MOSI, (out >> i) & 1);
        esp_rom_delay_us(1);
        gpio_set_level(CONFIG_X_GPIO_FPGA_SCLK, 1);
        esp_rom_delay_us(1);
        in = (in << 1) | gpio_get_level(CONFIG_X_GPIO_FPGA_MISO);
        gpio_set_level(CONFIG_X_GPIO_FPGA_SCLK, 0);
    }
    return in;
}

static void flash_bb_cmd(const uint8_t *out, int n, uint8_t *in, int nin)
{
    flash_bb_cs(0);
    for (int i = 0; i < n; i++)
        flash_bb_byte(out[i]);
    for (int i = 0; i < nin; i++)
        in[i] = flash_bb_byte(0xFF);
    flash_bb_cs(1);
    esp_rom_delay_us(50);
}

static void flash_vera_wake()
{
    gpio_config_t out_cfg = {
        .pin_bit_mask = ((uint64_t)1 << CONFIG_X_GPIO_FPGA_MOSI)
            | ((uint64_t)1 << CONFIG_X_GPIO_FPGA_SCLK)
            | ((uint64_t)1 << CONFIG_X_GPIO_FPGA_CS),
        .mode = GPIO_MODE_OUTPUT,
    };
    gpio_config_t in_cfg = {
        .pin_bit_mask = (uint64_t)1 << CONFIG_X_GPIO_FPGA_MISO,
        .mode = GPIO_MODE_INPUT,
    };
    static const uint8_t ones[2] = { 0xFF, 0xFF }, qpi_exit = 0xFF, rst_en = 0x66, rst = 0x99,
                         wake = 0xAB, jedec = 0x9F, sr1 = 0x05, sr2 = 0x35, sr3 = 0x15;
    uint8_t id[3], s1, s2, s3;

    gpio_set_level(CONFIG_X_GPIO_FPGA_CS, 1);
    gpio_set_level(CONFIG_X_GPIO_FPGA_SCLK, 0);
    gpio_config(&out_cfg);
    gpio_config(&in_cfg);
    esp_rom_delay_us(10);

    flash_bb_cmd(ones, 2, NULL, 0);
    flash_bb_cmd(&qpi_exit, 1, NULL, 0);
    flash_bb_cmd(&rst_en, 1, NULL, 0);
    flash_bb_cmd(&rst, 1, NULL, 0);
    esp_rom_delay_us(100);
    flash_bb_cmd(&wake, 1, NULL, 0);
    flash_bb_cmd(&jedec, 1, id, 3);
    flash_bb_cmd(&sr1, 1, &s1, 1);
    flash_bb_cmd(&sr2, 1, &s2, 1);
    flash_bb_cmd(&sr3, 1, &s3, 1);
    LOG(flash, "VERA flash id %02x %02x %02x, status %02x %02x %02x", id[0], id[1], id[2], s1, s2, s3);
}

// False if VERA's flash isn't usable. s_chip is then NULL, and esp_flash_*
// with a NULL chip would act on the ESP's own flash.
static bool flash_vera_begin()
{
    int                           res;
    spi_bus_config_t              bus_config;
    esp_flash_spi_device_config_t flash_config;
    TickType_t                    start;

    s_chip = NULL;
    spi_end();
    reset_hold();
    gpio_set_level(CONFIG_X_GPIO_SD_EN, 0);

    // CDONE drops once VERA is in reset; without VERA it may never
    start = xTaskGetTickCount();
    while (gpio_get_level(CONFIG_X_GPIO_CDONE) == 1) {
        if (xTaskGetTickCount() - start > pdMS_TO_TICKS(1000)) {
            LOG(flash, "CDONE stuck high, is VERA there?");
            return false;
        }
        vTaskDelay(1);
    }

    flash_vera_wake();

    bus_config = (spi_bus_config_t) {
        .mosi_io_num = CONFIG_X_GPIO_FPGA_MOSI,
        .miso_io_num = CONFIG_X_GPIO_FPGA_MISO,
        .sclk_io_num = CONFIG_X_GPIO_FPGA_SCLK,
        .max_transfer_sz = 0,
        .flags = 0,
        .isr_cpu_id = 1,
    };
    res = spi_bus_initialize(SPI_HOST, &bus_config, SPI_DMA_CH_AUTO);
    if (res != ESP_OK)
        goto fail1;

    flash_config = (esp_flash_spi_device_config_t) {
        .host_id = SPI_HOST,
        .cs_io_num = CONFIG_X_GPIO_FPGA_CS,
        .io_mode = SPI_FLASH_FASTRD,
        .input_delay_ns = 0,
        .freq_mhz = 15,
    };
    res = spi_bus_add_flash_device(&s_chip, &flash_config);
    if (res != ESP_OK)
        goto fail2;

    res = esp_flash_init(s_chip);
    if (res != ESP_OK)
        goto fail3;

    LOG_IF(flash, "initialized");
    return true;

fail3:
    spi_bus_remove_flash_device(s_chip);
fail2:
    spi_bus_free(SPI_HOST);
fail1:
    s_chip = NULL;
    LOG(flash, "failed to initialize: %s", esp_err_to_name(res));
    return false;
}

static void flash_vera_end()
{
    // the bus is already freed if begin failed
    if (s_chip != NULL) {
        spi_bus_remove_flash_device(s_chip);
        spi_bus_free(SPI_HOST);
        s_chip = NULL;
    }
    gpio_config_t gpio_cfg = {
        .pin_bit_mask = ((uint64_t)1 << CONFIG_X_GPIO_FPGA_MOSI)
            | ((uint64_t)1 << CONFIG_X_GPIO_FPGA_MISO)
            | ((uint64_t)1 << CONFIG_X_GPIO_FPGA_SCLK)
            | ((uint64_t)1 << CONFIG_X_GPIO_FPGA_CS),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&gpio_cfg);
    spi_start();

    LOG_IF(flash, "uninitialized");
}

// Hands the request to the low priority task, which answers it later
// through s_req. There is one s_req: a second request that came in before
// the first was answered would take its place, and the first would never
// be completed. False: refused (and answered), nothing was handed over.
bool flash_req_claim(httpd_req_t *req)
{
    if (atomic_exchange(&s_req_busy, true)) {
        httpd_resp_set_status(req, "503 Service Unavailable");
        httpd_resp_sendstr(req, "busy: another request is in progress");
        return false;
    }
    if (httpd_req_async_handler_begin(req, &s_req) != ESP_OK) {
        atomic_store(&s_req_busy, false);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory");
        return false;
    }
    return true;
}

void flash_req_complete(void)
{
    httpd_req_async_handler_complete(s_req);
    s_req = NULL;
    atomic_store(&s_req_busy, false);
}

esp_err_t vera_post(httpd_req_t *req)
{
    size_t left = req->content_len, addr = 0;
    int    res;

    LOG_IF(flash, "POST vera.bin");
    // set while a write is pending, the LP task frees it when done
    if (s_vera_fw_dat != NULL) {
        httpd_resp_sendstr(req, "VERA flash failed: busy");
        return ESP_OK;
    }
    if (req->content_len == 0) {
        httpd_resp_sendstr(req, "VERA flash failed: empty file");
        return ESP_OK;
    }
    s_vera_fw_len = req->content_len;
    if (s_vera_fw_len % 4096 != 0) {
        s_vera_fw_len += 4096 - s_vera_fw_len % 4096;
    }
    s_vera_fw_dat = malloc(s_vera_fw_len);
    if (s_vera_fw_dat == NULL) {
        LOG(flash, "failed to allocate buffer for firmware file");
        httpd_resp_sendstr(req, "VERA flash failed");
        return ESP_OK;
    }
    // pad like erased flash
    memset(s_vera_fw_dat + req->content_len, 0xff, s_vera_fw_len - req->content_len);

    while (left != 0) {
        res = httpd_req_recv(req, (char *)s_vera_fw_dat + addr, left);
        if (res <= 0) {
            LOG(flash, "failed to receive firwmare data");
            free(s_vera_fw_dat);
            s_vera_fw_dat = NULL;
            httpd_resp_sendstr(req, "VERA flash failed");
            return ESP_OK;
        }
        left -= res;
        addr += res;
    }

    if (!flash_req_claim(req)) {
        free(s_vera_fw_dat);
        s_vera_fw_dat = NULL;
        return ESP_OK;
    }
    xTaskNotifyIndexed(
        g_lp_task,
        LP_MAILBOX,
        LP_FLASH_MSG_START_WRITE_VERA, eSetValueWithOverwrite);

    return ESP_OK;
}

esp_err_t vera_get(httpd_req_t *req)
{
    LOG_IF(flash, "GET vera.bin");
    if (!flash_req_claim(req))
        return ESP_OK;
    xTaskNotifyIndexed(
        g_lp_task,
        LP_MAILBOX,
        LP_FLASH_MSG_START_READ_VERA, eSetValueWithOverwrite);

    return ESP_OK;
}

static portMUX_TYPE s_ota_lock = portMUX_INITIALIZER_UNLOCKED;
static bool        s_ota_busy;

bool ota_claim(void)
{
    bool ok;

    portENTER_CRITICAL(&s_ota_lock);
    ok = !s_ota_busy;
    s_ota_busy = true;
    portEXIT_CRITICAL(&s_ota_lock);
    return ok;
}

void ota_release(void)
{
    portENTER_CRITICAL(&s_ota_lock);
    s_ota_busy = false;
    portEXIT_CRITICAL(&s_ota_lock);
}

esp_err_t esp32_post(httpd_req_t *req)
{
    LOG_IF(flash, "POST esp32.bin");

    // an X-F from the X16 may be writing the same slot
    if (!ota_claim()) {
        httpd_resp_sendstr(req, "Update failed: a firmware update is already running\n");
        return ESP_OK;
    }

    size_t                 left, cnt;
    char                  *fw_bin;
    int                    res;
    const esp_partition_t *part;
    esp_ota_handle_t       ota;
    size_t                 total = req->content_len;
    left = total;

    part = esp_ota_get_next_update_partition(NULL);
    if (part == NULL) {
        ota_release();
        httpd_resp_sendstr(req, "Update failed: no valid OTA partition\n");
        return ESP_OK;
    }

    fw_bin = calloc(1, 4096);
    if (fw_bin == NULL) {
        ota_release();
        httpd_resp_sendstr(req, "Update failed: out of memory\n");
        return ESP_OK;
    }

    res = esp_ota_begin(part, total, &ota);
    if (res != ESP_OK) {
        free(fw_bin);
        ota_release();
        httpd_resp_sendstr_chunk(req, "Update failed: ");
        httpd_resp_sendstr_chunk(req, esp_err_to_name(res));
        httpd_resp_sendstr_chunk(req, "\n");
        httpd_resp_sendstr_chunk(req, NULL);
        return ESP_OK;
    }

    while (left != 0) {
        cnt = MIN(left, 4096);

        res = httpd_req_recv(req, fw_bin, cnt);
        // 0 is the client going away
        if (res <= 0) {
            res = ESP_FAIL;
            goto flash_esp32_fail1;
        }
        left -= res;

        res = esp_ota_write(ota, fw_bin, res);
        if (res != ESP_OK)
            goto flash_esp32_fail1;
    }

    res = esp_ota_end(ota);
    if (res != ESP_OK)
        goto flash_esp32_fail2;

    res = esp_ota_set_boot_partition(part);
    if (res != ESP_OK)
        goto flash_esp32_fail2;

    httpd_resp_sendstr(req, "Update complete\n");
    vTaskDelay(500);
    esp_restart();
    return ESP_OK;

flash_esp32_fail1:
    esp_ota_abort(ota);
flash_esp32_fail2:
    free(fw_bin);
    ota_release();
    httpd_resp_sendstr_chunk(req, "Update failed: ");
    httpd_resp_sendstr_chunk(req, esp_err_to_name(res));
    httpd_resp_sendstr_chunk(req, "\n");
    httpd_resp_sendstr_chunk(req, NULL);
    return ESP_OK;
}

static bool run_post_base(httpd_req_t *req)
{
    size_t len = req->content_len, left = len, pos = 0;
    char  *buf = malloc(len);
    int    res;

    if (buf == NULL) {
        httpd_resp_sendstr(req, "Upload failed: out of memory");
        return false;
    }

    while (left != 0) {
        res = httpd_req_recv(req, buf + pos, left);
        // 0 is the client going away
        if (res <= 0) {
            free(buf);
            httpd_resp_sendstr(req, "Upload failed: HTTP server error");
            return false;
        }

        left -= res;
        pos += res;
    }

    g_autoboot_prg = (uint8_t *)buf;
    g_autoboot_size = len;

    httpd_resp_sendstr(req, "Upload succeeded\n");
    return true;
}

// Soft reset sequence:
//  1. [HTTP task]   send FLASH_MSG_START_SOFT_RESET
//  2. [flash task]  set g_reset_byte = 1
//  3. [X16]         keyboard handler sees reset byte == 1,
//                   sends cmd9, waits for reset byte == 2
//  4. [cmd9 irq]    send FLASH_MSG_CONT_SOFT_RESET
//  5. [flash task]  send DOS_MSG_STOP_FLASH, wait for FLASH_MSG_ACK
//  6. [flash task]  spi_end(), spi_start() to clear transactions
//  7. [flash task]  send DOS_MSG_START
//  8. [flash task]  set g_reset_byte = 2
//  9. [X16]         sees reset byte == 2, exits native mode,
//                   jumps to reset vector
esp_err_t run_post(httpd_req_t *req)
{
    if (!run_post_base(req))
        return ESP_OK;
    xTaskNotifyIndexed(
        g_lp_task,
        LP_MAILBOX,
        LP_RESET_MSG_START_SOFT,
        eSetValueWithOverwrite);
    return ESP_OK;
}

esp_err_t runh_post(httpd_req_t *req)
{
    if (!run_post_base(req))
        return ESP_OK;
    gpio_set_level(CONFIG_X_GPIO_RESET, 0);
    return ESP_OK;
}

esp_err_t i2c_post(httpd_req_t *req)
{
    // 3 bytes POSTed to i2c endpoint:
    //     0 - I2C register value
    //     1 - I2C register offset
    //     2 - I2C address, bit 7 = write
    int res;

    if ((res = httpd_req_recv(req, (char *)i2c_access.register_access, 3)) < 0) {
        return ESP_FAIL;
    }

    if (!flash_req_claim(req))
        return ESP_OK;
    xTaskNotifyIndexed(g_lp_task, LP_MAILBOX, LP_I2C_MSG_DO_I2C_ACCESS, eSetValueWithOverwrite);

    return ESP_OK;
}

void flash_init()
{
    httpd_config_t config;
    httpd_handle_t server;

    config = (httpd_config_t)HTTPD_DEFAULT_CONFIG();
    config.core_id = tskNO_AFFINITY;
    config.server_port = 8080;
    config.ctrl_port = 8081;
    config.max_uri_handlers = 12; // default 8, all taken

    ESP_ERROR_CHECK(httpd_start(&server, &config));
    httpd_register_uri_handler(server, &VERA_POST);
    httpd_register_uri_handler(server, &VERA_GET);
    httpd_register_uri_handler(server, &ESP32_POST);
    httpd_register_uri_handler(server, &RUN_POST);
    httpd_register_uri_handler(server, &RUNH_POST);
    httpd_register_uri_handler(server, &I2C_POST);
    httpd_register_uri_handler(server, &CDONE_GET);
    httpd_register_uri_handler(server, &LOG_GET);
}

esp_err_t log_get(httpd_req_t *req)
{
    size_t len;
    char  *log = logbuf_copy(&len);

    httpd_resp_set_type(req, "text/plain");
    if (log == NULL)
        return httpd_resp_sendstr(req, "log buffer not available\n");
    httpd_resp_send(req, log, len);
    free(log);
    return ESP_OK;
}

esp_err_t cdone_get(httpd_req_t *req)
{
    // on the heap, the server task's stack is only 4 KB
    char     *buf = malloc(1536);
    esp_err_t res;

    if (buf == NULL)
        return httpd_resp_send_500(req);
    reset_cdone_report(buf, 1536);
    httpd_resp_set_type(req, "text/plain");
    res = httpd_resp_sendstr(req, buf);
    free(buf);
    return res;
}

void flash_handle_msg(uint32_t msg)
{
    char  *fw_bin = NULL;
    size_t left, addr, cnt;
    int    res;

    xTaskNotifyIndexed(g_dos_task,
        DOS_MAILBOX,
        DOS_MSG_STOP_LP,
        eSetValueWithOverwrite);
    lp_task_wait_for(LP_MSG_ACK);

    switch (msg) {
    case LP_FLASH_MSG_START_READ_VERA: {
        httpd_resp_set_type(s_req, "application/octet-stream");

        if (!flash_vera_begin()) {
            flash_vera_end();
            httpd_resp_send_err(s_req, HTTPD_500_INTERNAL_SERVER_ERROR, "VERA flash not responding");
            break;
        }

        fw_bin = heap_caps_malloc(8192, MALLOC_CAP_DMA);
        if (fw_bin == NULL) {
            LOG(flash, "failed to allocate memory for reading flash");
            goto done_vera_read;
        }

        addr = 0;
        left = 131072;
        cnt = 8192;
        while (left != 0) {
            res = esp_flash_read(s_chip, fw_bin, addr, cnt);
            if (res != ESP_OK) {
                LOG(flash, "esp_flash_read fail: %s", esp_err_to_name(res));
                break;
            }
            httpd_resp_send_chunk(s_req, fw_bin, cnt);
            left -= cnt;
            addr += cnt;
        }

    done_vera_read:
        flash_vera_end();
        httpd_resp_send_chunk(s_req, NULL, 0);
        free(fw_bin);
        break;
    }
    case LP_FLASH_MSG_START_WRITE_VERA: {
        bool ok = true;

        if (!flash_vera_begin()) {
            flash_vera_end();
            free(s_vera_fw_dat);
            s_vera_fw_dat = NULL;
            httpd_resp_sendstr(s_req, "VERA flash failed: VERA flash not responding");
            break;
        }

        fw_bin = heap_caps_malloc(4096, MALLOC_CAP_DMA);
        if (fw_bin == NULL) {
            LOG(flash, "failed to allocate memory for writing flash");
            flash_vera_end();
            free(s_vera_fw_dat);
            s_vera_fw_dat = NULL;
            httpd_resp_sendstr(s_req, "VERA flash failed");
            break;
        }

        addr = 0;
        left = s_vera_fw_len;
        cnt = 4096;
        while (left != 0) {
            memcpy(fw_bin, s_vera_fw_dat + addr, cnt);

            res = esp_flash_erase_region(s_chip, addr, cnt);
            if (res != ESP_OK) {
                ESP_LOGE("flash", "esp_flash_erase_region fail: %s", esp_err_to_name(res));
                ok = false;
                break;
            }

            res = esp_flash_write(s_chip, fw_bin, addr, cnt);
            if (res != ESP_OK) {
                ESP_LOGE("flash", "esp_flash_write fail: %s", esp_err_to_name(res));
                ok = false;
                break;
            }

            addr += cnt;
            left -= cnt;
        }
        flash_vera_end();

        httpd_resp_sendstr(s_req, ok ? "VERA flash complete" : "VERA flash failed partway, flash it again");
        free(fw_bin);
        free(s_vera_fw_dat);
        s_vera_fw_dat = NULL;
        break;
    }
    default:
        break;
    }

    flash_req_complete();
    xTaskNotifyIndexed(g_lp_task, LP_MAILBOX, LP_RESET_MSG_RESET_LONG, eSetValueWithOverwrite);
}
