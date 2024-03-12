// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <esp_wifi.h>

#include <freertos/FreeRTOS.h>
#include <freertos/event_groups.h>

#define GPIO_MOSI   12
#define GPIO_MISO   13
#define GPIO_SCLK   15
#define GPIO_CS     14
#define GPIO_READY  4

#define TAG "spitest"
#define DOS_TAG "dos"
