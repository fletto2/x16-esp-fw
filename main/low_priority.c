// SPDX-License-Identifier: GPL-3.0-only
#include "cfs.h"
#include "defs.h"
#include "portmacro.h"
#include "sd.h"
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/timers.h>

static TimerHandle_t s_sd_check_timer = NULL;

void lp_task_init();
void lp_task_loop();
void lp_task_wait_for(uint32_t msg);
void lp_sd_check_timer_cb(TimerHandle_t timer);

void sd_check();

// The low priority task handles various firmware functions which are not
// especially performance sensitive (such as VERA flashing functions, I2C
// read/write) and/or happen infrequently (such as system resets)
void lp_task(void *arg)
{
    lp_task_init();

    while (1) {
        uint32_t msg = ulTaskNotifyTakeIndexed(LP_MAILBOX, pdTRUE, portMAX_DELAY);

        if (msg >= LP_FLASH_MSG_BASE && msg <= LP_FLASH_MSG_END) {
            flash_handle_msg(msg);
        } else if (msg >= LP_RESET_MSG_BASE && msg <= LP_RESET_MSG_END) {
            reset_handle_msg(msg);
        } else if (msg >= LP_I2C_MSG_BASE && msg <= LP_I2C_MSG_END) {
            i2c_handle_msg(msg);
        } else if (msg == LP_SD_MSG_UNMOUNT) {
            sd_unmount();
            xTimerStart(s_sd_check_timer, portMAX_DELAY);
        } else {
            LOG(lp, "unhandled lp task message: %lu", msg);
        }
    }
}

void lp_task_init()
{
    reset_init();
    flash_init();

    s_sd_check_timer = xTimerCreate(
        NULL,
        pdMS_TO_TICKS(300),
        pdTRUE,
        NULL,
        lp_sd_check_timer_cb);
    xTimerStart(s_sd_check_timer, portMAX_DELAY);
}

void lp_task_wait_for(uint32_t msg)
{
    uint32_t received = ulTaskNotifyTakeIndexed(LP_MAILBOX, pdTRUE, portMAX_DELAY);
    if (received != msg) {
        LOG(lp, "expected msg %u, got %u", msg, received);
        assert(received == msg);
    }
}

void lp_sd_check_timer_cb(TimerHandle_t timer)
{
    sd_check();
}
