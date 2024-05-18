// SPDX-License-Identifier: GPL-3.0-only
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#include <freertos/FreeRTOS.h>

#include <driver/gpio.h>
#include <esp_log.h>

#include "defs.h"
#include "sd.h"
#include "wifi.h"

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
        gpio_set_level(CONFIG_X_GPIO_SD_EN, 1);
        s_cdone = true;
    }
}

static void IRAM_ATTR reset_isr(void *arg)
{
    if (gpio_get_level(CONFIG_X_GPIO_RESET) == 0 && s_reset_done) {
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
            stopped = false;
            break;
#if CONFIG_X_VERA_FLASH_ENABLE
        case RESET_MSG_STOP_FLASH:
            xTaskNotifyIndexed(g_flash_task, FLASH_MAILBOX, FLASH_MSG_ACK, eSetValueWithOverwrite);
            stopped = true;
            continue;
#endif
        case RESET_MSG_RESET:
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
    s_new_wifi_password = "";
    s_new_wifi_ssid = "";
    memset(&g_log_options, 0, sizeof(struct log_options));
}

void reload_cfg()
{
    char  *buf, *tag = NULL, *key = NULL, *val = NULL;
    int    fd, res;
    size_t pos = 0;

    fd = open("/sd/" CONFIG_X_NET_NAME ".ini", O_RDONLY);
    if (fd < 0)
        return;

    buf = malloc(512);
    if (buf == NULL) {
        close(fd);
        return;
    }

    res = read(fd, buf, 512);
    if (res < 0)
        goto done;

    while (pos != res) {
        char c = buf[pos];
        if (c == '[') {
            tag = &buf[++pos];
            while (pos != res && buf[pos] != '\n') {
                if (buf[pos] == ']')
                    buf[pos] = '\0';
                pos++;
            }
        } else if (c != '\n') {
            if (key == NULL)
                key = &buf[pos++];
            else
                val = &buf[pos++];
            while (pos != res) {
                c = buf[pos];
                if (c == '=' || c == '\n') {
                    buf[pos] = '\0';
                    break;
                }
                pos++;
            }
            if (tag != NULL && key != NULL && val != NULL) {
                reset_cfg_option(tag, key, val);
                key = NULL;
                val = NULL;
            }
        }
        pos++;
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

void reset_cfg_option(char *tag, char *key, char *val)
{
    if (strncmp(tag, "wifi", 4) == 0) {
        if (strncmp(key, "ssid", 4) == 0) {
            while (val[0] == ' ')
                val++;
            s_new_wifi_ssid = val;
        } else if (strncmp(key, "password", 8) == 0) {
            while (val[0] == ' ')
                val++;
            s_new_wifi_password = val;
        }
    } else if (strcmp(tag, "debug") == 0) {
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
    s_last_wifi_ssid = strdup(s_new_wifi_ssid);
    s_last_wifi_password = strdup(s_new_wifi_password);
}

void reset_cfg_log(char *val)
{
    char *next;
    while (val[0] == ' ')
        val++;
    do {
        next = strchr(val, ',');
        if (next != NULL)
            *next = '\0';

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
        }

        val = next + 1;
    } while (next != NULL);
}
