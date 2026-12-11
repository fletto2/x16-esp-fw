// SPDX-License-Identifier: GPL-3.0-only
#include "defs.h"
#include <driver/spi_slave_hd.h>
#include <esp_http_server.h>
#include <esp_log.h>

union i2c_access i2c_access;

void i2c_handle_msg(uint32_t msg)
{
    switch (msg) {
    case LP_I2C_MSG_DO_I2C_ACCESS: {
        uint8_t value;
        uint8_t buf;

        spi_slave_hd_write_buffer(SPI2_HOST, 16, i2c_access.register_access, 3);
        buf = 0b10000000;
        spi_slave_hd_write_buffer(SPI2_HOST, 15, &buf, 1);

        bool done = lp_task_wait_i2c();

        spi_slave_hd_read_buffer(SPI2_HOST, 16, &value, 1);
        buf = 0;
        spi_slave_hd_write_buffer(SPI2_HOST, 15, &buf, 1);

        if (done)
            httpd_resp_send(s_req, (char *)&value, 1);
        else
            httpd_resp_send_err(s_req, HTTPD_500_INTERNAL_SERVER_ERROR, "X16 did not do the I2C access");
        flash_req_complete();
    } break;
    case LP_I2C_MSG_DO_RTC_ACCESS: {
        uint8_t register_access[3] = { 0, 0, 0x6f };
        uint8_t buf;

        if (i2c_access.rtc.write)
            register_access[2] += 0b10000000;

        for (uint8_t i = 0; i < 7; i++) {
            register_access[0] = i2c_access.rtc.date_time[i];
            register_access[1] = i;

            spi_slave_hd_write_buffer(SPI2_HOST, 16, register_access, 3);
            buf = 0b10000000;
            spi_slave_hd_write_buffer(SPI2_HOST, 15, &buf, 1);

            if (!lp_task_wait_i2c()) {
                LOG(lp, "RTC access skipped, X16 not answering");
                break;
            }

            spi_slave_hd_read_buffer(SPI2_HOST, 16, &i2c_access.rtc.date_time[i], 1);
        }

        buf = 0;
        spi_slave_hd_write_buffer(SPI2_HOST, 15, &buf, 1);
    } break;
    default:
        break;
    }
}
