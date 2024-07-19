// SPDX-License-Identifier: GPL-3.0-only
#include <ctype.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#include <freertos/FreeRTOS.h>

#include <driver/gpio.h>
#include <esp_log.h>

#include "config.h"
#include "defs.h"
#include "sd.h"
#include "wifi.h"
#include "spi.h"

void do_reset();
void reset_loop();
void default_cfg();
void reload_cfg();
void reset_cfg_option(char *tag, char *key, char *val);
void reset_cfg_wifi();
void reset_cfg_log(char *val);

static bool DRAM_ATTR s_reset_done = false;
static bool DRAM_ATTR s_cdone = false;
static bool DRAM_ATTR s_not_started = false;

static char *s_last_wifi_ssid = NULL;
static char *s_last_wifi_password = NULL;

static char *s_new_wifi_ssid = NULL;
static char *s_new_wifi_password = NULL;

static TimerHandle_t s_startup_timer;

static void startup_timer_callback(TimerHandle_t timer)
{
    if (!s_cdone) {
        s_reset_done = false;
        s_not_started = true;
    }
}

static void IRAM_ATTR cdone_isr(void *arg)
{
    if (s_reset_done && !s_cdone) {
        gpio_set_level(CONFIG_X_GPIO_CDONE, 0);
#if CONFIG_X_I2C_ENABLE
        gpio_set_level(CONFIG_X_GPIO_SD_EN, 1);
#else
        xTaskNotifyIndexedFromISR(g_dos_task, DOS_MAILBOX, DOS_MSG_START, eSetValueWithOverwrite, NULL);
#endif
        s_cdone = true;
    }
}

static void IRAM_ATTR reset_isr(void *arg)
{
    if (gpio_get_level(CONFIG_X_GPIO_RESET) == 0 && s_reset_done) {
        gpio_set_level(CONFIG_X_GPIO_CDONE, 1);
        s_cdone = false;
        s_reset_done = false;
        s_not_started = false;
        BaseType_t higher_priority_task_woken = pdFALSE;
        xTaskNotifyIndexedFromISR(
            g_reset_task,
            RESET_MAILBOX,
            RESET_MSG_RESET,
            eSetValueWithoutOverwrite,
            &higher_priority_task_woken);
        portYIELD_FROM_ISR(higher_priority_task_woken);
    } else if (gpio_get_level(CONFIG_X_GPIO_RESET) == 1 && s_not_started) {
        gpio_set_level(CONFIG_X_GPIO_CDONE, 1);
        s_cdone = false;
        s_reset_done = false;
        s_not_started = false;
        BaseType_t higher_priority_task_woken = pdFALSE;
        xTaskNotifyIndexedFromISR(
            g_reset_task,
            RESET_MAILBOX,
            RESET_MSG_RESET,
            eSetValueWithoutOverwrite,
            &higher_priority_task_woken);
        portYIELD_FROM_ISR(higher_priority_task_woken);
    }
}

void reset_task(void *arg)
{
    s_startup_timer = xTimerCreate("", 50, pdFALSE, NULL, startup_timer_callback);
    gpio_set_intr_type(CONFIG_X_GPIO_RESET, GPIO_INTR_ANYEDGE);
    gpio_isr_handler_add(CONFIG_X_GPIO_RESET, reset_isr, NULL);

    gpio_set_intr_type(CONFIG_X_GPIO_CDONE, GPIO_INTR_POSEDGE);
    gpio_isr_handler_add(CONFIG_X_GPIO_CDONE, cdone_isr, NULL);
    gpio_intr_enable(CONFIG_X_GPIO_CDONE);

    spi_start();
    do_reset();
    reset_loop();
}

void reset_loop()
{
    bool stopped = false;
    while (true) {
        uint32_t msg = ulTaskNotifyTakeIndexed(RESET_MAILBOX, pdTRUE, portMAX_DELAY);
        switch (msg) {
        case RESET_MSG_START:
            spi_start();
            stopped = false;
            break;
#if CONFIG_X_VERA_FLASH_ENABLE
        case RESET_MSG_STOP_FLASH:
            spi_end();
            xTaskNotifyIndexed(g_flash_task, FLASH_MAILBOX, FLASH_MSG_ACK, eSetValueWithOverwrite);
            stopped = true;
            continue;
#endif
        case RESET_MSG_RESET:
            spi_end();
            spi_start();
            if (!stopped)
                break;
        default:
            continue;
        }

        do_reset();
    }
}

void do_reset()
{
    gpio_set_level(CONFIG_X_GPIO_RESET, 0);

    LOG_IF(reset, "resetting");
    s_cdone = false;
#if CONFIG_X_DOS_ENABLE
    if (g_dos_task != NULL) {
        xTaskNotifyIndexed(g_dos_task, DOS_MAILBOX, DOS_MSG_STOP_RESET, eSetValueWithOverwrite);
        assert(ulTaskNotifyTakeIndexed(RESET_MAILBOX, pdTRUE, portMAX_DELAY) == RESET_MSG_ACK);
    }
#endif

    gpio_set_level(CONFIG_X_GPIO_SD_EN, 0);
    LOG_IF(reset, "disabled FPGA SD card access");

    sd_mount();

    default_cfg();
    reload_cfg();

    sd_unmount();

    s_reset_done = true;
    gpio_set_level(CONFIG_X_GPIO_RESET, 1);
    xTimerStart(s_startup_timer, portMAX_DELAY);
}

void default_cfg()
{
    free(s_new_wifi_password);
    s_new_wifi_password = NULL;
    free(s_new_wifi_ssid);
    s_new_wifi_ssid = NULL;
    memset(&g_log_options, 0, sizeof(struct log_options));
}

void log_bad_ini(char *line)
{
    LOG(reset, "malformed INI: \"%s\"", line);
}

void reload_cfg()
{
    char  *buf, *end = NULL;
    char   section[32] = { 0 };
    char   key[32] = { 0 };
    char   val[32] = { 0 };
    size_t start = 0, len = 0;
    int    fd, res;

    fd = open("/sd/" CONFIG_X_NET_NAME ".ini", O_RDONLY);
    if (fd < 0)
        return;

    buf = malloc(513);
    if (buf == NULL) {
        close(fd);
        return;
    }

    res = read(fd, buf, 512);
    if (res < 0)
        goto done;

    for (char *line = buf; line < buf + res; line = end + 1) {
        end = strchr(line, '\n');
        if (end == line)
            continue;
        if (end == NULL) {
            end = buf + res;
        }
        *end = 0;

        if (line[0] == '[') {
            char *sect_end = strchr(line, ']');
            if (sect_end == NULL) {
                log_bad_ini(line);
                continue;
            }

            len = sect_end - line - 1;
            if (len > 31) {
                log_bad_ini(line);
                continue;
            }
            memcpy(section, line + 1, len);
            section[len] = 0;
        } else {
            // find =
            // lines that are entirely whitespace will be ignored
            char *eq = strchr(line, '=');
            if (eq == NULL) {
                for (int i = 0; i < strlen(line); i++) {
                    if (isspace((int)line[i]))
                        continue;

                    log_bad_ini(line);
                    break;
                }
                continue;
            }

            // copy key, removing trailing whitespace
            len = eq - line;
            while (isspace((int)line[len - 1]) && len > 0)
                len--;

            if (len == 0 || len > 31) {
                log_bad_ini(line);
                continue;
            }

            memcpy(key, line, len);
            key[len] = 0;

            // copy value, removing leading & trailing whitespace
            start = eq - line + 1;
            while (isspace((int)line[start]) && start < end - line)
                start++;

            if (start == end - line) {
                log_bad_ini(line);
                continue;
            }

            len = end - (line + start);
            while (isspace((int)line[start + len - 1]) && len > 0)
                len--;

            if (len > 31 || len == 0) {
                log_bad_ini(line);
                continue;
            }
            memcpy(val, line + start, len);
            val[len] = 0;

            reset_cfg_option(section, key, val);
        }
    }

    if (s_last_wifi_ssid == NULL || s_last_wifi_password == NULL) {
        if (s_new_wifi_ssid != NULL && s_new_wifi_password != NULL)
            reset_cfg_wifi();
    } else {
        if (strcmp(s_new_wifi_ssid, s_last_wifi_ssid) != 0
            || strcmp(s_new_wifi_password, s_last_wifi_password) != 0)
            reset_cfg_wifi();
    }

done:
    close(fd);
    free(buf);
}

void reset_cfg_option(char *section, char *key, char *val)
{
    if (strncmp(section, "wifi", 4) == 0) {
        if (strncmp(key, "ssid", 4) == 0) {
            s_new_wifi_ssid = strdup(val);
        } else if (strncmp(key, "password", 8) == 0) {
            s_new_wifi_password = strdup(val);
        }
    } else if (strcmp(section, "debug") == 0) {
        if (strncmp(key, "log", 3) == 0) {
            reset_cfg_log(val);
        }
    }
}

void reset_cfg_wifi()
{
    wifi_configure(s_new_wifi_ssid, s_new_wifi_password);
    free(s_last_wifi_ssid);
    free(s_last_wifi_password);
    s_last_wifi_ssid = s_new_wifi_ssid;
    s_new_wifi_ssid = NULL;
    s_last_wifi_password = s_new_wifi_password;
    s_new_wifi_password = NULL;
}

void reset_cfg_log(char *val)
{
    char *next;

    do {
        next = strchr(val, ',');
        if (next != NULL)
            *next = '\0';

        while (isspace((int)*val))
            val++;

        if (strcmp(val, "all") == 0) {
            // Does not enable WiFi logging, which will dump your SSID and password
            // to the log
            memset(&g_log_options, true, sizeof(struct log_options) - 1);
        } else if (strcmp(val, "dos0") == 0) {
            g_log_options.dos0 = true;
        } else if (strcmp(val, "dos1") == 0) {
            g_log_options.dos1 = true;
        } else if (strcmp(val, "webdav") == 0) {
            g_log_options.webdav = true;
        } else if (strcmp(val, "flash") == 0) {
            g_log_options.flash = true;
        } else if (strcmp(val, "i2c") == 0) {
            g_log_options.i2c = true;
        } else if (strcmp(val, "usb") == 0) {
            g_log_options.usb = true;
        } else if (strcmp(val, "wifi") == 0) {
            g_log_options.wifi = true;
        } else if (strcmp(val, "sd") == 0) {
            g_log_options.sd = true;
        } else if (strcmp(val, "reset") == 0) {
            g_log_options.reset = true;
        } else if (strcmp(val, "net") == 0) {
            g_log_options.net = true;
        }

        val = next + 1;
    } while (next != NULL);
}
