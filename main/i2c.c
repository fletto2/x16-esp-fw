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
#include <driver/gpio.h>
#include <driver/i2c_slave.h>
#include <esp_log.h>
#include <soc/i2c_periph.h>
#include <soc/i2c_struct.h>

#include <hal/gpio_hal.h>
#include <hal/i2c_hal.h>

#include <esp_private/gpio.h>
#include <esp_private/periph_ctrl.h>
#include <esp_rom_gpio.h>

#include "defs.h"

#define I2C_PORT 0

static void i2c_set_pins();

static DRAM_ATTR uint8_t i2c_cmd = 0xFF;

static IRAM_ATTR void i2c_isr(void *arg)
{
    i2c_dev_t *dev = (i2c_dev_t *)arg;
    uint32_t   int_mask, cnt;

    i2c_ll_get_intr_mask(dev, &int_mask);
    i2c_ll_clear_intr_mask(dev, int_mask);

    if (int_mask == I2C_RXFIFO_WM_INT_ENA_M) {
        i2c_ll_get_rxfifo_cnt(dev, &cnt);
        if (cnt == 0) {
            return;
        }

        uint8_t byte = 0;
        i2c_ll_read_rxfifo(dev, &byte, 1);

        if (i2c_cmd != 0xFF) {
            switch (i2c_cmd) {
            case 0x7f:
                if (byte == 0x00) {
                    ESP_DRAM_LOGE("i2c", "starting dos");
                    xTaskNotifyIndexedFromISR(
                        g_dos_task,
                        DOS_MAILBOX,
                        DOS_MSG_START,
                        eSetValueWithOverwrite,
                        NULL);
                } else if (byte == 0x01) {
                    ESP_DRAM_LOGE("i2c", "stopping dos");
                    xTaskNotifyIndexedFromISR(
                        g_dos_task,
                        DOS_MAILBOX,
                        DOS_MSG_STOP_I2C,
                        eSetValueWithOverwrite,
                        NULL);
                }
            }
            i2c_cmd = 0xFF;
        } else {
            i2c_cmd = byte;
        }
    } else {
        i2c_slave_stretch_cause_t stretch;
        i2c_ll_slave_get_stretch_cause(dev, &stretch);
        //ESP_DRAM_LOGE("i2c", "stretch cause %u", (unsigned)stretch);

        /*cnt = 0;
        // i2c_ll_get_rxfifo_cnt(dev, &cnt);
        if (cnt == 0) {
            ESP_DRAM_LOGE("i2c", "cnt == 0, scl_main_state_last = %u, scl_state_last = %u", (dev->sr.val >> 24) & 0b111, (dev->sr.val >> 28) & 0b111);
            dev->scl_stretch_conf.slave_byte_ack_lvl = 0;
            i2c_ll_update(dev);
            ESP_DRAM_LOGE("i2c", "cnt == 0, scl_main_state_last = %u, scl_state_last = %u", (dev->sr.val >> 24) & 0b111, (dev->sr.val >> 28) & 0b111);
            i2c_ll_slave_get_stretch_cause(dev, &stretch);
            ESP_DRAM_LOGE("i2c", "stretch cause %u", (unsigned)stretch);
            // uint8_t byte = 0x69;
            // i2c_ll_write_txfifo(dev, &byte, 1);
            i2c_ll_slave_clear_stretch(dev);

            return;
        }*/

        uint8_t byte = 0;
        i2c_ll_read_rxfifo(dev, &byte, 1);

        switch (byte) {
        case 0x30:
            byte = 12;
            break;
        case 0x31:
            byte = 34;
            break;
        case 0x32:
            byte = 56;
        case 0x33:
            byte = 0;
            xQueueReceiveFromISR(g_key_queue, &byte, NULL);
            break;
        }

        i2c_ll_write_txfifo(dev, &byte, 1);

        //dev->scl_stretch_conf.slave_byte_ack_lvl = 0;
        //i2c_ll_update(dev);
        i2c_ll_slave_clear_stretch(dev);
    }
}

void i2c_task(void *arg)
{
    i2c_dev_t *dev = I2C_LL_GET_HW(I2C_PORT);
    I2C_RCC_ATOMIC()
    {
        i2c_ll_enable_bus_clock(I2C_PORT, true);
        i2c_ll_reset_register(I2C_PORT);
    }
    I2C_CLOCK_SRC_ATOMIC()
    {
        i2c_ll_enable_controller_clock(dev, true);
    }
    i2c_set_pins();

    ESP_ERROR_CHECK(esp_intr_alloc_intrstatus(
        i2c_periph_signal[I2C_PORT].irq,
        I2C_INTR_ALLOC_FLAG,
        (uint32_t)i2c_ll_get_interrupt_status_reg(dev),
        I2C_RXFIFO_WM_INT_ENA_M | I2C_SLAVE_STRETCH_INT_ENA_M,
        i2c_isr,
        dev,
        NULL));

    i2c_ll_slave_init(dev);
    i2c_ll_set_data_mode(dev, I2C_DATA_MODE_MSB_FIRST, I2C_DATA_MODE_MSB_FIRST);
    i2c_ll_txfifo_rst(dev);
    i2c_ll_rxfifo_rst(dev);
    I2C_CLOCK_SRC_ATOMIC()
    {
        i2c_ll_set_source_clk(dev, I2C_CLK_SRC_DEFAULT);
    }
    i2c_ll_set_slave_addr(dev, 0x11, false);
    i2c_ll_set_txfifo_empty_thr(dev, 0);
    i2c_ll_set_rxfifo_full_thr(dev, 2);
    i2c_ll_set_sda_timing(dev, 10, 0);
    i2c_ll_set_tout(dev, 32000);
    i2c_ll_slave_enable_scl_stretch(dev, true);
    i2c_ll_slave_tx_auto_start_en(dev, true);
    dev->ctr.sda_force_out = 0;
    dev->ctr.scl_force_out = 0;
    dev->scl_stretch_conf.stretch_protect_num = 0x3FF;
    //dev->scl_stretch_conf.slave_byte_ack_ctl_en = 1;
    // dev->scl_stretch_conf.slave_byte_ack_lvl = 0;
    i2c_ll_update(dev);
    i2c_ll_enable_intr_mask(dev, I2C_RXFIFO_WM_INT_ENA_M | I2C_SLAVE_STRETCH_INT_ENA_M);

    while (true) {
        vTaskDelay(10);
    }
}

static void i2c_set_pins()
{
    // SDA pin configurations
    gpio_config_t sda_conf = {
        .intr_type = GPIO_INTR_DISABLE,
        .mode = GPIO_MODE_INPUT_OUTPUT_OD,
        .pull_down_en = false,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pin_bit_mask = 1ULL << CONFIG_X_GPIO_I2C_SDA,
    };
    ESP_ERROR_CHECK(gpio_set_level(CONFIG_X_GPIO_I2C_SDA, 1));
    ESP_ERROR_CHECK(gpio_config(&sda_conf));
    gpio_func_sel(CONFIG_X_GPIO_I2C_SDA, PIN_FUNC_GPIO);
    esp_rom_gpio_connect_out_signal(CONFIG_X_GPIO_I2C_SDA, i2c_periph_signal[I2C_PORT].sda_out_sig, 0, 0);
    esp_rom_gpio_connect_in_signal(CONFIG_X_GPIO_I2C_SDA, i2c_periph_signal[I2C_PORT].sda_in_sig, 0);

    // SCL pin configurations
    gpio_config_t scl_conf = {
        .intr_type = GPIO_INTR_DISABLE,
        .mode = GPIO_MODE_INPUT_OUTPUT_OD,
        .pull_down_en = false,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pin_bit_mask = 1ULL << CONFIG_X_GPIO_I2C_SCL,
    };
    ESP_ERROR_CHECK(gpio_set_level(CONFIG_X_GPIO_I2C_SCL, 1));
    ESP_ERROR_CHECK(gpio_config(&scl_conf));
    gpio_func_sel(CONFIG_X_GPIO_I2C_SCL, PIN_FUNC_GPIO);
    esp_rom_gpio_connect_out_signal(CONFIG_X_GPIO_I2C_SCL, i2c_periph_signal[I2C_PORT].scl_out_sig, 0, 0);
    esp_rom_gpio_connect_in_signal(CONFIG_X_GPIO_I2C_SCL, i2c_periph_signal[I2C_PORT].scl_in_sig, 0);
}
