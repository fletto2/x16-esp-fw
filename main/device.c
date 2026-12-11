// SPDX-License-Identifier: GPL-3.0-only
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include <driver/spi_slave_hd.h>
#include <esp_log.h>
#include <esp_timer.h>

#include "config.h"
#include "defs.h"
#include "device.h"
#include "dos.h"
#include "spi.h"

const size_t NIFACE = 2;

void     device_exec(struct device *dev);
uint32_t device_loop(struct device *dev);
uint32_t device_spi_xfer(struct device *dev, spi_slave_chan_t chan);

struct device_iface *net_init();

void device_task(void *arg)
{
    size_t i = 0;

    struct device dev = {
        .iface = calloc(sizeof(struct device_iface), NIFACE)
    };

    dev.iface[i++] = dos_init();
    dev.iface[i++] = net_init();

    device_exec(&dev);
}

void device_exec(struct device *dev)
{
    uint32_t msg;
    while (1) {
        msg = ulTaskNotifyTakeIndexed(DOS_MAILBOX, pdTRUE, portMAX_DELAY);
        switch (msg) {
        case DOS_MSG_START:
        case DOS_MSG_RESET:
            break;
        case DOS_MSG_STOP_LP:
            xTaskNotifyIndexed(
                g_lp_task,
                LP_MAILBOX,
                LP_MSG_ACK,
                eSetValueWithOverwrite);
            continue;
        default:
            continue;
        }

        for (size_t i = 0; i < NIFACE; i++) {
            struct device_iface *iface = dev->iface[i];
            iface->start(iface);
        }

        msg = device_loop(dev);

        for (size_t i = 0; i < NIFACE; i++) {
            struct device_iface *iface = dev->iface[i];
            iface->stop(iface);
        }

        xTaskNotifyStateClearIndexed(NULL, DOS_MAILBOX);
        switch (msg) {
        case DOS_MSG_STOP_LP:
            xTaskNotifyIndexed(
                g_lp_task,
                LP_MAILBOX,
                LP_MSG_ACK,
                eSetValueWithOverwrite);
            break;
        }
    }
}

// request cycle timing in us, summed (shown on /cdone)
uint64_t g_spi_t_work, g_spi_t_collect, g_spi_t_gap;
uint32_t g_spi_cycles, g_spi_gaps;

uint32_t device_loop(struct device *dev)
{
    uint32_t msg;
    int64_t  t_tx_done = 0;

    while (1) {
        if ((msg = device_spi_xfer(dev, SPI_SLAVE_CHAN_RX)) != DOS_MSG_SPI)
            return msg;
        int64_t t_rx = esp_timer_get_time();
        // a gap over 10 ms is the X16 doing something else, not overhead
        if (t_tx_done && t_rx - t_tx_done < 10000) {
            g_spi_t_gap += t_rx - t_tx_done;
            g_spi_gaps++;
        }

        uint8_t cmd = s_spibuf[2];
        size_t  len = g_spi_rx_len;

        // DOS byte commands are 4-byte frames, any other length is a
        // misread or truncated request
        if (cmd <= DOS_CMD_ACPTR && len != 4) {
            if (len > 4 && len % 4 == 0 && s_spibuf[len - 2] <= DOS_CMD_ACPTR) {
                // an unfinished request with a whole one after it: take the last
                memmove(s_spibuf, s_spibuf + len - 4, 4);
                cmd = s_spibuf[2];
                g_spi_rx_merged++;
                LOG(dos, "rx %u bytes, using the last request", (unsigned)len);
            } else {
                g_spi_rx_bad++;
                LOG(dos, "rx %u bytes: %02x %02x %02x %02x %02x %02x, dropped",
                    (unsigned)len, s_spibuf[0], s_spibuf[1], s_spibuf[2],
                    s_spibuf[3], s_spibuf[4], s_spibuf[5]);
                // [data, status], or [len lo, len hi, status] for MACPTR
                s_spibuf[0] = 0;
                s_spibuf[1] = DOS_STATUS_NOT_PRESENT;
                s_spibuf[2] = DOS_STATUS_NOT_PRESENT;
                if ((msg = device_spi_xfer(dev, SPI_SLAVE_CHAN_TX)) != DOS_MSG_SPI)
                    return msg;
                continue;
            }
        }

        for (size_t i = 0; i < NIFACE; i++) {
            struct device_iface *iface = dev->iface[i];
            if (cmd >= iface->cmd_start && cmd <= iface->cmd_end)
                iface->cmd(iface, cmd, s_spibuf);
        }

        int64_t t_reply = esp_timer_get_time();
        g_spi_t_work += t_reply - t_rx;
        if ((msg = device_spi_xfer(dev, SPI_SLAVE_CHAN_TX)) != DOS_MSG_SPI)
            return msg;
        t_tx_done = esp_timer_get_time();
        g_spi_t_collect += t_tx_done - t_reply;
        g_spi_cycles++;
    }
}

uint32_t device_spi_xfer(struct device *dev, spi_slave_chan_t chan)
{
    uint32_t msg;

    spi_slave_hd_queue_trans(SPI2_HOST, chan, &s_xfer, portMAX_DELAY);
    msg = ulTaskNotifyTakeIndexed(DOS_MAILBOX, pdTRUE, portMAX_DELAY);
    return msg;
}
