// SPDX-License-Identifier: GPL-3.0-only
#include <driver/gpio.h>
#include <driver/gptimer.h>
#include <driver/spi_slave.h>
#include <esp_log.h>

#include "spitest.h"

spi_slave_transaction_t s_xfer;
uint8_t                 s_tx_buf[260] __attribute__((aligned(4)));
uint8_t                 s_rx_buf[260] __attribute__((aligned(4)));

static void post_setup_cb(spi_slave_transaction_t *t)
{
    gpio_set_level(GPIO_READY, 1);
}

static void post_trans_cb(spi_slave_transaction_t *t)
{
    BaseType_t higher_priority_task_woken = pdFALSE;
    xTaskNotifyIndexedFromISR(
        s_dos_task,
        DOS_MAILBOX,
        DOS_MSG_SPI,
        eSetValueWithoutOverwrite,
        &higher_priority_task_woken
    );

    portYIELD_FROM_ISR(higher_priority_task_woken);
}

static void cs_isr(void *)
{
    gpio_set_level(GPIO_READY, 0);
}

void spi_init()
{
    esp_err_t ret;

    spi_bus_config_t buscfg = {
        .mosi_io_num = GPIO_FPGA_MOSI,
        .miso_io_num = GPIO_FPGA_MISO,
        .sclk_io_num = GPIO_FPGA_SCLK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1
    };

    spi_slave_interface_config_t slvcfg = {
        .mode = 0,
        .spics_io_num = GPIO_DEV_CS,
        .queue_size = 101,
        .flags = 0,
        .post_setup_cb = post_setup_cb,
        .post_trans_cb = post_trans_cb
    };

    gpio_config_t g = {
        .pin_bit_mask = (1 << GPIO_READY),
        .mode = GPIO_MODE_OUTPUT,
        .intr_type = GPIO_INTR_DISABLE
    };
    ret = gpio_config(&g);
    assert(ret == ESP_OK);
    gpio_set_level(GPIO_READY, 0);

    gpio_set_pull_mode(GPIO_FPGA_MOSI, GPIO_PULLUP_ONLY);
    gpio_set_pull_mode(GPIO_FPGA_SCLK, GPIO_PULLUP_ONLY);
    gpio_set_pull_mode(GPIO_DEV_CS, GPIO_PULLUP_ONLY);

    gpio_set_intr_type(GPIO_DEV_CS, GPIO_INTR_NEGEDGE);
    gpio_isr_handler_add(GPIO_DEV_CS, cs_isr, NULL);
    gpio_intr_enable(GPIO_DEV_CS);

    ret = spi_slave_initialize(SPI2_HOST, &buscfg, &slvcfg, SPI_DMA_CH_AUTO);
    assert(ret == ESP_OK);

    s_xfer.length = 8 * 260;
    s_xfer.tx_buffer = s_tx_buf;
    s_xfer.rx_buffer = s_rx_buf;
    s_xfer.user = NULL;

    ESP_LOGI(TAG, "ready");
}
