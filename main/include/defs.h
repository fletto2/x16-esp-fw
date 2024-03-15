// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <esp_wifi.h>

#include <freertos/FreeRTOS.h>
#include <freertos/event_groups.h>

#if FW_CALYPSO == 1
#error "fixme"
#define GPIO_FPGA_MOSI 1
#define GPIO_FPGA_MISO 1
#define GPIO_FPGA_SCLK 1
#define GPIO_FPGA_CS   1
#define GPIO_SD_MOSI   1
#define GPIO_SD_MISO   1
#define GPIO_SD_SCLK   1
#define GPIO_SD_CS     1
#define GPIO_SD_EN     1
#define GPIO_RESET     1
#define GPIO_CDONE     1

// I2C pins
#define GPIO_DEV_CS    1
#define GPIO_READY     1
#define NET_NAME       "calypso"

void hw_calypso_init(void);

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

#define DOS_MAILBOX  0
#define DOS_MSG_STOP 1
#define DOS_MSG_CONT 2
#define DOS_MSG_SPI  3

#define FLASH_MAILBOX         0
#define FLASH_MSG_START_READ  1
#define FLASH_MSG_START_WRITE 2
#define FLASH_MSG_ACK         3

extern TaskHandle_t s_flash_task;
extern TaskHandle_t s_dos_task;
