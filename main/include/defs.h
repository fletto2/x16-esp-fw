// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <esp_wifi.h>

#include <freertos/FreeRTOS.h>
#include <freertos/event_groups.h>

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
extern TaskHandle_t g_flash_task;
extern TaskHandle_t g_dos_task;
extern TaskHandle_t g_i2c_task;

void i2c_task(void *);
void reset_task(void *);
void usb_task(void *);
