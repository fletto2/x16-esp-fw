// SPDX-License-Identifier: GPL-3.0-only

#include <freertos/FreeRTOS.h>

#include <driver/gpio.h>
#include <esp_log.h>

#include "config.h"
#include "defs.h"
#include "freertos/idf_additions.h"
#include "sd.h"
#include "spi.h"
#include "wifi.h"

// (1) SMC reset, RESB High -> Low
//     Normal reset procedures
//     Don't hold reset, SMC will do that for us
// (2) SMC power off, RESB High -> Low
//     Normal reset procedures
//     Don't hold reset, either:
//         - System is eventually powered back on, SMC holds reset 500ms
//         - Calypso is unplugged

// (3) Power on reset
//     Normal reset procedures
//     Hold reset 500ms, we can't differentiate between
//        power on reset and Calypso reset
// (4) Calypso reset pressed
//     Same as (3)

// Reset procedures
//     Assert RESB
//     Reset SPI bus, to clear in-progress transactions
//     Wait for DOS task to stop and end in-progress transactions
//     (Optionally) Wait 500ms
//     Deassert RESB
//
//     Wait for CDONE high

void do_reset(bool long_reset);
void reset_init();
void default_cfg();
void reload_cfg();

static bool DRAM_ATTR s_reset_done = false;
static bool DRAM_ATTR s_cdone = false;

static void IRAM_ATTR cdone_isr(void *arg)
{
    // We already CDONEd, and haven't been reset since
    if (s_cdone)
        return;

    if (s_reset_done) {
        gpio_set_level(CONFIG_X_GPIO_CDONE, 0);
        xTaskNotifyIndexedFromISR(g_dos_task, DOS_MAILBOX, DOS_MSG_START, eSetValueWithOverwrite, NULL);
        // This ISR tends to get triggered multiple times, so
        // set a flag to prevent that from happening
        s_cdone = true;
    }
}

static void IRAM_ATTR reset_isr(void *arg)
{
    gpio_set_level(CONFIG_X_GPIO_CDONE, 1);
    s_reset_done = false;
    BaseType_t higher_priority_task_woken = pdFALSE;
    xTaskNotifyIndexedFromISR(
        g_lp_task,
        LP_MAILBOX,
        LP_RESET_MSG_RESET_SHORT,
        eSetValueWithoutOverwrite,
        &higher_priority_task_woken);
    portYIELD_FROM_ISR(higher_priority_task_woken);
}

void reset_init()
{
    gpio_set_intr_type(CONFIG_X_GPIO_RESET, GPIO_INTR_NEGEDGE);
    gpio_isr_handler_add(CONFIG_X_GPIO_RESET, reset_isr, NULL);

    gpio_set_intr_type(CONFIG_X_GPIO_CDONE, GPIO_INTR_POSEDGE);
    gpio_isr_handler_add(CONFIG_X_GPIO_CDONE, cdone_isr, NULL);
    gpio_intr_enable(CONFIG_X_GPIO_CDONE);

    spi_start();
    // Need to long reset, since Calypso might have been reset
    // on its own.
    do_reset(true);
}

void reset_handle_msg(uint32_t msg)
{
    bool long_reset = false;
    switch (msg) {
    case LP_RESET_MSG_RESET_LONG:
        long_reset = true;
        // fallthrough
    case LP_RESET_MSG_RESET_SHORT:
        spi_end();
        spi_start();
        do_reset(long_reset);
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

void do_reset(bool long_reset)
{
    gpio_set_level(CONFIG_X_GPIO_RESET, 0);

    LOG_IF(reset, "resetting");

    while (g_dos_task == NULL)
        vTaskDelay(1);
    xTaskNotifyIndexed(g_dos_task, DOS_MAILBOX, DOS_MSG_STOP_LP, eSetValueWithOverwrite);
    lp_task_wait_for(LP_MSG_ACK);

    if (long_reset)
        vTaskDelay(pdMS_TO_TICKS(500));

    s_reset_done = true;
    s_cdone = false;
    gpio_set_level(CONFIG_X_GPIO_RESET, 1);
}
