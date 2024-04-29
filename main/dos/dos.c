// SPDX-License-Identifier: GPL-3.0-only
#include <arpa/inet.h>
#include <fcntl.h>
#include <string.h>
#include <sys/socket.h>

#include <driver/gpio.h>
#include <driver/gpio_filter.h>
#include <driver/gptimer.h>
#include <esp_log.h>

#include <smb2/libsmb2.h>
#include <smb2/smb2.h>

#include "defs.h"
#include "dos.h"
#include "sd.h"
#include "spi.h"

// clang-format off
static const char *dos_status_str[] = {
    "OK",                                                        // 0
    NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL,  // 1-10
    NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL,  // 11-20
    NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL,        // 21-29
    "SYNTAX ERROR",                                              // 30
    NULL, NULL, NULL, NULL,                                      // 31-34
    "CONNECTION FAILED",                                         // 35
    "INVALID URL",                                               // 36
    NULL, NULL, NULL, NULL,                                      // 37-40
    NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL,  // 41-50
    NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL,  // 51-60
    NULL,                                                        // 61
    "FILE NOT FOUND",                                            // 62
    "FILE EXISTS",                                               // 63
};
// clang-format on

static gptimer_handle_t s_gptimer = NULL;
static uint32_t         dos_loop(dos_t *);
static void             dos_chan_open(dos_t *);
static void             dos_chan_read(dos_t *);
static void             dos_chan_readdir(dos_t *);
static uint32_t         dos_spi_transfer(dos_t *, spi_slave_chan_t);
static void             dos_handle_command(dos_t *);
static void             dos_set_status(dos_t *, dos_status_t);
static void             dos_cmd_mount(dos_t *);
static void             dos_cmd_unmount(dos_t *);
static void             dos_stop(dos_t *);

dos_t *dos_init()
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
    chans[15].data = malloc(81);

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
    };

    return dos;
}

void dos_exec(dos_t *dos)
{
    while (1) {
        uint32_t msg = ulTaskNotifyTakeIndexed(DOS_MAILBOX, pdTRUE, portMAX_DELAY);
        switch (msg) {
        case DOS_MSG_START:
        case DOS_MSG_RESET:
            break;
        case DOS_MSG_STOP_FLASH:
            xTaskNotifyIndexed(
                s_flash_task,
                FLASH_MAILBOX,
                FLASH_MSG_ACK,
                eSetValueWithOverwrite);
            continue;
        case DOS_MSG_STOP_RESET:
            xTaskNotifyIndexed(
                s_reset_task,
                RESET_MAILBOX,
                RESET_MSG_ACK,
                eSetValueWithOverwrite);
            continue;
        default:
            continue;
        }

        gpio_set_level(GPIO_SD_EN, 0);
        spi_start();

        ESP_LOGE(DOS_TAG, "dos started");
        msg = dos_loop(dos);

        spi_end();
        xTaskNotifyStateClearIndexed(NULL, DOS_MAILBOX);
        switch (msg) {
        case DOS_MSG_STOP_FLASH:
            xTaskNotifyIndexed(
                s_flash_task,
                FLASH_MAILBOX,
                FLASH_MSG_ACK,
                eSetValueWithOverwrite);
            break;
        case DOS_MSG_STOP_RESET:
            xTaskNotifyIndexed(
                s_reset_task,
                RESET_MAILBOX,
                RESET_MSG_ACK,
                eSetValueWithOverwrite);
            break;
        }
        ESP_LOGE(DOS_TAG, "dos stopped");
    }
}

static uint32_t dos_loop(dos_t *dos)
{
    uint8_t  h, l;
    bool     log_time = false, error = false;
    uint32_t msg;

    while (1) {
        error = false;
        if ((msg = dos_spi_transfer(dos, SPI_SLAVE_CHAN_RX)) != DOS_MSG_SPI)
            return msg;

        //ESP_LOGE(TAG, "%x %x %u", (unsigned)s_spibuf[0], (unsigned)s_spibuf[1], s_xfer.trans_len);
        //    ESP_LOGI(TAG, "%x", (unsigned)s_rx_buf[0]);

        uint16_t len = s_spibuf[3];
        if (len == 0)
            len = 256;
        switch (s_spibuf[2]) {
        case DOS_CMD_TALK:
            break;
        case DOS_CMD_TKSA:
            h = s_spibuf[3] & 0xf0;
            l = s_spibuf[3] & 0x0f;
            dos->chan = dos->chans + l;
            dos->nchan = l;
            dos->talking = true;
            dos->pos = 0;
            if (dos->chan->name[0] == 0x24) {
                dos_chan_readdir(dos);
            }
            if (l == DOS_CHANNEL_CMD) {
                ESP_LOGE(DOS_TAG, "error talking");
            }
            break;
        case DOS_CMD_LISTN:
            dos->addr = s_spibuf[3];
            break;
        case DOS_CMD_SECND: {
            h = s_spibuf[3] & 0xf0;
            l = s_spibuf[3] & 0x0f;
            dos->chan = dos->chans + l;
            dos->nchan = l;
            dos->pos = 0;
            switch (h) {
            case 0x60: // SECOND
                ESP_LOGE(DOS_TAG, "SECOND %u", (unsigned)l);
                dos->listening = true;
                if (dos->nchan == DOS_CHANNEL_CMD) {
                    dos->opening = true;
                }
                break;
            case 0xE0: // CLOSE
                if (dos->chan->file != NULL)
                    dos->chan->file->close(dos->chan->file);
                dos->chan->file = NULL;
                ESP_LOGE(DOS_TAG, "closed %u", (unsigned)l);
                break;
            case 0xF0: // OPEN
                dos->opening = true;
                break;
            }
            break;
        }
        case DOS_CMD_UNLSN:
            if (dos->opening) {
                dos->opening = false;
                dos->chan->name[dos->pos] = 0;

                gptimer_get_raw_count(s_gptimer, &dos->start_time);
                dos_chan_open(dos);
                dos->pos = 0;
            } else if (dos->listening) {
                ESP_LOGE(DOS_TAG, "unlistening");
            } else {
                ESP_LOGE(DOS_TAG, "unexpected UNLSN");
            }
            dos->listening = false;
            break;
        case DOS_CMD_CIOUT:
            if (dos->opening) {
                dos->chan->name[dos->pos++] = s_spibuf[3];
            } else if (dos->listening && dos->chan->file != NULL) {
                dos->chan->file->write(dos->chan->file, s_spibuf + 3, 1);
            }
            break;
        case DOS_CMD_UNTLK:
            if (dos->talking) {
                dos->talking = false;
                log_time = true;
                gptimer_get_raw_count(s_gptimer, &dos->end_time);
            } else {
                ESP_LOGE(DOS_TAG, "talking");
                abort();
            }
            break;
        case DOS_CMD_ACPTR:
            if (dos->chan->len == 0) {
                dos_chan_read(dos);
                dos->pos = 0;
            }
            if (!dos->talking) {
                s_spibuf[1] = 0x42;
                error = true;
                break;
            }
            if (dos->pos < dos->chan->len) {
                s_spibuf[0] = dos->chan->data[dos->pos];
                dos->pos++;
                if (dos->pos == dos->chan->len) {
                    dos->chan->len = 0;
                }
            } else {
                s_spibuf[1] = 0x42; // DOS_STATUS_EOF;
                error = true;
            }
            break;
        case DOS_CMD_MACPTR:
            if (dos->chan->len == 0) {
                dos_chan_read(dos);
                dos->pos = 0;
            }
            if (!dos->talking) {
                s_spibuf[0] = 0;
                s_spibuf[1] = 0;
                s_spibuf[2] = DOS_STATUS_NOT_PRESENT;
                error = true;
            }
            if (dos->pos < dos->chan->len) {
                uint16_t cnt = len;
                if (dos->pos + len > dos->chan->len)
                    cnt = dos->chan->len - dos->pos;
                memcpy(s_spibuf, dos->chan->data + dos->pos, cnt);
                dos->pos += cnt;
                if (dos->pos == dos->chan->len) {
                    dos->chan->len = 0;
                }
                s_spibuf[len] = (uint8_t)cnt;
                s_spibuf[len + 1] = (uint8_t)(cnt >> 8);
                s_spibuf[len + 2] = DOS_STATUS_OK;
                error = true;
            } else {
                s_spibuf[len] = 0;
                s_spibuf[len + 1] = 0;
                s_spibuf[len + 2] = DOS_STATUS_EOF;
                error = true;
            }
            break;
        case DOS_CMD_MCIOUT:
            if (dos->chan->file != NULL)
                dos->chan->file->write(dos->chan->file, s_spibuf + 3, len);
            s_spibuf[0] = (uint8_t)len;
            s_spibuf[1] = (uint8_t)(len >> 8);
            s_spibuf[2] = DOS_STATUS_OK;
            error = true;
            break;
        case DOS_CMD_XCHG:
            /*if (send(dos->chan->fd, &s_rx_buf[3], 1, 0) < 0) {
                ESP_LOGE(DOS_TAG, "failed to send\n");
            }
            recv(dos->chan->fd, s_spibuf, 1, MSG_DONTWAIT);*/
            break;
        default:
            s_spibuf[1] = DOS_STATUS_NOT_PRESENT;
            break;
        }

        if (!error) {
            s_spibuf[1] = DOS_STATUS_OK;
        }

        if ((msg = dos_spi_transfer(dos, SPI_SLAVE_CHAN_TX)) != DOS_MSG_SPI)
            return msg;

        if (log_time) {
            ESP_LOGE(DOS_TAG, "action took %llu us", dos->end_time - dos->start_time);
            log_time = false;
        }
    }
}

static void dos_chan_open(dos_t *dos)
{
    if (dos->pos == 0)
        return;
    ESP_LOGE(DOS_TAG, "opening %s", dos->chan->name);

    if (dos->nchan == DOS_CHANNEL_CMD) {
        dos_handle_command(dos);
    } else {
        bool    overwrite = false;
        uint8_t mode = DOS_OPEN_READ;
        char   *modestr;
        char   *namestr = dos->chan->name;
        if (dos->chan->name[0] == '$') {
            dos_chan_readdir(dos);
            return;
        }

        if (memcmp(dos->chan->name, "@:", 2) == 0) {
            overwrite = true;
            namestr += 2;
        }

        if (dos->nchan == DOS_CHANNEL_SAVE) {
            mode = DOS_OPEN_WRITE;
        }

        if ((modestr = strchr(namestr, ',')) != NULL) {
            if (dos->pos - (modestr - namestr) != 4 || modestr[2] != ',') {
                dos_set_status(dos, DOS_ERR(SYNTAX_ERR));
            } else {
                // Null-terminate path component of name string
                *modestr = 0;
                switch (modestr[3]) {
                case 'R':
                    // File defaults to reading
                    break;
                case 'W':
                    mode = DOS_OPEN_WRITE;
                    break;
                case 'A':
                    mode = DOS_OPEN_APPEND;
                    break;
                default:
                    dos_set_status(dos, DOS_ERR(SYNTAX_ERR));
                }
            }
        }

        if (dos->fs == NULL) {
            dos_set_status(dos, DOS_ERR(FILE_NOT_FOUND));
        } else {
            dos_set_status(
                dos,
                dos->fs->open(dos->fs, namestr, mode, overwrite, &dos->chan->file));
        }
#if 0
        if (strncmp(dos->chan->name, "TELNET://", 9) == 0) {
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
#endif
    }
}

static void dos_chan_read(dos_t *dos)
{
    // might be listing directory
    if (dos->chan->file == NULL)
        return;
    dos->pos = 0;
    dos->chan->file->read(dos->chan->file, dos->chan);
}

void dos_chan_readdir(dos_t *dos)
{
    dir_t       *dir = NULL;
    dos_status_t status = dos->fs->opendir(dos->fs, "", &dir);
    if (dir == NULL) {
        ESP_LOGE(DOS_TAG, "failed to open dir");
        dos_set_status(dos, status);
        return;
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
    dirent_t *ent;
    while ((ent = dir->next(dir))) {
        if (!strcmp(ent->name, ".") || !strcmp(ent->name, ".."))
            continue;

        uint16_t sz = ent->sz / 256;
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
        if (ent->type == DOS_DIRENT_FILE) {
            pos += snprintf(buf, 1024 - pos, " PRG") + 3;
            buf = (char *)&listing_buf[pos];
        } else {
            pos += snprintf(buf, 1024 - pos, " DIR") + 3;
            buf = (char *)&listing_buf[pos];
        }
    }
    dir->close(dir);
    dos->chan->len = pos;
    dos_set_status(dos, DOS_OK);
}

static void dos_stop(dos_t *dos)
{
    for (int i = 0; i < 15; i++) {
        file_t *file = dos->chans[i].file;
        if (file != NULL)
            file->close(file);
    }
    dos_cmd_unmount(dos);
}

static uint32_t dos_spi_transfer(dos_t *dos, spi_slave_chan_t chan)
{
    spi_slave_hd_queue_trans(SPI2_HOST, chan, &s_xfer, portMAX_DELAY);
    uint32_t msg = ulTaskNotifyTakeIndexed(DOS_MAILBOX, pdTRUE, portMAX_DELAY);
    if (msg == DOS_MSG_SPI) {
        spi_slave_hd_data_t *xfer;
        spi_slave_hd_get_trans_res(SPI2_HOST, chan, &xfer, portMAX_DELAY);
    }
    return msg;
}

static void dos_handle_command(dos_t *dos)
{
    if (strncmp(dos->chan->name, "X-M:", 4) == 0) {
        ESP_LOGE(DOS_TAG, "mount %s", dos->chan->name);
        dos_cmd_mount(dos);
    } else if (strncmp(dos->chan->name, "X-U", 3) == 0) {
        ESP_LOGE(DOS_TAG, "unmount");
        dos_cmd_unmount(dos);
    } else if (strncmp(dos->chan->name, "X-WC:", 5) == 0) {
        ESP_LOGE(DOS_TAG, "wc %s", dos->chan->name);
    } else if (strncmp(dos->chan->name, "X-WD", 4) == 0) {
        ESP_LOGE(DOS_TAG, "wd");
    } else {
        dos_set_status(dos, DOS_ERR(SYNTAX_ERR));
        return;
    }
}

static void dos_set_status(dos_t *dos, dos_status_t status)
{
    ESP_LOGE(DOS_TAG, "set status %u", (unsigned)status.code);
    int len = snprintf((char *)dos->chans[15].data, 81, "%02u,%s,%02u,%02u\x0D",
        (unsigned)status.code,
        dos_status_str[status.code],
        (unsigned)status.extra1,
        (unsigned)status.extra2);
    dos->chans[15].len = (uint64_t)len;
}

static void dos_cmd_mount(dos_t *dos)
{
    dos_status_t status = DOS_ERR(SYNTAX_ERR);
    if (strncasecmp(dos->chan->name + 4, "SMB://", 6) == 0) {
        status = smb_fs_mount(dos->chan->name + 4, &dos->fs);
    }
#if FW_CALYPSO == 1
    if (strncasecmp(dos->chan->name + 4, "SD://", 5) == 0) {
        status = DOS_OK;
    }
#endif
    dos_set_status(dos, status);
}

static void dos_cmd_unmount(dos_t *dos)
{
    if (dos->fs == NULL) {
        dos_set_status(dos, DOS_OK);
        return;
    }
    dos->fs->unmount(dos->fs);
    dos_set_status(dos, DOS_OK);
}
