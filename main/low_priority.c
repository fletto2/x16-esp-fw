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

        // the reset message may have been eaten by one of the waits above
        if (reset_pending())
            reset_handle_msg(LP_RESET_MSG_RESET_SHORT);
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

// drops anything else; a dropped reset is picked up via reset_pending()
void lp_task_wait_for(uint32_t msg)
{
    uint32_t received;

    while ((received = ulTaskNotifyTakeIndexed(LP_MAILBOX, pdTRUE, portMAX_DELAY)) != msg) {
        if (received != LP_RESET_MSG_RESET_SHORT)
            LOG(lp, "expected msg %lu, got %lu", msg, received);
    }
}

// lp_task_wait_for() with a timeout, false if nothing came
bool lp_task_wait_for_timeout(uint32_t msg, TickType_t ticks)
{
    uint32_t received = ulTaskNotifyTakeIndexed(LP_MAILBOX, pdTRUE, ticks);
    if (received == 0)
        return false;
    if (received != msg)
        LOG(lp, "expected msg %lu, got %lu", msg, received);
    return received == msg;
}

// The X16 only does the access while its Calypso driver runs: give up after
// 1 s, or at once on a reset
bool lp_task_wait_i2c()
{
    TickType_t start = xTaskGetTickCount();
    TickType_t limit = pdMS_TO_TICKS(1000);

    for (;;) {
        TickType_t spent = xTaskGetTickCount() - start;
        if (spent >= limit)
            return false;
        uint32_t received = ulTaskNotifyTakeIndexed(LP_MAILBOX, pdTRUE, limit - spent);
        if (received == LP_I2C_MSG_I2C_ACCESS_DONE)
            return true;
        if (reset_pending())
            return false;
        if (received)
            LOG(lp, "dropped msg %lu during I2C access", received);
    }
}

void lp_sd_check_timer_cb(TimerHandle_t timer)
{
    reset_check();
    sd_check();
}
