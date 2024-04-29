// SPDX-License-Identifier: GPL-3.0-only
#include <freertos/FreeRTOS.h>

#include <driver/gpio.h>
#include <esp_log.h>

#include "defs.h"
#include "sd.h"

void do_reset();
void reset_loop();

extern bool    cdone;
bool DRAM_ATTR reset_done = false;

static void IRAM_ATTR reset_isr(void *)
{
    if (reset_done) {
        cdone = false;
        reset_done = false;
        BaseType_t higher_priority_task_woken = pdFALSE;
        xTaskNotifyIndexedFromISR(
            s_reset_task,
            RESET_MAILBOX,
            RESET_MSG_RESET,
            eSetValueWithoutOverwrite,
            &higher_priority_task_woken);
        portYIELD_FROM_ISR(higher_priority_task_woken);
    }
}

void reset_task(void *)
{
    gpio_set_intr_type(GPIO_RESET, GPIO_INTR_NEGEDGE);
    gpio_isr_handler_add(GPIO_RESET, reset_isr, NULL);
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
        case RESET_MSG_STOP_FLASH:
            xTaskNotifyIndexed(s_flash_task, FLASH_MAILBOX, FLASH_MSG_ACK, eSetValueWithOverwrite);
            stopped = true;
            continue;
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
    gpio_set_level(GPIO_RESET, 0);
    if (s_dos_task != NULL) {
        xTaskNotifyIndexed(s_dos_task, DOS_MAILBOX, DOS_MSG_STOP_RESET, eSetValueWithOverwrite);
        assert(ulTaskNotifyTakeIndexed(RESET_MAILBOX, pdTRUE, portMAX_DELAY) == RESET_MSG_ACK);
    }

    gpio_set_level(GPIO_SD_EN, 0);
    //sd_mount();
    ESP_LOGE("reset", "reset things");
    //sd_unmount();
    gpio_set_level(GPIO_RESET, 1);
    reset_done = true;
}
