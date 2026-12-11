// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <stdint.h>

#include <driver/spi_slave_hd.h>

extern spi_slave_hd_data_t s_xfer;
extern uint8_t             s_spibuf[];   // SPIBUF_SIZE (spi.c)
// bytes the last request DMA got (a DOS request is 4)
extern volatile size_t     g_spi_rx_len;
// misframed DOS requests: dropped, and recovered (last of several taken)
extern unsigned            g_spi_rx_bad, g_spi_rx_merged;
// request cycle timing (device.c)
extern uint64_t            g_spi_t_work, g_spi_t_collect, g_spi_t_gap;
extern uint32_t            g_spi_cycles, g_spi_gaps;

void spi_start();
void spi_end();
