// SPDX-License-Identifier: GPL-3.0-only
#include <string.h>

#include <driver/spi_slave_hd.h>
#include <esp_heap_caps.h>

#include <freertos/FreeRTOS.h>
#include <freertos/idf_additions.h>
#include <freertos/queue.h>
#include <freertos/task.h>

#include <lwip/tcpip.h>
#include <lwip/udp.h>

#include "defs.h"
#include "esp_log.h"
#include "hid.h"
#include "remote.h"

static struct udp_pcb *s_remote_pcb;

// screen dump state
static TaskHandle_t       s_scr_task;
static ip_addr_t          s_scr_addr;
static uint16_t           s_scr_port;
static char               s_scr_mode;
static volatile bool      s_scr_busy;
// s_scr in internal RAM, the SPI ISR writes it with the cache off
static uint8_t           *s_scr;
static char              *s_scr_out;

// "SCR" + mode from addr:port; ignored while a dump is in progress
static void remote_scr_request(const ip_addr_t *addr, uint16_t port, char mode)
{
    uint8_t row1 = 1;

    if (s_scr_busy || s_scr == NULL || s_scr_task == NULL)
        return;
    s_scr_busy = true;
    ip_addr_copy(s_scr_addr, *addr);
    s_scr_port = port;
    s_scr_mode = mode;
    memset(s_scr, ' ', REMOTE_SCR_ROWS * REMOTE_SCR_COLS);
    // the X16 driver sends row 0 on its next keyboard poll
    spi_slave_hd_write_buffer(SPI2_HOST, SPI_BUF_SCR_REQ, &row1, 1);
    xTaskNotifyGive(s_scr_task);
}

void remote_udp_recv(void *arg, struct udp_pcb *pcb, struct pbuf *pb, const ip_addr_t *addr, uint16_t port)
{
    uint8_t              one = 1;
    struct remote_report report;

    if (pb->len == 4 && memcmp(pb->payload, "SCR", 3) == 0) {
        remote_scr_request(addr, port, ((char *)pb->payload)[3]);
        pbuf_free(pb);
        return;
    }
    // ignore short packets
    if (pb->len < sizeof(report)) {
        pbuf_free(pb);
        return;
    }
    memcpy(&report, pb->payload, sizeof(report));

    if (report.key != 0)
        xQueueSend(g_key_queue, &report.key, 3);

    g_mouse_evt[g_cur_mouse_evt].bt = report.bt | (1 << 3);
    g_mouse_evt[g_cur_mouse_evt].dw = report.w;
    g_mouse_evt[g_cur_mouse_evt].changed = true;

    spi_slave_hd_write_buffer(SPI2_HOST, 16, (uint8_t *)&report, 4);
    spi_slave_hd_write_buffer(SPI2_HOST, 15, &one, 1);

    pbuf_free(pb);
}

// chunk at SPI_BUF_SCR_TAG: row (bit 7 = second half), 40 screen codes
void IRAM_ATTR remote_scr_chunk_isr(BaseType_t *awoken)
{
    uint8_t chunk[1 + REMOTE_SCR_COLS / 2];
    uint8_t row, half, next, ff = 0xff;

    spi_slave_hd_read_buffer(SPI2_HOST, SPI_BUF_SCR_TAG, chunk, sizeof(chunk));
    if (chunk[0] == 0xff)
        return;
    spi_slave_hd_write_buffer(SPI2_HOST, SPI_BUF_SCR_TAG, &ff, 1);

    row = chunk[0] & 0x7f;
    half = chunk[0] >> 7;
    if (!s_scr_busy || s_scr == NULL || row >= REMOTE_SCR_ROWS)
        return;
    memcpy(&s_scr[row * REMOTE_SCR_COLS + half * (REMOTE_SCR_COLS / 2)], chunk + 1, REMOTE_SCR_COLS / 2);
    if (!half)
        return;

    next = (row + 1 < REMOTE_SCR_ROWS) ? row + 2 : 0;
    spi_slave_hd_write_buffer(SPI2_HOST, SPI_BUF_SCR_REQ, &next, 1);
    if (next == 0)
        vTaskNotifyGiveFromISR(s_scr_task, awoken);
}

// screen code -> ASCII, '.' for what has no ASCII equivalent
static char scr_to_ascii(uint8_t c, char mode)
{
    if (mode == 'I')
        return (c >= 0x20 && c < 0x7f) ? c : '.';

    c &= 0x7f; // reverse video
    if (c == 0x00)
        return '@';
    if (c <= 0x1a)
        return (mode == 'L') ? 'a' + c - 1 : 'A' + c - 1;
    if (c < 0x20)
        return "[\\]^_"[c - 0x1b];
    if (c < 0x40)
        return c;
    if (mode == 'L' && c >= 0x41 && c <= 0x5a)
        return c;
    if (c == 0x60)
        return ' ';
    return '#'; // graphics
}

static void remote_scr_task(void *arg)
{
    struct pbuf *pb;
    size_t       len = 0;

    while (true) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        // 60 rows at one per frame take 1 s; not done after 3 s means a
        // driver without the screen dump
        bool done = ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(3000)) != 0;
        uint8_t zero = 0;
        spi_slave_hd_write_buffer(SPI2_HOST, SPI_BUF_SCR_REQ, &zero, 1);
        // a last row may still be arriving: its notify isn't a new request
        vTaskDelay(pdMS_TO_TICKS(20));
        ulTaskNotifyTake(pdTRUE, 0);

        if (!done) {
            len = strlcpy(s_scr_out, "no screen from the X16 (driver without screen dump?)\n",
                REMOTE_SCR_ROWS * (REMOTE_SCR_COLS + 1));
        } else if (s_scr_mode == 'R') {
            memcpy(s_scr_out, s_scr, REMOTE_SCR_ROWS * REMOTE_SCR_COLS);
            len = REMOTE_SCR_ROWS * REMOTE_SCR_COLS;
        } else {
            len = 0;
            for (int r = 0; r < REMOTE_SCR_ROWS; r++) {
                int end = REMOTE_SCR_COLS;
                for (int c = 0; c < REMOTE_SCR_COLS; c++)
                    s_scr_out[len + c] = scr_to_ascii(s_scr[r * REMOTE_SCR_COLS + c], s_scr_mode);
                while (end > 0 && s_scr_out[len + end - 1] == ' ')
                    end--;
                len += end;
                s_scr_out[len++] = '\n';
            }
        }

        LOCK_TCPIP_CORE();
        pb = pbuf_alloc(PBUF_TRANSPORT, len, PBUF_RAM);
        if (pb != NULL) {
            memcpy(pb->payload, s_scr_out, len);
            udp_sendto(s_remote_pcb, pb, &s_scr_addr, s_scr_port);
            pbuf_free(pb);
        }
        UNLOCK_TCPIP_CORE();
        s_scr_busy = false;
    }
}

void remote_init()
{
    s_scr = heap_caps_malloc(REMOTE_SCR_ROWS * REMOTE_SCR_COLS, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    s_scr_out = heap_caps_malloc(REMOTE_SCR_ROWS * (REMOTE_SCR_COLS + 1), MALLOC_CAP_SPIRAM);
    if (s_scr == NULL || s_scr_out == NULL) {
        LOG(remote, "no memory for the screen dump");
        free(s_scr);
        free(s_scr_out);
        s_scr = NULL;
        s_scr_out = NULL;
    }
    if (xTaskCreateWithCaps(remote_scr_task, "Screen dump", 3072, NULL, 1, &s_scr_task, MALLOC_CAP_SPIRAM) != pdPASS)
        s_scr_task = NULL;

    LOCK_TCPIP_CORE();
    s_remote_pcb = udp_new();
    udp_bind(s_remote_pcb, IP_ANY_TYPE, REMOTE_PORT);
    udp_recv(s_remote_pcb, remote_udp_recv, NULL);
    UNLOCK_TCPIP_CORE();
}
