// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <stdint.h>

#include <driver/spi_slave.h>

extern spi_slave_transaction_t s_xfer;
extern uint8_t s_tx_buf[260];
extern uint8_t s_rx_buf[260];

void spi_init();
void spi_transfer();
