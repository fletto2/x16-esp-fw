// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <esp_http_server.h>
#include <esp_wifi.h>

#include <freertos/FreeRTOS.h>
#include <freertos/event_groups.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <usb/hid_host.h>
#include <usb/msc_host.h>

// Maximum length of a volume id, including null terminator
#define MAX_VOLUME_ID_LENGTH 32

#define TAG     "x16_esp_fw"
#define DOS_TAG "dos"

#define DOS_MAILBOX      0
#define DOS_MSG_START    1
#define DOS_MSG_RESET    2
#define DOS_MSG_STOP_LP  3
#define DOS_MSG_STOP_I2C 4
#define DOS_MSG_SPI      6

#define LP_MAILBOX 0
#define LP_MSG_ACK 1

#define LP_FLASH_MSG_BASE             2
#define LP_FLASH_MSG_START_READ_VERA  (LP_FLASH_MSG_BASE + 0)
#define LP_FLASH_MSG_START_WRITE_VERA (LP_FLASH_MSG_BASE + 1)
#define LP_FLASH_MSG_END              (LP_FLASH_MSG_BASE + 1)

#define LP_RESET_MSG_BASE        (LP_FLASH_MSG_END + 1)
#define LP_RESET_MSG_RESET_SHORT (LP_RESET_MSG_BASE + 0)
#define LP_RESET_MSG_RESET_LONG  (LP_RESET_MSG_BASE + 1)
#define LP_RESET_MSG_START_SOFT  (LP_RESET_MSG_BASE + 2)
#define LP_RESET_MSG_CONT_SOFT   (LP_RESET_MSG_BASE + 3)
#define LP_RESET_MSG_END         (LP_RESET_MSG_BASE + 3)

#define LP_I2C_MSG_BASE            (LP_RESET_MSG_END + 1)
#define LP_I2C_MSG_DO_I2C_ACCESS   (LP_I2C_MSG_BASE + 0)
#define LP_I2C_MSG_I2C_ACCESS_DONE (LP_I2C_MSG_BASE + 1)
#define LP_I2C_MSG_DO_RTC_ACCESS   (LP_I2C_MSG_BASE + 2)
#define LP_I2C_MSG_END             (LP_I2C_MSG_BASE + 2)

#define LP_EXTRA_MSG      (LP_I2C_MSG_END + 1)
#define LP_SD_MSG_UNMOUNT (LP_EXTRA_MSG + 0)

#define CONFIG_MAILBOX       0
#define CONFIG_MSG_WIFI_SUCC 1
#define CONFIG_MSG_WIFI_FAIL 2

#define UART_NUM UART_NUM_1

struct config;

#if CONFIG_X_LOG_ENABLE

#define LOG_IF(a, ...)                                        \
    if (g_config.log.a) {                                     \
        ESP_LOGE(CONFIG_X_NET_NAME " [" #a "]", __VA_ARGS__); \
    }

#define DRAM_LOG_IF(a, ...)                                        \
    if (g_config.log.a) {                                          \
        ESP_DRAM_LOGE(CONFIG_X_NET_NAME " [" #a "]", __VA_ARGS__); \
    }

#define LOG(a, ...) ESP_LOGE(CONFIG_X_NET_NAME " [" #a "]", __VA_ARGS__);

#else

#define LOG_IF(a, ...)
#define DRAM_LOG_IF(a, ...)
#define LOG(a, ...)

#endif

extern httpd_req_t *s_req;
bool                flash_req_claim(httpd_req_t *req);
void                flash_req_complete(void);

void i2c_task(void *);

void lp_task(void *);
void lp_task_wait_for(uint32_t);
bool lp_task_wait_for_timeout(uint32_t, TickType_t);
bool lp_task_wait_i2c();

void usb_task(void *);

void reset_init();
void reset_handle_msg(uint32_t);
bool reset_pending();
bool reset_cdone_led_bug();
void reset_hold();
bool reset_flash_select(bool close);
void reset_check();
int  reset_cdone_report(char *, size_t);
void logbuf_init();
char *logbuf_copy(size_t *);
// one firmware (OTA slot) write at a time: HTTP update, X-F, X-R (flash.c)
bool ota_claim(void);
void ota_release(void);
void flash_init();
void flash_handle_msg(uint32_t);
void i2c_handle_msg(uint32_t);

void ntp_init();

extern TaskHandle_t g_dos_task;

#if CONFIG_X_I2C_ENABLE
extern TaskHandle_t g_i2c_task;
#endif

extern TaskHandle_t g_config_task;
extern TaskHandle_t g_lp_task;

struct usb_driver_event {
    enum {
        HID_DRIVER_EVENT,
        MSC_DRIVER_EVENT,
    } event;
    union {
        struct {
            hid_host_device_handle_t handle;
            hid_host_driver_event_t  event;
        } hid;
        const msc_host_event_t msc;
    };
    void *arg;
};

union i2c_access {
    uint8_t register_access[3];
    struct {
        uint8_t date_time[7];
        bool    write;
    } rtc;
};

extern uint8_t         *g_autoboot_prg;
extern uint64_t         g_autoboot_size;
extern volatile uint8_t g_reset_byte;

extern bool g_wifi_started;

extern SemaphoreHandle_t g_volumes_lock;
