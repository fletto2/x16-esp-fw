// SPDX-License-Identifier: GPL-3.0-only
#include <ctype.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#include <esp_log.h>

#include "defs.h"
#include "wifi.h"

static char *s_new_wifi_ssid;
static char *s_new_wifi_password;

static void cfg_option(char *section, char *key, char *val);
static void cfg_wifi();
static void cfg_log(char *val);

void log_bad_ini(char *line)
{
    LOG(reset, "malformed INI: \"%s\"", line);
}

void config_ini_load()
{
    char  *buf, *end = NULL;
    char   section[32] = { 0 };
    char   key[32] = { 0 };
    char   val[32] = { 0 };
    size_t start = 0, len = 0;
    int    fd, res;

    fd = open("/sd/" CONFIG_X_NET_NAME ".ini", O_RDONLY);
    if (fd < 0)
        return;

    buf = malloc(513);
    if (buf == NULL) {
        close(fd);
        return;
    }

    res = read(fd, buf, 512);
    if (res < 0)
        goto done;

    for (char *line = buf; line < buf + res; line = end + 1) {
        end = strchr(line, '\n');
        if (end == line)
            continue;
        if (end == NULL) {
            end = buf + res;
        }
        *end = 0;

        if (line[0] == '[') {
            char *sect_end = strchr(line, ']');
            if (sect_end == NULL) {
                log_bad_ini(line);
                continue;
            }

            len = sect_end - line - 1;
            if (len > 31) {
                log_bad_ini(line);
                continue;
            }
            memcpy(section, line + 1, len);
            section[len] = 0;
        } else {
            // find =
            // lines that are entirely whitespace will be ignored
            char *eq = strchr(line, '=');
            if (eq == NULL) {
                for (int i = 0; i < strlen(line); i++) {
                    if (isspace((int)line[i]))
                        continue;

                    log_bad_ini(line);
                    break;
                }
                continue;
            }

            // copy key, removing trailing whitespace
            len = eq - line;
            while (isspace((int)line[len - 1]) && len > 0)
                len--;

            if (len == 0 || len > 31) {
                log_bad_ini(line);
                continue;
            }

            memcpy(key, line, len);
            key[len] = 0;

            // copy value, removing leading & trailing whitespace
            start = eq - line + 1;
            while (isspace((int)line[start]) && start < end - line)
                start++;

            if (start == end - line) {
                log_bad_ini(line);
                continue;
            }

            len = end - (line + start);
            while (isspace((int)line[start + len - 1]) && len > 0)
                len--;

            if (len > 31 || len == 0) {
                log_bad_ini(line);
                continue;
            }
            memcpy(val, line + start, len);
            val[len] = 0;

            cfg_option(section, key, val);
        }
    }

    cfg_wifi();

done:
    close(fd);
    free(buf);
}

static void cfg_option(char *section, char *key, char *val)
{
    if (strncmp(section, "wifi", 4) == 0) {
        if (strncmp(key, "ssid", 4) == 0) {
            s_new_wifi_ssid = strdup(val);
        } else if (strncmp(key, "password", 8) == 0) {
            s_new_wifi_password = strdup(val);
        }
    } else if (strcmp(section, "debug") == 0) {
        if (strncmp(key, "log", 3) == 0) {
            cfg_log(val);
        }
    }
}

static void cfg_wifi()
{
    memcpy(g_config.known_aps[0].ssid, s_new_wifi_ssid, 33);
    memcpy(g_config.known_aps[0].password, s_new_wifi_password, 64);
    g_config.known_aps[0].valid = true;
}

static void cfg_log(char *val)
{
    char *next;

    do {
        next = strchr(val, ',');
        if (next != NULL)
            *next = '\0';

        while (isspace((int)*val))
            val++;

        if (strcmp(val, "all") == 0) {
            // Does not enable WiFi logging, which will dump your SSID and password
            // to the log
            g_config.log.val = 0xFFFFFFFF;
            g_config.log.wifi = 0;
        } else if (strcmp(val, "dos0") == 0) {
            g_config.log.dos0 = 1;
        } else if (strcmp(val, "dos1") == 0) {
            g_config.log.dos1 = 1;
        } else if (strcmp(val, "webdav") == 0) {
            g_config.log.webdav = 1;
        } else if (strcmp(val, "flash") == 0) {
            g_config.log.flash = 1;
        } else if (strcmp(val, "i2c") == 0) {
            g_config.log.i2c = 1;
        } else if (strcmp(val, "usb") == 0) {
            g_config.log.usb = 1;
        } else if (strcmp(val, "wifi") == 0) {
            g_config.log.wifi = 1;
        } else if (strcmp(val, "sd") == 0) {
            g_config.log.sd = 1;
        } else if (strcmp(val, "reset") == 0) {
            g_config.log.reset = 1;
        } else if (strcmp(val, "net") == 0) {
            g_config.log.net = 1;
        }

        val = next + 1;
    } while (next != NULL);
}
