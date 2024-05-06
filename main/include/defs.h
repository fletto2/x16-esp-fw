// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <esp_wifi.h>

#include <freertos/FreeRTOS.h>
#include <freertos/event_groups.h>
#include <freertos/task.h>
#include <freertos/queue.h>

#include <usb/hid_host.h>

void hw_calypso_init(void);
void hw_diy_init(void);

#define TAG     "spitest"
#define DOS_TAG "dos"

#define DOS_MAILBOX        0
#define DOS_MSG_START      1
#define DOS_MSG_RESET      2
#define DOS_MSG_STOP_FLASH 3
#define DOS_MSG_STOP_I2C   4
#define DOS_MSG_STOP_RESET 5
#define DOS_MSG_SPI        6

#define FLASH_MAILBOX         0
#define FLASH_MSG_START_READ  1
#define FLASH_MSG_START_WRITE 2
#define FLASH_MSG_ACK         3

#define RESET_MAILBOX        0
#define RESET_MSG_RESET      1
#define RESET_MSG_ACK        2
#define RESET_MSG_STOP_FLASH 3
#define RESET_MSG_START      4

extern TaskHandle_t g_reset_task;

#if CONFIG_X_VERA_FLASH_ENABLE
extern TaskHandle_t g_flash_task;
#endif

#if CONFIG_X_DOS_ENABLE
extern TaskHandle_t g_dos_task;
#endif

#if CONFIG_X_I2C_ENABLE
extern TaskHandle_t g_i2c_task;
#endif

#if CONFIG_X_USB_HOST_ENABLE
struct hid_cb_event {
    hid_host_device_handle_t handle;
    hid_host_driver_event_t event;
    void *arg;
};

struct mouse_event {
    uint8_t bt;
    int16_t x, y;
    int8_t w;
} __attribute__((packed));

extern QueueHandle_t g_key_queue;
extern QueueHandle_t g_kb_light_queue;
extern uint8_t g_cur_mouse_evt;
extern struct mouse_event g_mouse_evt[2];
#endif

void i2c_task(void *);
void reset_task(void *);
void usb_task(void *);
