// SPDX-License-Identifier: GPL-3.0-only

#include <freertos/FreeRTOS.h>

#include <driver/gpio.h>
#include <esp_log.h>

#include "config.h"
#include "defs.h"
#include "sd.h"
#include "spi.h"
#include "wifi.h"

void do_reset();
void reset_init();
void default_cfg();
void reload_cfg();

static bool DRAM_ATTR s_reset_done = false;
static bool DRAM_ATTR s_cdone = false;
static bool DRAM_ATTR s_not_started = false;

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
            g_lp_task,
            LP_MAILBOX,
            LP_RESET_MSG_RESET,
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
            g_lp_task,
            LP_MAILBOX,
            LP_RESET_MSG_RESET,
            eSetValueWithoutOverwrite,
            &higher_priority_task_woken);
        portYIELD_FROM_ISR(higher_priority_task_woken);
    }
}

void reset_init()
{
    s_startup_timer = xTimerCreate("", 100, pdFALSE, NULL, startup_timer_callback);
    gpio_set_intr_type(CONFIG_X_GPIO_RESET, GPIO_INTR_ANYEDGE);
    gpio_isr_handler_add(CONFIG_X_GPIO_RESET, reset_isr, NULL);

    gpio_set_intr_type(CONFIG_X_GPIO_CDONE, GPIO_INTR_POSEDGE);
    gpio_isr_handler_add(CONFIG_X_GPIO_CDONE, cdone_isr, NULL);
    gpio_intr_enable(CONFIG_X_GPIO_CDONE);

    spi_start();
    do_reset();
}

void reset_handle_msg(uint32_t msg)
{
    switch (msg) {
    case LP_RESET_MSG_RESET:
        spi_end();
        spi_start();
        do_reset();
        break;
    case LP_RESET_MSG_START_SOFT:
        g_reset_byte = 1;
        lp_task_wait_for(LP_RESET_MSG_CONT_SOFT);

        xTaskNotifyIndexed(g_dos_task,
            DOS_MAILBOX,
            DOS_MSG_STOP_LP,
            eSetValueWithOverwrite);
        lp_task_wait_for(LP_MSG_ACK);

        spi_end();
        spi_start();

        xTaskNotifyIndexed(g_dos_task,
            DOS_MAILBOX,
            DOS_MSG_START,
            eSetValueWithOverwrite);

        g_reset_byte = 2;
        spi_slave_hd_write_buffer(SPI2_HOST, 2, (uint8_t *)&g_reset_byte, 1);

        break;
    default:
        break;
    }
}

void do_reset()
{
    gpio_set_level(CONFIG_X_GPIO_RESET, 0);

    LOG_IF(reset, "resetting");
    s_cdone = false;
#if CONFIG_X_DOS_ENABLE
    while (g_dos_task == NULL)
        vTaskDelay(1);
    xTaskNotifyIndexed(g_dos_task, DOS_MAILBOX, DOS_MSG_STOP_LP, eSetValueWithOverwrite);
    lp_task_wait_for(LP_MSG_ACK);
#endif

    gpio_set_level(CONFIG_X_GPIO_SD_EN, 0);

    xTimerStart(s_startup_timer, portMAX_DELAY);
    s_reset_done = true;
    gpio_set_level(CONFIG_X_GPIO_RESET, 1);
}
