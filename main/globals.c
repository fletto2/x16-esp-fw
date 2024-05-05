// SPDX-License-Identifier: GPL-3.0-only
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/queue.h>

TaskHandle_t g_reset_task = NULL;

#if CONFIG_X_VERA_FLASH_ENABLE
TaskHandle_t g_flash_task = NULL;
#endif

#if CONFIG_X_DOS_ENABLE
TaskHandle_t g_dos_task = NULL;
#endif

#if CONFIG_X_I2C_ENABLE
TaskHandle_t g_i2c_task = NULL;
#endif

#if CONFIG_X_USB_HOST_ENABLE
QueueHandle_t g_key_queue = NULL;
#endif
