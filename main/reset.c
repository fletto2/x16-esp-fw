// SPDX-License-Identifier: GPL-3.0-only
#include <freertos/FreeRTOS.h>

#include <driver/gpio.h>
#include <esp_log.h>

#include "defs.h"
#include "sd.h"

void do_reset();
void reset_loop();

static bool DRAM_ATTR s_reset_done = false;
static bool DRAM_ATTR s_cdone = false;

static void IRAM_ATTR cdone_isr(void *)
{
    if (s_reset_done && !s_cdone) {
        gpio_set_level(CONFIG_X_GPIO_SD_EN, 1);
        s_cdone = true;
    }
}

static void IRAM_ATTR reset_isr(void *)
{
    if (s_reset_done) {
        s_cdone = false;
        s_reset_done = false;
        BaseType_t higher_priority_task_woken = pdFALSE;
        xTaskNotifyIndexedFromISR(
            g_reset_task,
            RESET_MAILBOX,
            RESET_MSG_RESET,
            eSetValueWithoutOverwrite,
            &higher_priority_task_woken);
        portYIELD_FROM_ISR(higher_priority_task_woken);
    }
}

void reset_task(void *)
{
    gpio_set_intr_type(CONFIG_X_GPIO_RESET, GPIO_INTR_NEGEDGE);
    gpio_isr_handler_add(CONFIG_X_GPIO_RESET, reset_isr, NULL);

    gpio_set_intr_type(CONFIG_X_GPIO_CDONE, GPIO_INTR_POSEDGE);
    gpio_isr_handler_add(CONFIG_X_GPIO_CDONE, cdone_isr, NULL);
    gpio_intr_enable(CONFIG_X_GPIO_CDONE);

    do_reset();
    reset_loop();
}

void reset_loop()
{
    bool stopped = false;
    while (true) {
        uint32_t msg = ulTaskNotifyTakeIndexed(RESET_MAILBOX, pdTRUE, portMAX_DELAY);
        switch (msg) {
        case RESET_MSG_START:
            stopped = false;
            break;
#if CONFIG_X_VERA_FLASH_ENABLE
        case RESET_MSG_STOP_FLASH:
            xTaskNotifyIndexed(g_flash_task, FLASH_MAILBOX, FLASH_MSG_ACK, eSetValueWithOverwrite);
            stopped = true;
            continue;
#endif
        case RESET_MSG_RESET:
            if (!stopped)
                break;
        default:
            continue;
        }

        do_reset();
    }
}

void do_reset()
{
    gpio_set_level(CONFIG_X_GPIO_RESET, 0);
    s_cdone = false;
#if CONFIG_X_DOS_ENABLE
    if (g_dos_task != NULL) {
        xTaskNotifyIndexed(g_dos_task, DOS_MAILBOX, DOS_MSG_STOP_RESET, eSetValueWithOverwrite);
        assert(ulTaskNotifyTakeIndexed(RESET_MAILBOX, pdTRUE, portMAX_DELAY) == RESET_MSG_ACK);
    }
#endif

    gpio_set_level(CONFIG_X_GPIO_SD_EN, 0);
    //sd_mount();
    ESP_LOGE("reset", "did reset");
    //sd_unmount();
    s_reset_done = true;
    gpio_set_level(CONFIG_X_GPIO_RESET, 1);
}
