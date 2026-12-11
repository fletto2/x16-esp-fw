// SPDX-License-Identifier: GPL-3.0-only
// Config menu screens for BLE keyboards and mice: list bonds, scan, pair,
// forget all.
#include <stdio.h>
#include <string.h>

#include "ble.h"
#include "config.h"
#include "defs.h"

#define SCAN_SECONDS 10
// screen position of the device list
#define LIST_X       6
#define LIST_Y       6

static void fmt_dev(const struct ble_dev_entry *d, char *buf, size_t len)
{
    // addresses are stored little-endian
    snprintf(buf, len, "%c %02X:%02X:%02X:%02X:%02X:%02X  %-24s",
        d->connected ? '*' : ' ',
        d->addr[5], d->addr[4], d->addr[3], d->addr[2], d->addr[1], d->addr[0],
        d->name[0] ? d->name : "(no name)");
}

static void key_hint(struct cli *cli, const char *key, const char *text)
{
    cli_reverse_on(cli);
    cli_print(cli, (char *)key);
    cli_reverse_off(cli);
    cli_print(cli, (char *)text);
}

static void draw_header(struct cli *cli, const char *title)
{
    cli_reverse_off(cli);
    cli_cls(cli);
    cli_println(cli, (char *)title);
    cli_println(cli, "Bluetooth LE only: Classic-only devices can't pair.");
    cli_println(cli, "");
}

static void pair_screen(struct cli *cli, const struct ble_dev_entry *d)
{
    char             buf[64];
    uint16_t         c;
    uint32_t         pk;
    ble_pair_state_t last = BLE_PAIR_IDLE, st;

    draw_header(cli, "Bluetooth - Pairing");
    fmt_dev(d, buf, sizeof(buf));
    cli_println(cli, buf + 2);
    cli_println(cli, "");

    if (ble_pair(d) != ESP_OK) {
        cli_println(cli, "Could not start pairing.");
        return;
    }

    // No timeout here: every pairing step is bounded in nimble_hidh.c and
    // ends in DONE or FAILED. CTRL-X leaves it running in the background.
    while (true) {
        st = ble_pair_state(&pk);
        if (st != last) {
            // status line, below the header and the device line
            cli_goto(cli, 0, 5);
            cli_putc_many(cli, ' ', 60);
            cli_goto(cli, 0, 5);
            switch (st) {
            case BLE_PAIR_CONNECTING:
                cli_print(cli, "Connecting... (put the device in pairing mode)");
                break;
            case BLE_PAIR_PASSKEY:
                snprintf(buf, sizeof(buf), "On the keyboard type %06lu then RETURN", (unsigned long)pk);
                cli_print(cli, buf);
                break;
            case BLE_PAIR_DONE:
                cli_print(cli, "Paired and connected.");
                break;
            case BLE_PAIR_FAILED:
                cli_print(cli, "Pairing failed. Retry with the device in pairing mode.");
                break;
            default:
                break;
            }
            last = st;
        }
        if (st == BLE_PAIR_DONE || st == BLE_PAIR_FAILED)
            break;
        if (cli_waitin(cli, 250)) {
            if (!cli_getc(cli, &c) || c == K_CTRL_X)
                return;
        }
    }

    cli_goto(cli, 0, 7);
    key_hint(cli, "RETURN", " to continue");
    while (cli_getc(cli, &c) && c != K_ENTER && c != K_CTRL_X) { }
}

static void scan_screen(struct cli *cli)
{
    struct ble_dev_entry devs[BLE_MAX_SCAN];
    size_t               n = 0;
    unsigned             sel = 0;
    bool                 was_scanning = true;
    char                 buf[64];
    uint16_t             c;

    draw_header(cli, "Bluetooth - Scan & Pair");
    cli_println(cli, "Put the keyboard/mouse in pairing mode. Scanning...");
    cli_goto(cli, 0, LIST_Y + BLE_MAX_SCAN + 1);
    key_hint(cli, "UP/DOWN", " select   ");
    key_hint(cli, "RETURN", " pair   ");
    key_hint(cli, "R", " rescan   ");
    key_hint(cli, "CTRL", "-");
    key_hint(cli, "X", " back");

    if (ble_scan_start(SCAN_SECONDS) != ESP_OK) {
        cli_goto(cli, 0, 3);
        cli_print(cli, "Bluetooth not ready.                               ");
        was_scanning = false;
    }

    while (true) {
        n = ble_scan_results(devs, BLE_MAX_SCAN);
        if (sel >= n && n > 0)
            sel = n - 1;

        // names show up later, so just redraw
        for (size_t i = 0; i < BLE_MAX_SCAN; i++) {
            cli_goto(cli, LIST_X, LIST_Y + i);
            if (i < n) {
                fmt_dev(&devs[i], buf, sizeof(buf));
                cli_menu_option(cli, buf, i == sel);
            } else {
                cli_putc_many(cli, ' ', 50);
            }
        }
        if (was_scanning && !ble_scanning()) {
            cli_goto(cli, 0, 3);
            cli_print(cli, n ? "Scan done. Pick a device.                          "
                             : "Nothing found. Press R to scan again.              ");
            was_scanning = false;
        }

        if (!cli_waitin(cli, 500))
            continue;
        if (!cli_getc(cli, &c))
            return;
        switch (c) {
        case K_CTRL_X:
            return;
        case K_CURS_UP:
            if (sel > 0)
                sel--;
            break;
        case K_CURS_DOWN:
            if (sel + 1 < n)
                sel++;
            break;
        case 'r':
        case 'R':
            if (ble_scan_start(SCAN_SECONDS) == ESP_OK) {
                cli_goto(cli, 0, 3);
                cli_print(cli, "Scanning...                                        ");
                was_scanning = true;
                sel = 0;
            }
            break;
        case K_ENTER:
            if (sel < n) {
                pair_screen(cli, &devs[sel]);
                return;
            }
            break;
        default:
            break;
        }
    }
}

void config_bt_menu(struct cli *cli)
{
    struct ble_dev_entry devs[BLE_MAX_BONDS];
    size_t               n;
    char                 buf[64];
    uint16_t             c;

    while (true) {
        draw_header(cli, "Bluetooth Keyboards & Mice");
        n = ble_bonded(devs, BLE_MAX_BONDS);
        cli_println(cli, n ? "Paired devices (* = connected):" : "No paired devices.");
        for (size_t i = 0; i < n; i++) {
            fmt_dev(&devs[i], buf, sizeof(buf));
            cli_goto(cli, LIST_X - 4, LIST_Y - 1 + i);
            cli_print(cli, buf);
        }

        cli_goto(cli, 0, LIST_Y + BLE_MAX_BONDS + 1);
        key_hint(cli, "S", " scan & pair   ");
        key_hint(cli, "F", " forget all   ");
        key_hint(cli, "CTRL", "-");
        key_hint(cli, "X", " back");

        if (!cli_getc(cli, &c))
            return;
        switch (c) {
        case K_CTRL_X:
            return;
        case 's':
        case 'S':
            scan_screen(cli);
            break;
        case 'f':
        case 'F':
            ble_forget_all();
            break;
        default:
            break;
        }
    }
}
