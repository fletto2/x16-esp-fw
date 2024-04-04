// SPDX-License-Identifier: GPL-3.0-only
// Parts taken from ESP-IDF
/*
 * SPDX-FileCopyrightText: 2023-2024 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "../esp_driver_i2c/i2c_private.h"
#include <driver/i2c_slave.h>
#include <esp_log.h>
#include <soc/i2c_periph.h>
#include <soc/i2c_struct.h>

#include "defs.h"

#define I2C_PORT 0

void i2c_task(void *arg)
{
    i2c_slave_config_t slave_config = {
        .i2c_port = I2C_PORT,
        .sda_io_num = GPIO_SDA,
        .scl_io_num = GPIO_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .send_buf_depth = 1,
        .slave_addr = 0x11,
        .addr_bit_len = I2C_ADDR_BIT_LEN_7,
        .intr_priority = 3,
        .flags = {
            .broadcast_en = false,
            .access_ram_en = true }
    };
    i2c_slave_dev_handle_t slv;
    ESP_ERROR_CHECK(i2c_new_slave_device(&slave_config, &slv));

    // the driver does not enable interrupts (why?), so do it manually
    i2c_ll_enable_intr_mask(slv->base->hal.dev, I2C_LL_SLAVE_RX_EVENT_INTR);

    i2c_slave_evt_t evt;
    uint8_t         buf[32];
    while (true) {
        uint32_t cnt;
        xQueueReceive(slv->slv_evt_queue, &evt, portMAX_DELAY);
        i2c_ll_get_rxfifo_cnt(slv->base->hal.dev, &cnt);
        if (cnt != 0) {
            i2c_ll_read_by_nonfifo(slv->base->hal.dev, 0, buf, 32);
            i2c_ll_rxfifo_rst(slv->base->hal.dev);

            ESP_LOGE("i2c", "buf[0] = %x", (unsigned)buf[0]);
            switch (buf[0]) {
            case 1:
                xTaskNotifyIndexed(
                    s_dos_task,
                    DOS_MAILBOX,
                    DOS_MSG_START,
                    eSetValueWithOverwrite);
                break;
            case 2:
                xTaskNotifyIndexed(
                    s_dos_task,
                    DOS_MAILBOX,
                    DOS_MSG_STOP_I2C,
                    eSetValueWithOverwrite);
                break;
            default:
                break;
            }
        }
    }
}
