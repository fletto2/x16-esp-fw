// SPDX-License-Identifier: GPL-3.0-only
#include "defs.h"
#include <esp_log.h>

void lp_task_init();
void lp_task_loop();
void lp_task_wait_for(uint32_t msg);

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
        } else {
            LOG(lp, "unhandled lp task message: %lu", msg);
        }
    }
}

void lp_task_init()
{
    reset_init();
    flash_init();
}

void lp_task_wait_for(uint32_t msg)
{
    assert(ulTaskNotifyTakeIndexed(LP_MAILBOX, pdTRUE, portMAX_DELAY) == msg);
}
