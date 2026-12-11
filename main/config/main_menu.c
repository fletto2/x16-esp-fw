// SPDX-License-Identifier: GPL-3.0-only
#include <stdio.h>
#include <esp_log.h>

#include "config.h"
#include "defs.h"

#define NUM_MENU_OPTS 7

char *main_menu_opts[] = {
    "WiFi                  ",
    "Hostname              ",
    "Logging               ",
    "Key Repeat            ",
    "NTP Date/Time         ",
    "Bluetooth             ",
    "Save Settings to Flash",
};

static void draw_main_menu(struct cli *cli)
{
    char buf[24];

    cli_reverse_off(cli);
    cli_cls(cli);

    cli_println(cli, "Calypso Config Utility");

    cli_print(cli, "Firmware Version: ");
    cli_print(cli, CONFIG_X_FW_VERSION);
    cli_putc(cli, '\n');

    cli_print(cli, "SSID: ");
    // cur_ap is 255 while not connected
    if (g_config.cur_ap < sizeof(g_config.known_aps) / sizeof(g_config.known_aps[0]))
        cli_print(cli, g_config.known_aps[g_config.cur_ap].ssid);
    else
        cli_print(cli, "(not connected)");
    cli_putc(cli, '\n');

    snprintf(buf, 24, "IP: " IPSTR, IP2STR(&g_config.ip));
    cli_println(cli, buf);

    cli_print(cli, "Hostname: ");
    cli_print(cli, g_config.hostname);
    cli_putc(cli, '\n');

    cli_println(cli, "");

    cli_menu_option(cli, main_menu_opts[0], true);
    for (int i = 1; i < sizeof(main_menu_opts) / sizeof(main_menu_opts[0]); i++) {
        cli_menu_option(cli, main_menu_opts[i], false);
    }

    cli_putc(cli, '\n');
    cli_reverse_on(cli);
    cli_print(cli, "ALT");
    cli_reverse_off(cli);
    cli_print(cli, "-");
    cli_reverse_on(cli);
    cli_print(cli, "Q");
    cli_reverse_off(cli);
    cli_print(cli, " to return to BASIC");

    if (reset_cdone_led_bug()) {
        cli_print(cli, "\n\n");
        cli_println(cli, "Note: this board has the CDONE LED bug: the LED on VERA's CDONE");
        char msg[80];
        cli_println(cli, "line keeps it below the ESP32's high level, so CDONE was forced");
        snprintf(msg, sizeof(msg), "low after %u ms. Fix: remove the red LED (D7), replace it with a",
            (unsigned)CONFIG_X_CDONE_TIMEOUT_MS);
        cli_println(cli, msg);
        cli_println(cli, "green InGaN one, or put two diodes or 15-22k in series with it.");
    }
}

bool config_main_menu(struct cli *cli)
{
    unsigned      menu_opt = 0;
    const uint8_t menu_opt_line_start = 6;
    uint16_t      c;
    nvs_handle_t  nvs;
    esp_err_t     res;

    draw_main_menu(cli);

    while (cli_getc(cli, &c)) {
        switch (c) {
        case K_CURS_UP:
            if (menu_opt > 0) {
                cli_goto_line(cli, menu_opt_line_start + menu_opt - 1);
                cli_menu_option(cli, main_menu_opts[menu_opt - 1], true);
                cli_menu_option(cli, main_menu_opts[menu_opt], false);
                menu_opt -= 1;
            }
            break;
        case K_CURS_DOWN:
            if (menu_opt < NUM_MENU_OPTS - 1) {
                cli_goto_line(cli, menu_opt_line_start + menu_opt);
                cli_menu_option(cli, main_menu_opts[menu_opt], false);
                cli_menu_option(cli, main_menu_opts[menu_opt + 1], true);
                menu_opt += 1;
            }
            break;
        case K_ENTER:
            switch (menu_opt) {
            case 0:
                config_wifi_menu(cli);
                break;
            case 1:
                config_hostname_menu(cli);
                break;
            case 2:
                config_log_menu(cli);
                break;
            case 3:
                config_key_repeat_menu(cli);
                break;
            case 4:
                config_ntp_menu(cli);
                break;
            case 5:
                config_bt_menu(cli);
                break;
            case 6:
                if ((res = nvs_open("calypso", NVS_READWRITE, &nvs)) != ESP_OK) {
                    LOG(config, "nvs_open failed: %s", esp_err_to_name(res));
                    continue;
                }
                config_nvs_update(nvs);
                nvs_close(nvs);
                break;
            default:
                break;
            }
            draw_main_menu(cli);
            menu_opt = 0;
            break;
        default:
            LOG(config, "chr %u", (unsigned)c);
            break;
        }
    }
    return false;
}
