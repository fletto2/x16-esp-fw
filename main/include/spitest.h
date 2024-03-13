// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <esp_wifi.h>

#include <freertos/FreeRTOS.h>
#include <freertos/event_groups.h>

#if FW_CALYPSO == 1
#error "fixme"
#define NET_NAME "calypso"
#elif FW_DEVICE_ONLY == 1
#define GPIO_DEV_MOSI  12
#define GPIO_DEV_MISO  13
#define GPIO_DEV_SCLK  15
#define GPIO_DEV_CS    14
#define GPIO_DEV_READY 4
#elif FW_FLASH_ONLY == 1
#define GPIO_FLASH_MOSI 12
#define GPIO_FLASH_MISO 13
#define GPIO_FLASH_SCLK 15
#define GPIO_FLASH_CS   16
#define GPIO_RESET      17
#define GPIO_CDONE      18
#define NET_NAME        "flashvera"
#endif

#define TAG     "spitest"
#define DOS_TAG "dos"
