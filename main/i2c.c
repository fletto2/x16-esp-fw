// SPDX-License-Identifier: GPL-3.0-only
// Parts taken from ESP-IDF
/*
 * SPDX-FileCopyrightText: 2023-2024 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <driver/gpio.h>
#include <driver/i2c_slave.h>
#include <esp_log.h>
#include <soc/i2c_periph.h>
#include <soc/i2c_struct.h>

#include <hal/gpio_hal.h>
#include <hal/i2c_hal.h>

#include <esp_rom_gpio.h>

#include "defs.h"
#include "esp_pm.h"

#define I2C_PORT 0

uint8_t periph_rcc_acquire_enter(periph_module_t periph);
void periph_rcc_acquire_exit(periph_module_t periph, uint8_t ref_count);
uint8_t periph_rcc_release_enter(periph_module_t periph);
void periph_rcc_release_exit(periph_module_t periph, uint8_t ref_count);
void periph_rcc_enter(void);
void periph_rcc_exit(void);

esp_err_t gpio_func_sel(gpio_num_t gpio_num, uint32_t func);

#define PERIPH_RCC_ACQUIRE_ATOMIC(periph, rc_name)                \
    for (uint8_t rc_name, i = 1, __DECLARE_RCC_RC_ATOMIC_ENV;     \
         i ? (rc_name = periph_rcc_acquire_enter(periph), 1) : 0; \
         periph_rcc_acquire_exit(periph, rc_name), i--)

/**
 * @brief Release the RCC lock for a peripheral module
 *
 * @note User code protected by this macro should be as short as possible, because it's a critical section
 * @note This macro will decrease the reference lock of that peripheral.
 *       You can get the value after the decrease from the `rc_name` local variable
 */
#define PERIPH_RCC_RELEASE_ATOMIC(periph, rc_name)                \
    for (uint8_t rc_name, i = 1, __DECLARE_RCC_RC_ATOMIC_ENV;     \
         i ? (rc_name = periph_rcc_release_enter(periph), 1) : 0; \
         periph_rcc_release_exit(periph, rc_name), i--)

/**
 * @brief A simplified version of `PERIPH_RCC_ACQUIRE/RELEASE_ATOMIC`, without a reference count
 *
 * @note User code protected by this macro should be as short as possible, because it's a critical section
 */
#define PERIPH_RCC_ATOMIC()                   \
    for (int i = 1, __DECLARE_RCC_ATOMIC_ENV; \
         i ? (periph_rcc_enter(), 1) : 0;     \
         periph_rcc_exit(), i--)

#if SOC_PERIPH_CLK_CTRL_SHARED
#define I2C_CLOCK_SRC_ATOMIC() PERIPH_RCC_ATOMIC()
#else
#define I2C_CLOCK_SRC_ATOMIC()
#endif

#if !SOC_RCC_IS_INDEPENDENT
#define I2C_RCC_ATOMIC() PERIPH_RCC_ATOMIC()
#else
#define I2C_RCC_ATOMIC()
#endif

#if SOC_LP_I2C_SUPPORTED
#define LP_I2C_SRC_CLK_ATOMIC() PERIPH_RCC_ATOMIC()
#define LP_I2C_BUS_CLK_ATOMIC() PERIPH_RCC_ATOMIC()
#endif

#if CONFIG_I2C_ISR_IRAM_SAFE
#define I2C_MEM_ALLOC_CAPS (MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)
#else
#define I2C_MEM_ALLOC_CAPS (MALLOC_CAP_DEFAULT)
#endif

// I2C driver object is per-mode, the interrupt source is shared between modes
#if CONFIG_I2C_ISR_IRAM_SAFE
#define I2C_INTR_ALLOC_FLAG (ESP_INTR_FLAG_SHARED | ESP_INTR_FLAG_IRAM | ESP_INTR_FLAG_LOWMED)
#else
#define I2C_INTR_ALLOC_FLAG (ESP_INTR_FLAG_SHARED | ESP_INTR_FLAG_LOWMED)
#endif

#define I2C_ALLOW_INTR_PRIORITY_MASK ESP_INTR_FLAG_LOWMED

#define I2C_PM_LOCK_NAME_LEN_MAX       16
#define I2C_STATIC_OPERATION_ARRAY_MAX 6

#define ACK_VAL  0
#define NACK_VAL 1

#define I2C_TRANS_READ_COMMAND(ack_value)                  \
    {                                                      \
        .ack_val = (ack_value), .op_code = I2C_LL_CMD_READ \
    }
#define I2C_TRANS_WRITE_COMMAND(ack_check)                 \
    {                                                      \
        .ack_en = (ack_check), .op_code = I2C_LL_CMD_WRITE \
    }
#define I2C_TRANS_STOP_COMMAND     \
    {                              \
        .op_code = I2C_LL_CMD_STOP \
    }
#define I2C_TRANS_START_COMMAND       \
    {                                 \
        .op_code = I2C_LL_CMD_RESTART \
    }

typedef struct i2c_bus_t        i2c_bus_t;
typedef struct i2c_master_bus_t i2c_master_bus_t;
typedef struct i2c_bus_t       *i2c_bus_handle_t;
typedef struct i2c_master_dev_t i2c_master_dev_t;
typedef struct i2c_slave_dev_t  i2c_slave_dev_t;

typedef enum {
    I2C_BUS_MODE_MASTER = 0,
    I2C_BUS_MODE_SLAVE = 1,
} i2c_bus_mode_t;

typedef enum {
    I2C_SLAVE_FIFO = 0,
    I2C_SLAVE_NONFIFO = 1,
} i2c_slave_fifo_mode_t;

enum {
    I2C_TRANS_QUEUE_READY,
    I2C_TRANS_QUEUE_PROGRESS,
    I2C_TRANS_QUEUE_COMPLETE,
    I2C_TRANS_QUEUE_MAX,
};

typedef struct {
    i2c_ll_hw_cmd_t hw_cmd; // I2C command, defined by hardware
    uint8_t        *data; // Pointer to data
    uint16_t        bytes_used; // I2C data has been used
    size_t          total_bytes; // Total bytes to be transferred
} i2c_operation_t;

typedef struct {
    uint32_t         device_address; // Address of I2C device
    i2c_operation_t *ops; // Pointer to I2C operation structure
    size_t           cmd_count; // Record how many I2C hardware commands in one transaction
} i2c_transaction_t;

/**
 * @brief Acquire I2C bus handle
 *
 * @param port_num I2C port number.
 * @return
 *      - ESP_OK: Acquire bus handle successfully.
 *      - ESP_ERR_INVALID_ARG: Argument error.
 *      - ESP_ERR_INVALID_STATE: Acquire bus invalid state because bus has already acquired.
 */
esp_err_t i2c_acquire_bus_handle(i2c_port_num_t port_num, i2c_bus_handle_t *i2c_new_bus, i2c_bus_mode_t mode);

/**
 * @brief Release I2C bus handle
 *
 * @param i2c_bus I2C bus handle, returned from `i2c_acquire_bus_handle`
 * @return ESP_OK: If release successfully
 *         ESP_ERR_INVALID_STATE: Release bus failed because same bus has been required several times.
 *         Otherwise: Other reasons.
 */
esp_err_t i2c_release_bus_handle(i2c_bus_handle_t i2c_bus);

/**
 * @brief Set clock source for I2C peripheral
 *
 * @param handle I2C bus handle
 * @param clk_src Clock source
 * @return
 *      - ESP_OK: Set clock source successfully
 *      - ESP_ERR_NOT_SUPPORTED: Set clock source failed because the clk_src is not supported
 *      - ESP_ERR_INVALID_STATE: Set clock source failed because the clk_src is different from other I2C controller
 *      - ESP_FAIL: Set clock source failed because of other error
 */
esp_err_t i2c_select_periph_clock(i2c_bus_handle_t handle, soc_module_clk_t clk_src);

/**
 * @brief Set I2C SCL/SDA pins
 *
 * @param handle I2C bus handle
 * @return
 *      - ESP_OK: I2C set SCL/SDA pins successfully.
 *      - ESP_ERR_INVALID_ARG: Argument error.
 *      - Otherwise: Set SCL/SDA IOs error.
 */
esp_err_t i2c_common_set_pins(i2c_bus_handle_t handle);

static void i2c_set_pins();

static DRAM_ATTR uint8_t s_i2c_cmd = 0xFF;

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

        if (s_i2c_cmd != 0xFF) {
            switch (s_i2c_cmd) {
#if CONFIG_X_USB_HOST_ENABLE
            case 0x34:
                xQueueSendFromISR(g_kb_light_queue, &byte, NULL);
                break;
#endif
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
                break;
            }
            s_i2c_cmd = 0xFF;
        } else {
            s_i2c_cmd = byte;
        }
    } else {
        uint8_t byte = 0;
        i2c_ll_read_rxfifo(dev, &byte, 1);

        switch (byte) {
        case 0x30:
            byte = 12;
            i2c_ll_write_txfifo(dev, &byte, 1);
            break;
        case 0x31:
            byte = 34;
            i2c_ll_write_txfifo(dev, &byte, 1);
            break;
        case 0x32:
            byte = 56;
            i2c_ll_write_txfifo(dev, &byte, 1);
            break;
#if CONFIG_X_USB_HOST_ENABLE
        case 0x33:
            byte = 0;
            xQueueReceiveFromISR(g_key_queue, &byte, NULL);
            i2c_ll_write_txfifo(dev, &byte, 1);
            break;
        case 0x35: {
            struct mouse_event *evt = g_mouse_evt + g_cur_mouse_evt;
            if (g_cur_mouse_evt == 0) {
                g_mouse_evt[1].bt = evt->bt;
                g_cur_mouse_evt = 1;
            } else {
                g_mouse_evt[0].bt = evt->bt;
                g_cur_mouse_evt = 0;
            }

            i2c_ll_write_txfifo(dev, (uint8_t *)evt, sizeof(struct mouse_event));

            evt->x = 0;
            evt->y = 0;
            evt->w = 0;
        } break;
#endif
        }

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
    // dev->scl_stretch_conf.slave_byte_ack_ctl_en = 1;
    //  dev->scl_stretch_conf.slave_byte_ack_lvl = 0;
    i2c_ll_update(dev);
    i2c_ll_enable_intr_mask(dev, I2C_RXFIFO_WM_INT_ENA_M | I2C_SLAVE_STRETCH_INT_ENA_M);

    while (true) {
        vTaskDelay(10);
    }
}

static void i2c_set_pins()
{
    gpio_config_t sda_conf, scl_conf;

    // SDA pin configurations
    sda_conf = (gpio_config_t) {
        .intr_type = GPIO_INTR_DISABLE,
        .mode = GPIO_MODE_INPUT_OUTPUT_OD,
        .pull_down_en = false,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pin_bit_mask = 1ULL << CONFIG_X_GPIO_I2C_SDA,
    };
    gpio_set_level(CONFIG_X_GPIO_I2C_SDA, 1);
    gpio_config(&sda_conf);
    gpio_func_sel(CONFIG_X_GPIO_I2C_SDA, PIN_FUNC_GPIO);
    esp_rom_gpio_connect_out_signal(CONFIG_X_GPIO_I2C_SDA, i2c_periph_signal[I2C_PORT].sda_out_sig, 0, 0);
    esp_rom_gpio_connect_in_signal(CONFIG_X_GPIO_I2C_SDA, i2c_periph_signal[I2C_PORT].sda_in_sig, 0);

    // SCL pin configurations
    scl_conf = (gpio_config_t) {
        .intr_type = GPIO_INTR_DISABLE,
        .mode = GPIO_MODE_INPUT_OUTPUT_OD,
        .pull_down_en = false,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pin_bit_mask = 1ULL << CONFIG_X_GPIO_I2C_SCL,
    };
    gpio_set_level(CONFIG_X_GPIO_I2C_SCL, 1);
    gpio_config(&scl_conf);
    gpio_func_sel(CONFIG_X_GPIO_I2C_SCL, PIN_FUNC_GPIO);
    esp_rom_gpio_connect_out_signal(CONFIG_X_GPIO_I2C_SCL, i2c_periph_signal[I2C_PORT].scl_out_sig, 0, 0);
    esp_rom_gpio_connect_in_signal(CONFIG_X_GPIO_I2C_SCL, i2c_periph_signal[I2C_PORT].scl_in_sig, 0);
}
