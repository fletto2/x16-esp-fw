// SPDX-License-Identifier: GPL-3.0-only
#include <driver/gpio.h>
#include <driver/gptimer.h>
#include <driver/spi_slave.h>
#include <driver/gpio_filter.h>
#include <esp_log.h>
#include <rom/ets_sys.h>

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
    gpio_set_level(GPIO_READY, 1);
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

static IRAM_ATTR void cs_irq(void *)
{
    gpio_set_level(GPIO_READY, 0);
}

void spi_start()
{
    esp_err_t ret;

    spi_bus_config_t buscfg = {
        .mosi_io_num = GPIO_FPGA_MOSI,
        .miso_io_num = GPIO_FPGA_MISO,
        .sclk_io_num = GPIO_FPGA_SCLK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .isr_cpu_id = ESP_INTR_CPU_AFFINITY_0
    };

    spi_slave_interface_config_t slvcfg = {
        .mode = 0,
        .spics_io_num = GPIO_DEV_CS,
        .queue_size = 100,
        .flags = SPI_SLAVE_NO_RETURN_RESULT,
        .post_setup_cb = post_setup_cb,
        .post_trans_cb = post_trans_cb
    };

    gpio_set_pull_mode(GPIO_FPGA_MOSI, GPIO_PULLUP_ONLY);
    gpio_set_pull_mode(GPIO_FPGA_SCLK, GPIO_PULLUP_ONLY);

    ret = spi_slave_initialize(SPI2_HOST, &buscfg, &slvcfg, SPI_DMA_CH_AUTO);

    gpio_config_t gpio = {
        .pin_bit_mask = (1ULL << GPIO_DEV_CS),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_NEGEDGE
    };
    ESP_ERROR_CHECK(gpio_config(&gpio));
    ESP_ERROR_CHECK(gpio_isr_handler_add(GPIO_DEV_CS, cs_irq, NULL));
    ESP_ERROR_CHECK(gpio_intr_enable(GPIO_DEV_CS));

    gpio_pin_glitch_filter_config_t glitch_cfg = {
        .gpio_num = GPIO_FPGA_SCLK,
    };
    gpio_glitch_filter_handle_t glitch_handle;
    ESP_ERROR_CHECK(gpio_new_pin_glitch_filter(&glitch_cfg, &glitch_handle));
    ESP_ERROR_CHECK(gpio_glitch_filter_enable(glitch_handle));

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
