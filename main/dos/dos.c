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

static void  dos_chan_open(dos_t *);
static void  dos_chan_read(dos_t *);
static void  dos_chan_free(dos_t *);
static void  dos_listing_open(dos_t *, file_t **);
dos_status_t dos_listing_close(file_t *);
dos_status_t dos_listing_read(file_t *, channel_t *);
dirent_t    *dos_cwd_dir_next(dir_t *);
void         dos_cwd_dir_close(dir_t *);
static void  dos_handle_command(dos_t *);
static void  dos_parse_path(dos_t *dos, char *path_in, char **rem);
static void  dos_set_status(dos_t *, dos_status_t);
static void  dos_cmd_mount(dos_t *);
static void  dos_cmd_unmount(dos_t *);
static void  dos_stop(dos_t *);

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

struct device_iface *dos_init()
{
    dos_t           *dos;
    channel_t       *chans;
    gptimer_config_t timer_config;

    chans = calloc(16, sizeof(channel_t));
    for (int i = 0; i < 16; i++) {
        chans[i].name = malloc(256);
    }
    chans[15].data = malloc(81);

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
        .pos = 0,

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
    spi_start();
    sd_mount();
    sd_fs_mount(&dos->fs);

    strcpy(dos->cwd, "/");
    dos->cwd_len = 1;
    dos->pos = 0;
    dos->listing.done = true;

    LOG_IF(dos1, "started");
}

void dos_iface_stop(struct device_iface *i)
{
    dos_t *dos = (dos_t *)i;

    dos_stop(dos);
    sd_unmount();
    spi_end();
    LOG_IF(dos1, "stopped");
}

void dos_iface_cmd(struct device_iface *i, uint8_t cmd, uint8_t *data)
{
    dos_t   *dos = (dos_t *)i;
    uint8_t  h, l;
    bool     log_time = false, error = false;
    uint16_t len, cnt;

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
        switch (h) {
        case 0x60: // SECOND
            dos->listening = true;
            if (dos->nchan == DOS_CHANNEL_CMD) {
                dos->opening = true;
            }
            break;
        case 0xE0: // CLOSE
            if (dos->chan->file != NULL)
                dos->chan->file->close(dos->chan->file);
            dos->chan->file = NULL;
            dos_chan_free(dos);
            break;
        case 0xF0: // OPEN
            dos_chan_free(dos);
            dos->opening = true;
            dos->pos = 0;
            break;
        }
        break;
    }
    case DOS_CMD_UNLSN:
        if (dos->opening) {
            dos->opening = false;
            dos->chan->name[dos->pos] = 0;

            gptimer_get_raw_count(dos->timer, &dos->start_time);
            dos_chan_open(dos);
            dos->pos = 0;
        }
        dos->listening = false;
        break;
    case DOS_CMD_CIOUT:
        if (dos->opening) {
            if (dos->pos < 255)
                dos->chan->name[dos->pos++] = data[3];
        } else if (dos->listening && dos->chan->file != NULL) {
            dos_set_status(dos, dos->chan->file->write(dos->chan->file, data + 3, 1));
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
        // FIXME: is this needed?
        /*if (dos->chan->file == NULL && dos->nchan != 15) {
            data[1] = 0x42;
            error = true;
            break;
        }*/
        if (dos->chan->len == 0)
            dos_chan_read(dos);
        if (!dos->talking) {
            data[1] = 0x42;
            error = true;
            break;
        }
        if (dos->pos < dos->chan->len) {
            data[0] = dos->chan->data[dos->pos];
            dos->pos++;
            if (dos->pos == dos->chan->len) {
                dos->chan->len = 0;
            }
        } else {
            dos_chan_free(dos);
            if (dos->chan->file != NULL || dos->listing.done == false) {
                dos->listing.done = true;
                data[1] = DOS_STATUS_EOF;
            } else {
                data[1] = 0x42;
            }
            error = true;
        }
        break;
    case DOS_CMD_MACPTR:
        // FIXME: is this needed?
        /*if (dos->chan->file == NULL) {
            data[len] = 0;
            data[len + 1] = 0;
            data[len + 2] = 0x42;
            error = true;
            break;
        }*/
        if (dos->chan->len == 0) {
            dos_chan_read(dos);
            dos->pos = 0;
        }
        if (!dos->talking) {
            data[len] = 0;
            data[len + 1] = 0;
            data[len + 2] = 0x42;
            error = true;
        }
        if (dos->pos < dos->chan->len) {
            cnt = len;
            if (dos->pos + len > dos->chan->len)
                cnt = dos->chan->len - dos->pos;
            memcpy(data, dos->chan->data + dos->pos, cnt);
            dos->pos += cnt;
            if (dos->pos == dos->chan->len) {
                dos->chan->len = 0;
            }
            data[len] = (uint8_t)cnt;
            data[len + 1] = (uint8_t)(cnt >> 8);
            data[len + 2] = DOS_STATUS_OK;
            error = true;
        } else {
            dos_chan_free(dos);
            data[len] = 0;
            data[len + 1] = 0;
            if (dos->chan->file != NULL || dos->listing.done == false) {
                dos->listing.done = true;
                data[len + 2] = DOS_STATUS_EOF;
            } else {
                data[len + 2] = 0x42;
            }
            error = true;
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
        ESP_LOGE(DOS_TAG, "action took %llu us", dos->end_time - dos->start_time);
        log_time = false;
    }
}

static void dos_chan_open(dos_t *dos)
{
    bool    overwrite = false;
    uint8_t mode = DOS_OPEN_READ;
    char   *modestr;
    char   *name;
    size_t  name_len;

    LOG_IF(dos1, "open \"%s\", %u", dos->chan->name, (unsigned)dos->nchan);
    if (dos->pos == 0)
        return;

    if (dos->nchan == DOS_CHANNEL_CMD) {
        dos_handle_command(dos);
    } else {
        name = dos->chan->name;
        name_len = dos->pos;

        if (name_len > 0 && dos->chan->name[0] == '$') {
            dos_listing_open(dos, &dos->chan->file);
            dos_set_status(dos, DOS_OK);
            return;
        }

        if (name_len > 1 && memcmp(dos->chan->name, "@:", 2) == 0) {
            overwrite = true;
            name += 2;
            name_len -= 2;
        }

        dos_parse_path(dos, name, &modestr);

        if (dos->nchan == DOS_CHANNEL_SAVE) {
            mode = DOS_OPEN_WRITE;
        }

        if (modestr != NULL) {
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
            if (g_autoboot_prg != NULL && strcmp(dos->pathbuf, "/AUTOBOOT.X16") == 0) {
                dos->chan->data = g_autoboot_prg;
                g_autoboot_prg = NULL;
                dos->chan->len = g_autoboot_size;
                dos_set_status(dos, DOS_OK);
            } else {
                dos_set_status(
                    dos,
                    dos->fs->open(dos->fs, dos->pathbuf, mode, overwrite, &dos->chan->file));
            }
        }
    }
}

static void dos_chan_read(dos_t *dos)
{
    // might be listing directory
    if (dos->chan->file == NULL)
        return;
    dos->pos = 0;
    dos_set_status(dos, dos->chan->file->read(dos->chan->file, dos->chan));
}

static void dos_chan_free(dos_t *dos)
{
    LOG_IF(dos0, "free channel %u", (unsigned)dos->nchan);
    if (dos->nchan == 15)
        return;

    free(dos->chan->data);
    dos->chan->data = 0;
    dos->chan->len = 0;
}

void dos_listing_open(dos_t *dos, file_t **file)
{
    dir_t       *dir = NULL;
    dos_status_t status;
    char        *buf = calloc(1, 36), *fil;
    uint8_t      kind = LISTING_REG;
    uint8_t      filter = FILTER_ANY;

    if (dos->pos > 3) {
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
        dos_set_status(dos, status);
        return;
    }

    // 2 byte load address
    // 2 byte link pointer
    // 2 byte line number
    // 1 byte null terminator
    buf[0] = 0x01;
    buf[1] = 0x08;
    buf[2] = 0x01;
    buf[3] = 0x01;
    dos->chan->len = 7 + snprintf(buf + 6, 30, "\x12\"%-16s\" %s", dos->fs->name(dos->fs), dos->fs->type(dos->fs));
    dos->chan->data = (uint8_t *)buf;
    dos->pos = 0;

    dos->listing.dir = dir;
    *file = (file_t *)&dos->listing;
}

dos_status_t dos_listing_read(file_t *file, channel_t *chan)
{
    listing_file_t *listing = (listing_file_t *)file;
    struct tm      *time;
    dirent_t       *ent;
    uint32_t        nclst;
    uint16_t        sz;
    size_t          off = 0, left = 32, len = 32, name_len;
    FATFS          *fatfs;
    char           *buf = (char *)chan->data;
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
                chan->len = 14;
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

    chan->len = len - left;
    chan->data = (uint8_t *)buf;
    return DOS_OK;
}

dos_status_t dos_listing_close(file_t *file)
{
    listing_file_t *listing = (listing_file_t *)file;

    if (listing->dir != NULL)
        listing->dir->close(listing->dir);
    return DOS_OK;
}

dirent_t *dos_cwd_dir_next(dir_t *dir)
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
        file_t *file = dos->chans[i].file;
        if (file != NULL)
            file->close(file);
        if (i != 15) {
            free(dos->chans[i].data);
            dos->chan->data = NULL;
            dos->chan->len = 0;
            dos->chan->file = NULL;
        }
    }
    dos_cmd_unmount(dos);
}

static void dos_handle_command(dos_t *dos)
{
    size_t len;
    char  *rem = NULL;

    if (strncmp(dos->chan->name, "X-M:", 4) == 0) {
        dos_cmd_mount(dos);
    } else if (strncmp(dos->chan->name, "X-U", 3) == 0) {
        dos_cmd_unmount(dos);
    } else if (strncmp(dos->chan->name, "S:", 2) == 0 && dos->chan->name[2] != 0) {
        LOG_IF(dos1, "delete \"%s\"", dos->chan->name + 2);

        dos_parse_path(dos, dos->chan->name + 2, &rem);
        dos_set_status(dos, dos->fs->delete (dos->fs, dos->pathbuf));
    } else if (strncmp(dos->chan->name, "CD", 2) == 0 && dos->chan->name[2] != 0) {
        LOG_IF(dos1, "cd \"%s\"", dos->chan->name + 2);

        dos_parse_path(dos, dos->chan->name + 2, &rem);
        if (rem != NULL) {
            dos_set_status(dos, DOS_ERR(SYNTAX_ERR));
            return;
        }
        len = strlen(dos->pathbuf);
        if (dos->pathbuf[len - 1] != '/') {
            dos->pathbuf[len] = '/';
            dos->pathbuf[len + 1] = 0;
        }
        strcpy(dos->cwd, dos->pathbuf);
        dos->cwd_len = strlen(dos->cwd);
        dos_set_status(dos, DOS_OK);
    } else {
        LOG(dos, "unknown command: \"%s\"", dos->chan->name);
        dos_set_status(dos, DOS_ERR(SYNTAX_ERR));
        return;
    }
}

static void dos_set_status(dos_t *dos, dos_status_t status)
{
    int len = snprintf((char *)dos->chans[15].data, 81, "%02u,%s,%02u,%02u\x0D",
        (unsigned)status.code,
        STATUS[status.code],
        (unsigned)status.extra1,
        (unsigned)status.extra2);
    dos->chans[15].len = (uint64_t)len;
    LOG_IF(dos1, "set status %u", (unsigned)status.code);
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
    default:
        return DOS_ERR(NOT_READY);
    }
}

static void dos_parse_path(dos_t *dos, char *path_in, char **rem)
{
    bool   relative = true, has_path = false;
    size_t path_len = strlen(path_in), prefix_len = path_len;
    char  *file, *prefix;

    *rem = NULL;
    if ((*rem = strchr(path_in, '=')) || (*rem = strchr(path_in, ','))) {
        path_len = (*rem - path_in);
    }

    if (path_len > 0 && path_in[0] == '/') {
        has_path = true;
        if (path_len > 1 && path_in[1] == '/') {
            relative = false;
            path_in++;
            path_len--;
        }
        prefix = path_in;
        file = strchr(path_in, ':');
        if (file == NULL) {
            prefix_len = 0;
            file = prefix;
        } else {
            prefix_len = file - prefix;
            path_len -= prefix_len + 1;
            *file = 0;
            file++;
        }
    } else if (path_len > 0 && path_in[0] == ':') {
        path_len--;
        path_in++;
    }

    if (!has_path) {
        if (strcmp(path_in, "..") == 0) {
            if (dos->cwd_len > 1) {
                uint8_t i = dos->cwd_len - 2;
                dos->cwd_len -= 1;
                while (dos->cwd[i] != '/') {
                    dos->cwd_len -= 1;
                    i--;
                }
            }
            memcpy(dos->pathbuf, dos->cwd, dos->cwd_len);
            dos->pathbuf[dos->cwd_len] = 0;
        } else {
            memcpy(dos->pathbuf, dos->cwd, dos->cwd_len);
            memcpy(dos->pathbuf + dos->cwd_len, path_in, path_len);
            dos->pathbuf[dos->cwd_len + path_len] = 0;
        }
    } else if (relative) {
        memcpy(dos->pathbuf, dos->cwd, dos->cwd_len);
        memcpy(dos->pathbuf + dos->cwd_len, prefix, prefix_len);
        memcpy(dos->pathbuf + dos->cwd_len + prefix_len, file, path_len + 1);
        dos->pathbuf[dos->cwd_len + prefix_len + path_len] = 0;
    } else {
        memcpy(dos->pathbuf, prefix, prefix_len);
        memcpy(dos->pathbuf + prefix_len, file, path_len);
        dos->pathbuf[prefix_len + path_len] = 0;
    }

    if (has_path && *rem != NULL) {
        if (*rem != NULL) {
            LOG_IF(dos1, "parsed path \"%s\", \"%s\" -> \"%s\" (\"%s\"/\"%s\"), %s",
                dos->cwd, path_in, dos->pathbuf, prefix, file, *rem);
        } else {
            LOG_IF(dos1, "parsed path \"%s\", \"%s\" -> \"%s\" (\"%s\"/\"%s\")",
                dos->cwd, path_in, dos->pathbuf, prefix, file);
        }
    } else {
        if (*rem != NULL) {
            LOG_IF(dos1, "parsed path \"%s\" -> \"%s\", \"%s\"", path_in, dos->pathbuf, *rem);
        } else {
            LOG_IF(dos1, "parsed path \"%s\" -> \"%s\"", path_in, dos->pathbuf);
        }
    }
}
