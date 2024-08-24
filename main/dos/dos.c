// SPDX-License-Identifier: GPL-3.0-only
#include <arpa/inet.h>
#include <fcntl.h>
#include <string.h>
#include <sys/socket.h>

#include <driver/gpio.h>
#include <driver/gpio_filter.h>
#include <driver/gptimer.h>
#include <esp_log.h>
#include <ff.h>

#include "defs.h"
#include "device.h"
#include "dos.h"
#include "sd.h"
#include "spi.h"

static void         dos_chan_open(dos_t *);
static void         dos_chan_close(dos_t *dos);
static void         dos_chan_read(dos_t *);
static void         dos_chan_free(dos_t *);
static dos_status_t dos_listing_open(dos_t *, file_t **);
static dos_status_t dos_listing_close(file_t *);
static dos_status_t dos_listing_read(file_t *, channel_t *);
static dirent_t    *dos_cwd_dir_next(dir_t *);
static void         dos_cwd_dir_close(dir_t *);
static void         dos_handle_command(dos_t *);
static char        *dos_resolve_path(dos_t *dos, char *path);
static void         dos_set_status(dos_t *, dos_status_t);
static void         dos_cmd_mount(dos_t *);
static void         dos_cmd_unmount(dos_t *);
static void         dos_cmd_cd(dos_t *);
static void         dos_cmd_md(dos_t *);
static void         dos_cmd_rd(dos_t *);
static void         dos_stop(dos_t *);

void dos_iface_start(struct device_iface *i);
void dos_iface_cmd(struct device_iface *i, uint8_t cmd, uint8_t *data);
void dos_iface_stop(struct device_iface *i);

// clang-format off
static const char *STATUS[] = {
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
    NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL,  // 64-73
    "DRIVE NOT READY",                                           // 74
};
// clang-format on

#if CONFIG_X_LOG_ENABLE
static const char *DOS_CMD_NAMES[] = {
    "TALK", "TKSA", "UNTLK", "LISTN", "SECND", "UNLSN", "CIOUT", "ACPTR",
    "MCIOUT", "MACPTR"
};
#endif

extern const uint8_t net_bin_start[] asm("_binary_net_bin_start");
extern const uint8_t net_bin_end[] asm("_binary_net_bin_end");
extern const uint8_t cfg_prg_start[] asm("_binary_cfg_prg_start");
extern const uint8_t cfg_prg_end[] asm("_binary_cfg_prg_end");

struct device_iface *dos_init()
{
    dos_t           *dos;
    channel_t       *chans;
    gptimer_config_t timer_config;

    chans = calloc(16, sizeof(channel_t));
    for (int i = 0; i < 16; i++) {
        chans[i].name = malloc(256);
    }
    chans[15].buf = malloc(81);

    dos = malloc(sizeof(dos_t));
    // clang-format off
    *dos = (dos_t) {
        .i = {
            .start = dos_iface_start,
            .cmd = dos_iface_cmd,
            .stop = dos_iface_stop,
            .cmd_start = DOS_CMD_START,
            .cmd_end = DOS_CMD_END
        },
        .talking = false,
        .listening = false,
        .opening = false,

        .addr = 0,

        .chans = chans,
        .chan = chans,
        .nchan = 0,

        .start_time = 0,
        .end_time = 0,

        .listing = {
            .file = {
                .read = dos_listing_read,
                .close = dos_listing_close,
                .write = NULL,
            }
        },
        .cwd_dir = {
            .dir = {
                .next = dos_cwd_dir_next,
                .close = dos_cwd_dir_close
            },
            .done = false,
            .dirent = {
                .name = dos->cwd,
                .type = DOS_DIRENT_DIR,
                .sz = 0,
            }
        }
    };
    // clang-format on

    timer_config = (gptimer_config_t) {
        .clk_src = GPTIMER_CLK_SRC_DEFAULT,
        .direction = GPTIMER_COUNT_UP,
        .resolution_hz = 1 * 1000 * 1000
    };
    gptimer_new_timer(&timer_config, &dos->timer);
    gptimer_enable(dos->timer);
    gptimer_start(dos->timer);

    return (struct device_iface *)dos;
}

void dos_iface_start(struct device_iface *i)
{
    dos_t *dos = (dos_t *)i;
    gpio_set_level(CONFIG_X_GPIO_SD_EN, 0);
    sd_fs_mount(&dos->fs);

    strcpy(dos->cwd, "/");
    dos->cwd_len = 1;
    dos->listing.done = true;

    LOG_IF(dos1, "started");
}

void dos_iface_stop(struct device_iface *i)
{
    dos_t *dos = (dos_t *)i;

    dos_stop(dos);
    LOG_IF(dos1, "stopped");
}

void dos_iface_cmd(struct device_iface *i, uint8_t cmd, uint8_t *data)
{
    dos_t   *dos = (dos_t *)i;
    uint8_t  h, l;
    bool     log_time = false, error = false;
    uint16_t len, cnt;
    uint16_t outlen = 0, outpos = 0, left = 0;

    len = data[3];
    if (len == 0)
        len = 256;

    LOG_IF(dos0, "%s $%02x",
        (data[2] > 9) ? "UNKNOWN" : DOS_CMD_NAMES[data[2]],
        data[3]);

    switch (data[2]) {
    case DOS_CMD_TALK:
        break;
    case DOS_CMD_TKSA:
        h = data[3] & 0xf0;
        l = data[3] & 0x0f;
        dos->chan = dos->chans + l;
        dos->nchan = l;
        dos->talking = true;
        break;
    case DOS_CMD_LISTN:
        dos->addr = data[3];
        break;
    case DOS_CMD_SECND: {
        h = data[3] & 0xf0;
        l = data[3] & 0x0f;
        dos->chan = dos->chans + l;
        dos->nchan = l;
        dos->listening = true;
        switch (h) {
        case 0x60: // SECOND
            if (dos->nchan == DOS_CHANNEL_CMD) {
                dos->opening = true;
            }
            break;
        case 0xE0: // CLOSE
            dos_chan_close(dos);
            break;
        case 0xF0: // OPEN
            dos->opening = true;
            dos->chan->pos = 0;
            dos->chan->bufpos = 0;
            break;
        }
        break;
    }
    case DOS_CMD_UNLSN:
        if (dos->listening) {
            if (dos->opening) {
                dos->opening = false;
                dos->chan->name[dos->chan->pos] = 0;

                gptimer_get_raw_count(dos->timer, &dos->start_time);
                dos_chan_open(dos);
                dos->chan->pos = 0;
            }
            dos->listening = false;
        }
        break;
    case DOS_CMD_CIOUT:
        if (dos->listening) {
            if (dos->opening) {
                if (dos->chan->pos < 255)
                    dos->chan->name[dos->chan->pos++] = data[3];
            } else if (dos->chan->file != NULL) {
                dos_set_status(dos, dos->chan->file->write(dos->chan->file, data + 3, 1));
            }
        }
        break;
    case DOS_CMD_UNTLK:
        if (dos->talking) {
            dos->talking = false;
            log_time = true;
            gptimer_get_raw_count(dos->timer, &dos->end_time);
        }
        break;
    case DOS_CMD_ACPTR:
        if (dos->talking) {
            if (dos->nchan == 15) {
                data[0] = dos->chan->buf[dos->chan->bufpos];
                dos->chan->bufpos++;

                // BASIC complains about "OUT OF DATA" when it reads '\r'
                // and EOI is set while doing INPUT#. I have no idea why.
                // Having one character ('\0') available past the '\r' before
                // setting EOI fixes the issue (??????).
                if (dos->chan->bufpos > dos->chan->buflen) {
                    dos_set_status(dos, DOS_OK);
                    data[1] = 0x40;
                    error = true;
                }
            } else if (dos->chan->mode & DOS_OPEN_READ
                && (dos->chan->file != NULL
                    || !dos->listing.done
                    || dos->chan->mode & DOS_OPEN_RAM
                    || dos->chan->mode & DOS_OPEN_FW)) {
                //  End of buffer, so read more data
                if (dos->chan->bufpos == dos->chan->buflen)
                    dos_chan_read(dos);

                data[0] = dos->chan->buf[dos->chan->bufpos];
                dos->chan->bufpos++;
                dos->chan->pos++;

                // End of file, set EOI and close file
                if (dos->chan->pos == dos->chan->len && dos->listing.done) {
                    dos_chan_close(dos);
                    data[1] = 0x40;
                    error = true;
                }
            } else {
                data[1] = 0x42;
                error = true;
                break;
            }
        } else {
            data[1] = 0x42;
            error = true;
            break;
        }
        break;
    case DOS_CMD_MACPTR:
        if (dos->talking && dos->chan->mode & DOS_OPEN_READ) {
            if (dos->chan->file == NULL && dos->nchan != 15) {
                data[len] = 0;
                data[len + 1] = 0;
                data[len + 2] = 0x42;
            }

            outlen = 0;
            outpos = 0;
            left = len;
            while (left != 0) {
                // End of buffer, so read more data
                if (dos->chan->bufpos == dos->chan->buflen && dos->nchan != 15)
                    dos_chan_read(dos);

                cnt = left;
                if (dos->chan->bufpos + left > dos->chan->buflen)
                    cnt = dos->chan->buflen - dos->chan->bufpos;

                if (dos->nchan == 15) {
                    // FIXME
                    abort();
                    if (dos->chan->bufpos >= dos->chan->buflen)
                        dos_set_status(dos, DOS_OK);

                    memcpy(data + outpos, dos->chan->buf + dos->chan->bufpos, cnt);
                } else {
                    memcpy(data + outpos, dos->chan->buf + dos->chan->bufpos, cnt);
                }

                dos->chan->bufpos += cnt;
                dos->chan->pos += cnt;
                outpos += cnt;
                outlen += cnt;
                left -= cnt;

                if (dos->chan->pos == dos->chan->len)
                    break;
            }
            data[len] = (uint8_t)outlen;
            data[len + 1] = (uint8_t)(outlen >> 8);

            if (dos->chan->pos == dos->chan->len) {
                // End of file, set EOI and close file
                dos_chan_close(dos);
                data[len + 2] = DOS_STATUS_EOF;
            } else {
                data[len + 2] = DOS_STATUS_OK;
            }
            error = true;
        } else {
            data[len] = 0;
            data[len + 1] = 0;
            data[len + 2] = 0x42;
        }
        break;
    case DOS_CMD_MCIOUT:
        if (dos->chan->file != NULL)
            dos_set_status(dos, dos->chan->file->write(dos->chan->file, data + 4, len));
        data[0] = (uint8_t)len;
        data[1] = (uint8_t)(len >> 8);
        data[2] = DOS_STATUS_OK;
        error = true;
        break;
    default:
        data[1] = DOS_STATUS_NOT_PRESENT;
        break;
    }

    if (!error) {
        data[1] = DOS_STATUS_OK;
    } else {
        LOG_IF(dos0, "-> $%02x", data[1]);
    }

    if (log_time) {
        LOG_IF(dos1, "action took %llu us", dos->end_time - dos->start_time);
        log_time = false;
    }
}

static void dos_chan_open(dos_t *dos)
{
    bool         overwrite = false;
    uint8_t      mode = DOS_OPEN_READ;
    char        *modestr;
    char        *name = dos->chan->name;
    size_t       name_len = dos->chan->pos;
    dos_status_t status;

    LOG_IF(dos1, "open \"%s\", %u", dos->chan->name, (unsigned)dos->nchan);

    if (name_len == 0)
        return;

    if (dos->nchan == DOS_CHANNEL_CMD) {
        dos_handle_command(dos);
    } else {
        if (name_len > 0 && dos->chan->name[0] == '$') {
            status = dos_listing_open(dos, &dos->chan->file);
            dos_set_status(dos, status);
            if (status.code == D_OK)
                dos->chan->mode = DOS_OPEN_READ;
            return;
        }

        if (name_len > 1 && memcmp(dos->chan->name, "@:", 2) == 0) {
            overwrite = true;
            name += 2;
            name_len -= 2;
        }

        modestr = strchr(name, ',');
        if (modestr != NULL)
            *modestr = 0;

        if (dos_resolve_path(dos, name) == NULL) {
            dos_set_status(dos, DOS_ERR(FILE_NOT_FOUND));
            return;
        }

        if (dos->nchan == DOS_CHANNEL_SAVE) {
            mode = DOS_OPEN_WRITE;
        }

        if (modestr != NULL) {
            *modestr = ',';
            if (strlen(modestr) != 4 || modestr[2] != ',') {
                dos_set_status(dos, DOS_ERR(SYNTAX_ERR));
            } else {
                switch (modestr[3]) {
                case 'R':
                    // File defaults to reading
                    break;
                case 'W':
                    mode = DOS_OPEN_WRITE;
                    break;
                case 'A':
                    mode = DOS_OPEN_APPEND | DOS_OPEN_WRITE;
                    break;
                case 'M':
                    mode = DOS_OPEN_READ | DOS_OPEN_WRITE;
                    break;
                default:
                    dos_set_status(dos, DOS_ERR(SYNTAX_ERR));
                }
            }
        }

        if (dos->fs == NULL) {
            dos_set_status(dos, DOS_ERR(FILE_NOT_FOUND));
        } else {
            if (g_autoboot_prg != NULL && strcmp(dos->pathbuf, "/AUTOBOOT.X16") == 0) {
                dos->chan->buf = g_autoboot_prg;
                dos->chan->buflen = g_autoboot_size;
                dos->chan->len = g_autoboot_size;
                dos->chan->mode = DOS_OPEN_READ | DOS_OPEN_RAM;

                g_autoboot_prg = NULL;
                dos_set_status(dos, DOS_OK);
            } else if (strcasecmp(dos->pathbuf, "/CFG.PRG") == 0) {
                dos->chan->buf = (uint8_t *)cfg_prg_start;
                dos->chan->buflen = cfg_prg_end - cfg_prg_start;
                dos->chan->len = cfg_prg_end - cfg_prg_start;
                dos->chan->mode = DOS_OPEN_READ | DOS_OPEN_FW;
                dos_set_status(dos, DOS_OK);
            } else if (strcasecmp(dos->pathbuf, "/NET.BIN") == 0) {
                dos->chan->buf = (uint8_t *)net_bin_start;
                dos->chan->buflen = net_bin_end - net_bin_start;
                dos->chan->len = net_bin_end - net_bin_start;
                dos->chan->mode = DOS_OPEN_READ | DOS_OPEN_FW;
                dos_set_status(dos, DOS_OK);
            } else {
                dos_status_t status = dos->fs->open(dos->fs, dos->pathbuf, mode, overwrite, &dos->chan->file, &dos->chan->len);
                if (status.code == D_OK)
                    dos->chan->mode = mode;
                dos_set_status(dos, status);
            }
        }
    }
}

static void dos_chan_close(dos_t *dos)
{
    if (dos->chan->file != NULL) {
        dos->chan->file->close(dos->chan->file);
        dos->chan->file = NULL;
        dos->chan->name[0] = 0;
    }
    dos_chan_free(dos);
    dos->chan->mode = 0;
}

static void dos_chan_read(dos_t *dos)
{
    // might be listing directory
    if (dos->chan->file == NULL)
        return;
    dos->chan->bufpos = 0;
    dos->chan->file->read(dos->chan->file, dos->chan);
}

static void dos_chan_free(dos_t *dos)
{
    LOG_IF(dos0, "free channel %u", (unsigned)dos->nchan);
    if (dos->nchan == 15)
        return;

    if (!(dos->chan->mode & DOS_OPEN_FW))
        free((void *)dos->chan->buf);
    dos->chan->buf = 0;
    dos->chan->buflen = 0;
}

static dos_status_t dos_listing_open(dos_t *dos, file_t **file)
{
    dir_t       *dir = NULL;
    dos_status_t status;
    char        *buf = calloc(1, 36), *fil;
    uint8_t      kind = LISTING_REG;
    uint8_t      filter = FILTER_ANY;

    if (dos->chan->pos >= 3) {
        if (dos->chan->name[1] == '=') {
            switch (dos->chan->name[2]) {
            case 'T':
                kind = LISTING_TIME;
                break;
            case 'L':
                kind = LISTING_LONG;
                break;
            case 'C':
                kind = LISTING_CWD;
                break;
            default:
                break;
            }
        }
    }
    if ((fil = strchr(dos->chan->name, ':')) != NULL) {
        fil++;
        if (strncmp(fil, "*=P", 3) == 0) {
            filter = FILTER_PRG;
        } else if (strncmp(fil, "*=D", 3) == 0) {
            filter = FILTER_DIR;
        }
    }
    dos->listing.filter = filter;
    dos->listing.kind = kind;
    dos->listing.done = false;

    if (kind == LISTING_CWD) {
        status = DOS_OK;
        dir = (dir_t *)&dos->cwd_dir;
    } else {
        status = dos->fs->opendir(dos->fs, dos->cwd, &dir);
    }
    if (dir == NULL || buf == NULL) {
        ESP_LOGE(DOS_TAG, "failed to open dir");
        return status;
    }

    // 2 byte load address
    // 2 byte link pointer
    // 2 byte line number
    // 1 byte null terminator
    buf[0] = 0x01;
    buf[1] = 0x08;
    buf[2] = 0x01;
    buf[3] = 0x01;
    dos->chan->bufpos = 0;
    dos->chan->buflen = 7 + snprintf(buf + 6, 30, "\x12\"%-16s\" %s", dos->fs->name(dos->fs), dos->fs->type(dos->fs));
    dos->chan->pos = 0;
    dos->chan->len = dos->chan->buflen;
    dos->chan->buf = (uint8_t *)buf;

    dos->listing.dir = dir;
    *file = (file_t *)&dos->listing;

    return DOS_OK;
}

static dos_status_t dos_listing_read(file_t *file, channel_t *chan)
{
    listing_file_t *listing = (listing_file_t *)file;
    struct tm      *time;
    dirent_t       *ent;
    uint32_t        nclst;
    uint16_t        sz;
    size_t          off = 0, left = 32, len = 32, name_len;
    FATFS          *fatfs;
    char           *buf = (char *)chan->buf;
    char           *unit = "";
    int             res, ws = 0;

    while (true) {
        ent = listing->dir->next(listing->dir);
        if (ent == NULL) {
            if (!listing->done) {
                f_getfree("", &nclst, &fatfs);
                sz = (uint16_t)(((uint64_t)nclst * (uint64_t)fatfs->csize * (uint64_t)fatfs->ssize)
                    / (1024 * 1024 * 1024));
                buf[0] = 1;
                buf[1] = 1;
                buf[2] = sz;
                buf[3] = sz >> 8;
                memcpy(buf + 4, "GB FREE", 8);
                buf[12] = 0;
                buf[13] = 0;
                chan->buflen = 14;
                chan->len += 14;
                listing->done = true;
            }
            return DOS_OK;
        }

        if ((listing->filter == FILTER_PRG && ent->type != DOS_DIRENT_FILE)
            || (listing->filter == FILTER_DIR && ent->type != DOS_DIRENT_DIR)) {
            continue;
        } else {
            break;
        }
    }

    buf[0] = 1;
    buf[1] = 1;

    off += 4;
    left -= 4;

    if (listing->kind == LISTING_LONG) {
        if (ent->sz >= 1024 * 1024) {
            unit = "MB";
            sz = ent->sz / (1024 * 1024);
        } else if (ent->sz >= 1024) {
            unit = "KB";
            sz = ent->sz / 1024;
        } else {
            unit = "B";
            sz = ent->sz;
            ws = 1;
        }

        if (sz >= 10 && sz < 100) {
            ws += 1;
        } else if (sz < 10) {
            ws += 2;
        }

        buf[2] = sz;
        buf[3] = sz >> 8;
    } else {
        sz = ent->sz / 256 + ((ent->sz % 256 == 0) ? 0 : 1);
        buf[2] = sz;
        buf[3] = sz >> 8;

        if (sz >= 1000) {
            ws = 0;
        } else if (sz >= 100) {
            ws = 1;
        } else if (sz >= 10) {
            ws = 2;
        } else {
            ws = 3;
        }

        for (int i = 0; i < ws; i++) {
            buf[off + i] = ' ';
        }

        off += ws;
        left -= ws;
    }

    name_len = strlen(ent->name);
    time = gmtime(&ent->mtime.tv_sec);
line:
    switch (listing->kind) {
    case LISTING_REG:
    case LISTING_CWD:
        res = snprintf(buf + off, left, "\"%s\"%-*s%s", ent->name,
            (name_len >= 16) ? 1 : (17 - name_len), " ",
            (ent->type == DOS_DIRENT_FILE) ? "PRG" : "DIR");
        break;
    case LISTING_TIME:
        res = snprintf(buf + off, left, "\"%s\"%-*s%s  %04d-%02d-%02d %02d:%02d:%02d", ent->name,
            (name_len >= 16) ? 1 : (17 - name_len), " ",
            (ent->type == DOS_DIRENT_FILE) ? "PRG" : "DIR",
            1900 + time->tm_year, 1 + time->tm_mon, time->tm_mday,
            time->tm_hour, time->tm_min, time->tm_sec);
        break;
    case LISTING_LONG:
        res = snprintf(buf + off, left, "%-*s \"%s\"%-*s%s  %04d-%02d-%02d %02d:%02d:%02d %02X %08llX",
            ws + strlen(unit), unit,
            ent->name, (name_len >= 16) ? 1 : (17 - name_len), " ",
            (ent->type == DOS_DIRENT_FILE) ? "PRG" : "DIR",
            1900 + time->tm_year, 1 + time->tm_mon, time->tm_mday,
            time->tm_hour, time->tm_min, time->tm_sec,
            (ent->type == DOS_DIRENT_FILE) ? 0 : 0x10,
            ent->sz);
        break;
    default:
        res = 0;
        break;
    }

    if (res >= left) {
        len += (res + 1 - left);
        left += (res + 1 - left);
        buf = realloc(buf, len);
        if (buf == 0) {
            chan->len = 0;
            return DOS_OK;
        }
        goto line;
    }
    left -= res + 1;

    chan->len += len - left;
    chan->buflen = len - left;
    chan->buf = (uint8_t *)buf;
    return DOS_OK;
}

static dos_status_t dos_listing_close(file_t *file)
{
    listing_file_t *listing = (listing_file_t *)file;

    if (listing->dir != NULL)
        listing->dir->close(listing->dir);
    return DOS_OK;
}

static dirent_t *dos_cwd_dir_next(dir_t *dir)
{
    cwd_dir_t *cwd_dir = (cwd_dir_t *)dir;
    if (cwd_dir->done) {
        return NULL;
    } else {
        cwd_dir->done = true;
        return &cwd_dir->dirent;
    }
}

void dos_cwd_dir_close(dir_t *dir)
{
    cwd_dir_t *cwd_dir = (cwd_dir_t *)dir;
    cwd_dir->done = false;
}

static void dos_stop(dos_t *dos)
{
    for (int i = 0; i < 16; i++) {
        dos->chan = &dos->chans[i];
        file_t *file = dos->chan->file;
        if (file != NULL)
            file->close(file);
        if (i != 15) {
            free(dos->chans[i].buf);
            dos->chan->buf = NULL;
            dos->chan->buflen = 0;
            dos->chan->bufpos = 0;
            dos->chan->len = 0;
            dos->chan->pos = 0;
            dos->chan->file = NULL;
        }
    }
    dos_cmd_unmount(dos);
}

static void dos_handle_command(dos_t *dos)
{

    if (strncmp(dos->chan->name, "X-M:", 4) == 0) {
        dos_cmd_mount(dos);
    } else if (strncmp(dos->chan->name, "X-U", 3) == 0) {
        dos_cmd_unmount(dos);
    } else if (dos->chan->name[0] == 'S' || dos->chan->name[0] == 's') {
        LOG_IF(dos1, "delete \"%s\"", dos->chan->name + 1);

        dos_resolve_path(dos, dos->chan->name + 1);
        dos_set_status(dos, dos->fs->delete (dos->fs, dos->pathbuf));
    } else if (strncmp(dos->chan->name, "CD", 2) == 0) {
        dos_cmd_cd(dos);
    } else if (strncmp(dos->chan->name, "MD", 2) == 0) {
        dos_cmd_md(dos);
    } else if (strncmp(dos->chan->name, "RD", 2) == 0) {
        dos_cmd_rd(dos);
    } else {
        LOG(dos, "unknown command: \"%s\"", dos->chan->name);
        dos_set_status(dos, DOS_ERR(SYNTAX_ERR));
        return;
    }
}

static void dos_set_status(dos_t *dos, dos_status_t status)
{
    int len = snprintf((char *)dos->chans[15].buf, 81, "%02u,%s,%02u,%02u\x0D",
        (unsigned)status.code,
        STATUS[status.code],
        (unsigned)status.extra1,
        (unsigned)status.extra2);
    dos->chans[15].buflen = (uint32_t)len;
    dos->chans[15].bufpos = 0;
    LOG_IF(dos1, "set status %u", (unsigned)status.code);
}

static void dos_cmd_cd(dos_t *dos)
{
    size_t       len;
    dirent_t     dent;
    dos_status_t res;

    LOG_IF(dos1, "cd \"%s\"", dos->chan->name + 2);

    dos_resolve_path(dos, dos->chan->name + 2);
    res = dos->fs->stat(dos->fs, dos->pathbuf, &dent);
    if (res.code != D_OK) {
        dos_set_status(dos, res);
        return;
    }

    if (dent.type != DOS_DIRENT_DIR) {
        dos_set_status(dos, DOS_ERR(FILE_NOT_FOUND));
    }

    len = strlen(dos->pathbuf);
    // Add trailing / if one can fit
    if (len <= sizeof(dos->pathbuf) - 2) {
        dos->pathbuf[len] = '/';
        dos->pathbuf[len + 1] = 0;
    }
    strcpy(dos->cwd, dos->pathbuf);
    dos->cwd_len = strlen(dos->cwd);
    dos_set_status(dos, DOS_OK);
}

static void dos_cmd_md(dos_t *dos)
{
    dirent_t     dent;
    dos_status_t res;

    LOG_IF(dos1, "md \"%s\"", dos->chan->name + 2);

    dos_resolve_path(dos, dos->chan->name + 2);
    res = dos->fs->stat(dos->fs, dos->pathbuf, &dent);
    if (res.code == D_OK) {
        dos_set_status(dos, DOS_ERR(FILE_EXISTS));
        return;
    }

    res = dos->fs->mkdir(dos->fs, dos->pathbuf);
    dos_set_status(dos, res);
}

static void dos_cmd_rd(dos_t *dos)
{
    dos_status_t res;

    LOG_IF(dos1, "rd \"%s\"", dos->chan->name + 2);

    dos_resolve_path(dos, dos->chan->name + 2);

    res = dos->fs->rmdir(dos->fs, dos->pathbuf);
    dos_set_status(dos, res);
}

static void dos_cmd_mount(dos_t *dos)
{
    dos_status_t status = DOS_ERR(SYNTAX_ERR);
#if CONFIG_X_SMB_ENABLE
    if (strncasecmp(dos->chan->name + 4, "SMB://", 6) == 0) {
        status = smb_fs_mount(dos->chan->name + 4, &dos->fs);
    }
#endif
    LOG_IF(dos1, "mount \"%s\"", dos->chan->name + 4);
    dos_set_status(dos, status);
}

static void dos_cmd_unmount(dos_t *dos)
{
    if (dos->fs == NULL) {
        dos_set_status(dos, DOS_OK);
        return;
    }
    LOG_IF(dos1, "unmount");
    dos->fs->unmount(dos->fs);
    dos_set_status(dos, DOS_OK);
}

dos_status_t dos_from_errno(int errn)
{
    switch (errn) {
    case ENOENT:
    case ENOTDIR:
        return DOS_ERR(FILE_NOT_FOUND);
    case ENAMETOOLONG:
        return DOS_ERR(SYNTAX_ERR);
    case EEXIST:
    case ENOTEMPTY:
    // rmdir erroneously returns EACCES when
    // the directory is not empty
    case EACCES:
        return DOS_ERR(FILE_EXISTS);
    default:
        LOG(dos1, "not ready: %d", errn);
        return DOS_ERR(NOT_READY);
    }
}

// Parse & resolve a path, putting the result in dos->pathbuf
//
// Path parsing is very lenient, so there are numerous paths
// that will resolve to the same place
// Examples:
// From Directory       Path                   Resolves To
//                      //foo/bar/:abcdefg     /foo/bar/abcdefg
//                      //foo/bar/:abc*        /foo/bar/abcdefg
// /foo                 /bar/:abcdefg          /foo/bar/abcdefg
// /foo                 /bar/:abc*             /foo/bar/abcdefg
//                      /foo/bar/abc*          /foo/bar/abcdefg
//                      /foo/bar/abcdefg       /foo/bar/abcdefg
// /foo                 ./bar/abc*             /foo/bar/abcdefg
// /foo                 ./bar/abcdefg          /foo/bar/abcdefg
// /foo                 bar/abcdefg            /foo/bar/abcdefg
// /foo                 bar/abc*               /foo/bar/abcdefg
// /foo/baz             ../bar/abcdefg         /foo/bar/abcdefg
// /foo/baz             ../bar/abc*            /foo/bar/abcdefg
static char *dos_resolve_path(dos_t *dos, char *path)
{
    char  *in;
    char  *out = dos->pathbuf;
    size_t out_len = 0;
    size_t left = sizeof(dos->pathbuf) - 1;
    // path format: [[/relative prefix | //absolute prefix]:]<name>[*]
    char     *prefix = path;
    size_t    prefix_len;
    char     *name;
    size_t    name_len;
    dir_t    *dir;
    dirent_t *dent;

    LOG_IF(dos1, "dos_resolve_path in: %s", path);

    // If no FS is mounted, the path definitely cannot be resolved
    if (dos->fs == NULL)
        return NULL;

    // 1. Handle the section before :
    if ((name = strchr(path, ':')) != NULL) {
        do {
            // `path` contains a path before :
            *name = 0;
            // Set `name` to next character after :
            name++;
            prefix_len = strlen(prefix);

            // Path starts with :
            if (prefix_len == 0)
                break;

            // Must start & end with /
            if (prefix[0] != '/' || prefix[prefix_len - 1] != '/')
                return NULL;

            // Prefix too long?
            if (prefix_len > left)
                return NULL;

            // Copy path starting at character after /
            //     For absolute paths, this character is /
            //     For relative paths, this character is not /
            memcpy(out, prefix + 1, prefix_len - 1);
            out += prefix_len - 1;
            out_len += prefix_len - 1;
            left -= prefix_len - 1;

            // `out` is guranteed to look like
            // /path/to/something/
            // or
            // path/to/something/
        } while (0);
    } else {
        name = path;
    }

    // 2. Handle the section after :
    name_len = strlen(name);

    // `name` must not be blank, exceed the output buffer size, or end with /
    if (name_len == 0 || name_len > left)
        return NULL;

    // Remove trailing / from file name
    if (name[name_len - 1] == '/')
        name_len--;

    // `name` will either be appended to an empty
    // `out`, or after a /
    memcpy(out, name, name_len);
    out_len += name_len;
    left -= name_len;

    // 3. If relative, prepend current directory to output
    //    Current directory always ends with /
    if (dos->pathbuf[0] != '/') {
        // Must be able to fit `dos->cwd`
        if (dos->cwd_len > left)
            return NULL;

        memmove(dos->pathbuf + dos->cwd_len, dos->pathbuf, out_len);
        memcpy(dos->pathbuf, dos->cwd, dos->cwd_len);
        out_len += dos->cwd_len;
    }

    // 4. Modify path to remove .. & . components
    // The path can only get shorter here, so it is
    // safe to reuse `left`
    left = out_len;
    in = dos->pathbuf;
    out = in;
    out[out_len] = 0;
    while (left != 0) {
        if (in[0] == '/') {
            if (left >= 2 && in[1] == '/') {
                // Cannot have consecutive /
                return NULL;
            } else if (left >= 2 && in[1] == '.' && (in[2] == '/' || in[2] == 0)) {
                // Directory = ./ so do nothing
                in += 2;
                left -= 2;
                continue;
            } else if (left >= 3 && in[1] == '.' && in[2] == '.' && (in[3] == '/' || in[3] == 0)) {
                // Directory = ../ so rewind `out` to the last /
                if (*out == '/' && out != dos->pathbuf)
                    out--;
                while ((out == in || *out != '/') && out != dos->pathbuf)
                    out--;
                in += 3;
                left -= 3;
                continue;
            }
        }
        *(out++) = *(in++);
        left--;
    }
    *out = 0;
    out = dos->pathbuf;
    out_len = strlen(out);
    left = sizeof(dos->pathbuf) - out_len - 1;

    // 5. This path ends with a glob
    if (out[out_len - 1] == '*') {
        out[out_len - 1] = 0;
        // Set `name` to the end of the output path
        name = out + (out_len - 1);
        // Rewind `name` to the the last /
        while (*name != '/') {
            name--;
            assert(name != dos->pathbuf);
        }

        *name = 0;
        out_len = strlen(out);
        // Need to iterate the directory contents to
        // resolve the glob
        if ((dos->fs->opendir(dos->fs, dos->pathbuf, &dir)).code != D_OK)
            return NULL;
        *name = '/';
        name++;
        name_len = strlen(name);

        while ((dent = dir->next(dir)) != NULL) {
            // Check every directory entry for a match starting
            // with `name`
            if (strncasecmp(name, dent->name, name_len) == 0) {
                name_len = strlen(dent->name);
                if (out_len + name_len > left) {
                    dir->close(dir);
                    return NULL;
                }
                memcpy(name, dent->name, name_len);
                name[name_len] = 0;
                break;
            }
        }

        dir->close(dir);
    }

    LOG_IF(dos1, "dos_resolve_path out: %s", out);

    return out;
}
