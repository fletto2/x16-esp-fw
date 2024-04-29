// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <esp_wifi.h>

#include <freertos/FreeRTOS.h>
#include <freertos/event_groups.h>

#if FW_CALYPSO == 1
#define GPIO_FPGA_MOSI 37
#define GPIO_FPGA_MISO 35

#define GPIO_FPGA_SCLK 36
#define GPIO_FPGA_CS   38
#define GPIO_SD_MOSI   10
#define GPIO_SD_MISO   12
#define GPIO_SD_SCLK   11
#define GPIO_SD_CS     9
#define GPIO_SD_EN     46
#define GPIO_RESET     48
#define GPIO_CDONE     14

// I2C pins
#define GPIO_SDA 1 // SCL
#define GPIO_SCL 8 // SDA

#define GPIO_DEV_CS 1 // PB0
#define GPIO_READY  8 // PB7
#define NET_NAME   "calypso"

void hw_calypso_init(void);
void calypso_request_sdcard();
void calypso_return_sdcard();

#elif FW_DIY == 1
#define GPIO_FPGA_MOSI 12
#define GPIO_FPGA_MISO 13
#define GPIO_FPGA_SCLK 15
#define GPIO_FPGA_CS   16
#define GPIO_RESET     17
#define GPIO_CDONE     18
#define GPIO_DEV_CS    14
#define GPIO_READY     4
#define NET_NAME       "veraesp"

void hw_diy_init(void);
#endif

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

extern TaskHandle_t s_reset_task;
extern TaskHandle_t s_flash_task;
extern TaskHandle_t s_dos_task;
extern TaskHandle_t s_i2c_task;

void i2c_task(void *);
void reset_task(void *);
void usb_task(void *);
