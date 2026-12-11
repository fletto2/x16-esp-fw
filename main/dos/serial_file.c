// SPDX-License-Identifier: GPL-3.0-only
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include <driver/uart.h>

#include "defs.h"
#include "dos.h"
#include "serial.h"

// RS-232 as a KERNAL file on the Calypso device:
//   OPEN 5,8,5,"SER:9600,8N1" / PRINT#5 / GET#5 / CLOSE 5
// No EOF; an empty read returns ST=2. One channel at a time.

// most bytes handed over per read; reads never wait for more
#define SER_CHAN_BUF 256

static volatile bool s_claimed;

bool serial_kernal_claimed(void)
{
    return s_claimed;
}

static dos_status ser_close(dos_file *file)
{
    s_claimed = false;
    free(file);
    return DOS_OK;
}

static dos_status ser_read(dos_file *file, dos_channel *chan)
{
    size_t avail = 0;
    int    n = 0;

    // don't wait, the X16 is waiting on us
    uart_get_buffered_data_len(UART_NUM, &avail);
    if (avail > SER_CHAN_BUF)
        avail = SER_CHAN_BUF;
    if (avail > 0)
        n = uart_read_bytes(UART_NUM, chan->buf, avail, 0);
    chan->buflen = n > 0 ? (uint32_t)n : 0;
    return DOS_OK;
}

static dos_status ser_write(dos_file *file, const uint8_t *buf, size_t len)
{
    uart_write_bytes(UART_NUM, buf, len);
    return DOS_OK;
}

static dos_status ser_seek(dos_file *file, size_t pos)
{
    return DOS_ERR(SYNTAX_ERR);
}

// SER[:baud[,8N1][,HW|SW|NONE]], missing fields keep the current setting.
// Baud 300-921600; data bits 5-8, parity N/E/O, stop bits 1 or 2.
static bool ser_apply_params(const char *p)
{
    esp_err_t res = ESP_OK;

    if (*p == 0)
        return true;
    if (*p++ != ':')
        return false;

    char *end;
    long  baud = strtol(p, &end, 10);
    if (end != p) {
        if (baud < 300 || baud > 921600)
            return false;
        res |= uart_set_baudrate(UART_NUM, (uint32_t)baud);
        p = end;
    }

    if (*p == ',' && isdigit((unsigned char)p[1])) {
        char bits = p[1], parity = toupper((unsigned char)p[2]), stop = p[3];
        if (bits < '5' || bits > '8' || (stop != '1' && stop != '2'))
            return false;
        res |= uart_set_word_length(UART_NUM, (uart_word_length_t)(bits - '5'));
        res |= uart_set_stop_bits(UART_NUM, stop == '1' ? UART_STOP_BITS_1 : UART_STOP_BITS_2);
        if (parity == 'N')
            res |= uart_set_parity(UART_NUM, UART_PARITY_DISABLE);
        else if (parity == 'E')
            res |= uart_set_parity(UART_NUM, UART_PARITY_EVEN);
        else if (parity == 'O')
            res |= uart_set_parity(UART_NUM, UART_PARITY_ODD);
        else
            return false;
        p += 4;
    }

    if (*p == ',') {
        p++;
        if (strcasecmp(p, "HW") == 0) {
            res |= uart_set_sw_flow_ctrl(UART_NUM, false, 0, 0);
            // RTS drops at 122 bytes in the 128-byte RX FIFO
            res |= uart_set_hw_flow_ctrl(UART_NUM, UART_HW_FLOWCTRL_CTS_RTS, 122);
        } else if (strcasecmp(p, "SW") == 0) {
            res |= uart_set_hw_flow_ctrl(UART_NUM, UART_HW_FLOWCTRL_DISABLE, 0);
            // XON below 20 bytes in the RX FIFO, XOFF above 100
            res |= uart_set_sw_flow_ctrl(UART_NUM, true, 20, 100);
        } else if (strcasecmp(p, "NONE") == 0) {
            res |= uart_set_hw_flow_ctrl(UART_NUM, UART_HW_FLOWCTRL_DISABLE, 0);
            res |= uart_set_sw_flow_ctrl(UART_NUM, false, 0, 0);
        } else {
            return false;
        }
    } else if (*p != 0) {
        return false;
    }
    return res == ESP_OK;
}

// True if `name` is "SER" or "SER:..." (the status is set). 74 if the port
// is already open, 30 for bad parameters.
bool serial_file_open(struct vdev *vdev, const char *name)
{
    dos_channel *chan = vdev->cur_chan;
    dos_file    *f;

    if (strncasecmp(name, "SER", 3) != 0 || (name[3] != 0 && name[3] != ':'))
        return false;

    if (s_claimed) {
        vdev_set_status(vdev, DOS_ERR(NOT_READY)); // already open
        return true;
    }
    if (!ser_apply_params(name + 3)) {
        vdev_set_status(vdev, DOS_ERR(SYNTAX_ERR));
        return true;
    }

    f = malloc(sizeof(*f));
    chan->buf = malloc(SER_CHAN_BUF);
    if (f == NULL || chan->buf == NULL) {
        free(f);
        free(chan->buf);
        chan->buf = NULL;
        vdev_set_status(vdev, DOS_ERR(NOT_READY));
        return true;
    }
    *f = (dos_file) { .close = ser_close, .read = ser_read, .write = ser_write, .seek = ser_seek };

    uart_flush_input(UART_NUM);
    s_claimed = true;
    chan->file = f;
    chan->mode = DOS_OPEN_READ | DOS_OPEN_WRITE | DOS_OPEN_STREAM;
    chan->len = UINT32_MAX; // no EOF
    chan->pos = 0;
    chan->buflen = 0;
    chan->bufpos = 0;
    vdev_set_status(vdev, DOS_OK);
    return true;
}
