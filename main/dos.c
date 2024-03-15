// SPDX-License-Identifier: GPL-3.0-only
#include <arpa/inet.h>
#include <fcntl.h>
#include <string.h>
#include <sys/socket.h>

#include <driver/gpio.h>
#include <driver/gptimer.h>
#include <esp_log.h>

#include <smb2/libsmb2.h>
#include <smb2/smb2.h>

#include "dos.h"
#include "spi.h"
#include "defs.h"

static gptimer_handle_t s_gptimer = NULL;
static void             dos_chan_read(dos_t *);
static void             dos_chan_readdir(dos_t *);
static bool             dos_spi_transfer(dos_t *);
static void             dos_shutdown(dos_t *);

dos_t *dos_init(struct smb2_context *smb, struct smb2_url *url)
{
    gptimer_config_t timer_config = {
        .clk_src = GPTIMER_CLK_SRC_DEFAULT,
        .direction = GPTIMER_COUNT_UP,
        .resolution_hz = 1 * 1000 * 1000
    };
    ESP_ERROR_CHECK(gptimer_new_timer(&timer_config, &s_gptimer));
    gptimer_enable(s_gptimer);
    gptimer_start(s_gptimer);

    channel_t *chans = calloc(16, sizeof(channel_t));
    for (int i = 0; i < 16; i++) {
        chans[i].name = malloc(256);
    }

    dos_t *dos = malloc(sizeof(dos_t));
    *dos = (dos_t) {
        .talking = false,
        .listening = false,
        .opening = false,

        .addr = 0,
        .pos = 0,

        .chans = chans,
        .chan = chans,
        .nchan = 0,

        .start_time = 0,
        .end_time = 0,

        .smb = smb,
        .url = url,
    };

    return dos;
}

void dos_exec(dos_t *dos)
{
    uint8_t h, l;

    bool log_time = false;
    while (1) {
        if (dos_spi_transfer(dos))
            continue;

        s_tx_buf[0] = 0;
        s_tx_buf[1] = DOS_STATUS_OK;

        // ESP_LOGI(TAG, "%x %x %u", (unsigned)s_rx_buf[2], (unsigned)s_rx_buf[3], s_xfer.trans_len);
        // ESP_LOGI(TAG, "%x", (unsigned)s_rx_buf[0]);

        uint16_t len = s_rx_buf[4];
        if (len == 0)
            len = 256;
        switch (s_rx_buf[2]) {
        case DOS_CMD_TALK:
            break;
        case DOS_CMD_TKSA:
            h = s_rx_buf[3] & 0xf0;
            l = s_rx_buf[3] & 0x0f;
            dos->chan = dos->chans + l;
            dos->nchan = l;
            dos->talking = true;
            dos->pos = 0;
            gptimer_get_raw_count(s_gptimer, &dos->start_time);
            if (dos->chan->name[0] == 0x24) {
                dos_chan_readdir(dos);
            } else {
                dos_chan_read(dos);
            }
            break;
        case DOS_CMD_LISTN:
            dos->addr = s_rx_buf[3];
            break;
        case DOS_CMD_SECND: {
            h = s_rx_buf[3] & 0xf0;
            l = s_rx_buf[3] & 0x0f;
            dos->chan = dos->chans + l;
            dos->nchan = l;
            switch (h) {
            case 0x60: // SECOND
                abort();
                break;
            case 0xE0: // CLOSE
                break;
            case 0xF0: // OPEN
                dos->opening = true;
                dos->pos = 0;
                break;
            }
            break;
        }
        case DOS_CMD_UNLSN:
            if (dos->opening) {
                dos->opening = false;
                dos->listening = false;
                dos->chan->name[dos->pos] = 0;
                ESP_LOGE(DOS_TAG, "opened %s\n", dos->chan->name);
                if (dos->chan->name[0] == 0x51) {
                    dos_shutdown(dos);
                } else if (strncmp(dos->chan->name, "TELNET://", 9) == 0) {
                    dos->chan->fd = socket(AF_INET, SOCK_STREAM, 0);

                    struct sockaddr_in saddr;
                    saddr.sin_family = AF_INET;
                    saddr.sin_addr.s_addr = inet_addr(dos->chan->name + 9);
                    saddr.sin_port = htons(128);

                    if (connect(dos->chan->fd, (struct sockaddr *)&saddr, sizeof(saddr)) != 0) {
                        printf("failed to connect\n");
                    } else {
                        printf("connected to %s:128 successfully\n", dos->chan->name);
                    }
                }
            } else if (dos->listening) {
                abort();
            }
            break;
        case DOS_CMD_CIOUT:
            if (dos->opening) {
                dos->chan->name[dos->pos++] = s_rx_buf[3];
            } else {
                s_tx_buf[1] = DOS_STATUS_NOT_PRESENT;
            }
            break;
        case DOS_CMD_UNTLK:
            if (dos->talking) {
                dos->talking = false;
                log_time = true;
                gptimer_get_raw_count(s_gptimer, &dos->end_time);
            } else {
                abort();
            }
            break;
        case DOS_CMD_ACPTR:
            if (!dos->talking) {
                s_tx_buf[1] = DOS_STATUS_NOT_PRESENT;
                break;
            }
            if (dos->pos < dos->chan->len) {
                s_tx_buf[0] = dos->chan->data[dos->pos];
                dos->pos++;
            } else {
                s_tx_buf[1] = DOS_STATUS_EOF;
            }
            break;
        case DOS_CMD_MACPTR:
            if (!dos->talking) {
                s_tx_buf[0] = 0;
                s_tx_buf[1] = 0;
                s_tx_buf[2] = DOS_STATUS_NOT_PRESENT;
            }
            if (dos->pos < dos->chan->len) {
                uint16_t cnt = len;
                if (dos->pos + len > dos->chan->len)
                    cnt = dos->chan->len - dos->pos;
                memcpy(s_tx_buf, dos->chan->data + dos->pos, cnt);
                dos->pos += cnt;
                s_tx_buf[len] = (uint8_t)cnt;
                s_tx_buf[len + 1] = (uint8_t)(cnt >> 8);
                s_tx_buf[len + 2] = DOS_STATUS_OK;
            } else {
                s_tx_buf[len] = 0;
                s_tx_buf[len + 1] = 0;
                s_tx_buf[len + 2] = DOS_STATUS_EOF;
            }
            break;
        case DOS_CMD_XCHG:
            if (send(dos->chan->fd, &s_rx_buf[3], 1, 0) < 0) {
                ESP_LOGE(DOS_TAG, "failed to send\n");
            }
            recv(dos->chan->fd, s_tx_buf, 1, MSG_DONTWAIT);
            break;
        default:
            s_tx_buf[1] = DOS_STATUS_NOT_PRESENT;
            break;
        }

        if (dos_spi_transfer(dos))
            continue;

        if (log_time) {
            ESP_LOGE(DOS_TAG, "action took %llu us", dos->end_time - dos->start_time);
            log_time = false;
        }
    }
}

void dos_chan_read(dos_t *dos)
{
    int res;

    struct smb2fh *f = smb2_open(dos->smb, dos->chan->name, O_RDONLY);
    assert(f);

    struct smb2_stat_64 st;
    res = smb2_fstat(dos->smb, f, &st);
    assert(res == 0);

    dos->chan->data = realloc(dos->chan->data, st.smb2_size);
    dos->chan->len = st.smb2_size;

    res = smb2_read(dos->smb, f, dos->chan->data, dos->chan->len);
    assert(res >= 0);
    ESP_LOGE(TAG, "successfully read %d bytes", res);

    res = smb2_close(dos->smb, f);
    assert(res == 0);
}

void dos_chan_readdir(dos_t *dos)
{
    struct smb2dir *dir = smb2_opendir(dos->smb, "");
    if (dir == NULL) {
        ESP_LOGE(DOS_TAG, "failed to open dir: %s", smb2_get_error(dos->smb));
    }

    uint8_t *listing_buf = realloc(dos->chan->data, 1024);
    dos->chan->data = listing_buf;
    char    *buf = (char *)listing_buf + 4;
    uint32_t pos = 4;

    buf += 2;
    pos += 2;
    pos += snprintf(buf, 1024 - pos, "\x12\"guest share      \" SMB") + 3;
    buf = (char *)&listing_buf[pos];

    // FIXME: i don't like this
    struct smb2dirent *ent;
    while ((ent = smb2_readdir(dos->smb, dir))) {
        if (!strcmp(ent->name, ".") || !strcmp(ent->name, ".."))
            continue;

        uint16_t sz = ent->st.smb2_size / 256;
        buf[0] = sz;
        buf[1] = sz >> 8;
        buf += 2;
        pos += 2;

        if (sz >= 10000) {
            sz = 0;
        } else if (sz >= 1000) {
            sz = 1;
        } else if (sz >= 100) {
            sz = 2;
        } else if (sz >= 10) {
            sz = 3;
        } else if (sz >= 0) {
            sz = 4;
        }

        for (int i = 0; i < sz; i++) {
            buf[i] = ' ';
        }
        pos += sz;
        buf += sz;

        uint32_t namelen = snprintf(buf, 1024 - pos, "\"%s\"", ent->name);
        for (int i = namelen; i < 17; i += 1) {
            buf[i] = ' ';
        }
        pos += 17;
        buf = (char *)&listing_buf[pos];
        if (ent->st.smb2_type == SMB2_TYPE_FILE) {
            pos += snprintf(buf, 1024 - pos, " PRG") + 3;
            buf = (char *)&listing_buf[pos];
        } else {
            pos += snprintf(buf, 1024 - pos, " DIR") + 3;
            buf = (char *)&listing_buf[pos];
        }
    }
    smb2_closedir(dos->smb, dir);
    dos->chan->len = pos;
}

static void dos_stop()
{
    spi_slave_free(SPI2_HOST);
    gpio_intr_disable(GPIO_DEV_CS);
    gpio_isr_handler_remove(GPIO_DEV_CS);

    xTaskNotifyStateClearIndexed(NULL, DOS_MAILBOX);
    if (xTaskNotifyIndexed(
            s_flash_task,
            FLASH_MAILBOX,
            FLASH_MSG_ACK,
            eSetValueWithOverwrite)
        == pdPASS)
        ESP_LOGE(DOS_TAG, "DOS pass");
    ESP_LOGE(DOS_TAG, "DOS stopped");
    uint32_t msg = ulTaskNotifyTakeIndexed(DOS_MAILBOX, pdTRUE, portMAX_DELAY);
    switch (msg) {
    case DOS_MSG_CONT:
        spi_init();
        ESP_LOGE(DOS_TAG, "DOS continuing");
        break;
    default:
        ESP_LOGE(DOS_TAG, "unexpected msg %u", msg);
        abort();
    }
}

static void dos_shutdown(dos_t *dos)
{
    smb2_disconnect_share(dos->smb);
    smb2_destroy_url(dos->url);
    smb2_destroy_context(dos->smb);
    spi_slave_free(SPI2_HOST);
    ESP_LOGE(DOS_TAG, "shutdown");
}

static bool dos_spi_transfer(dos_t *dos)
{
    spi_slave_queue_trans(SPI2_HOST, &s_xfer, portMAX_DELAY);
    uint32_t msg = ulTaskNotifyTakeIndexed(DOS_MAILBOX, pdTRUE, portMAX_DELAY);
    switch (msg) {
    case DOS_MSG_STOP:
        dos_stop();
        return true;
    case DOS_MSG_SPI:
        if (s_xfer.trans_len % 8 != 0) {
            ESP_LOGE(DOS_TAG, "BAD READ: transfer length was %u", s_xfer.trans_len);
            abort();
        }
        //assert(s_xfer.trans_len % 8 == 0);
        return false;
    default:
        ESP_LOGE(DOS_TAG, "unexpected msg %u", msg);
        abort();
    }
}
