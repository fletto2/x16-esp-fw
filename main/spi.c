// SPDX-License-Identifier: GPL-3.0-only
#include <driver/gpio.h>
#include <driver/gptimer.h>
#include <driver/spi_slave.h>
#include <rom/ets_sys.h>
#include <esp_log.h>

#include <hal/spi_hal.h>
#include <soc/spi_periph.h>
#include <soc/spi_struct.h>

#include "defs.h"

spi_slave_transaction_t s_xfer;
uint8_t                 s_tx_buf[260] __attribute__((aligned(4)));
uint8_t                 s_rx_buf[260] __attribute__((aligned(4)));
extern uint32_t         spi_ready;

static IRAM_ATTR void post_setup_cb(spi_slave_transaction_t *t)
{
    spi_ready = 1;
}

static IRAM_ATTR void post_trans_cb(spi_slave_transaction_t *t)
{
    BaseType_t higher_priority_task_woken = pdFALSE;
    xTaskNotifyIndexedFromISR(
        s_dos_task,
        DOS_MAILBOX,
        DOS_MSG_SPI,
        eSetValueWithoutOverwrite,
        &higher_priority_task_woken);
    portYIELD_FROM_ISR(higher_priority_task_woken);
}

void spi_start()
{
    esp_err_t ret;

    ESP_LOGE("spi", "%x", *((volatile uint32_t *)0x6000410C));

    spi_bus_config_t buscfg = {
        .mosi_io_num = GPIO_FPGA_MOSI,
        .miso_io_num = GPIO_FPGA_MISO,
        .sclk_io_num = GPIO_FPGA_SCLK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1
    };

    ESP_LOGE(TAG, "test0");
    spi_slave_interface_config_t slvcfg = {
        .mode = 0,
        .spics_io_num = GPIO_FPGA_CS,
        .queue_size = 1,
        .flags = SPI_SLAVE_NO_RETURN_RESULT,
        .post_setup_cb = post_setup_cb,
        .post_trans_cb = post_trans_cb
    };

    gpio_set_pull_mode(GPIO_FPGA_MOSI, GPIO_PULLUP_ONLY);
    gpio_set_pull_mode(GPIO_FPGA_SCLK, GPIO_PULLUP_ONLY);

    ESP_LOGE(TAG, "test1");
    ret = spi_slave_initialize(SPI2_HOST, &buscfg, &slvcfg, SPI_DMA_CH_AUTO);

    gpio_config_t gpio = {
        .pin_bit_mask = (1ULL << GPIO_FPGA_CS),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_ANYEDGE
    };
    gpio_config(&gpio);

    intr_matrix_set(0, ETS_GPIO_NMI_SOURCE, 14);
    *((volatile uint32_t *)0x6000410C) |= (1 << 14);
    *((volatile uint32_t *)0x6000430C) = (1 << 7) | (0x38);
    ESP_LOGE(TAG, "test2");
    assert(ret == ESP_OK);

    s_xfer.length = 8 * 260;
    s_xfer.tx_buffer = s_tx_buf;
    s_xfer.rx_buffer = s_rx_buf;
    s_xfer.user = NULL;

    spi_dev_t *spi2 = SPI_LL_GET_HW(1);
    // magic bit to output data half a SPI cycle early
    spi2->slave.rsck_data_out = 1;

    ESP_LOGE(TAG, "ready");
}

void spi_end()
{
    spi_slave_free(SPI2_HOST);

    gpio_config_t g = {
        .pin_bit_mask = ((uint64_t)1 << GPIO_FPGA_MOSI) | ((uint64_t)1 << GPIO_FPGA_MISO)
            | ((uint64_t)1 << GPIO_FPGA_SCLK) | ((uint64_t)1 << GPIO_FPGA_CS),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE
    };
    gpio_config(&g);
}
