// SPDX-License-Identifier: GPL-3.0-only
#include <esp_log.h>
#include <esp_netif_sntp.h>
#include <unistd.h>

#include "config.h"
#include "defs.h"

void draw_synchronize_time_option(struct cli *cli, int synchronize_time_option);
void draw_utc_offset(struct cli *cli, int16_t utc_offset_min);

#define MENU_BOX_WIDTH  35
#define MENU_BOX_HEIGHT 8
#define MENU_BOX_X      (80 - MENU_BOX_WIDTH) / 2
#define MENU_BOX_Y      (25 - MENU_BOX_HEIGHT) / 2

/*
   =======NTP Date/Time Options=======
   | Synchronize Time:               |
   |   - Never                       |
   |   - Every Power On              |
   |                                 |
   | UTC Offset:                     |
   | ---------------------           |
   ===================================
   TAB to select Synchronize Time option
   S to synchronize the time now
   U/J to add/remove hours to UTC Offset
   I/K to add/remove 30-minutes to UTC Offset
   CTRL-X to return to main menu
 */

void config_ntp_menu(struct cli *cli)
{
    int16_t  utc_offset_min = g_config.utc_minute_offset;
    int      synchronize_time_option = g_config.synchronize_time;
    uint16_t c;

    cli_cls(cli);
    cli_draw_box(
        cli,
        MENU_BOX_X,
        MENU_BOX_Y,
        MENU_BOX_WIDTH,
        MENU_BOX_HEIGHT);
    cli_goto(cli, MENU_BOX_X + 7, MENU_BOX_Y);
    cli_print(cli, "NTP Date/Time Options");

    cli_goto(cli, MENU_BOX_X + 2, MENU_BOX_Y + 1);
    cli_print(cli, "Synchronize Time:");

    cli_goto(cli, MENU_BOX_X + 4, MENU_BOX_Y + 2);
    if (cli->cp437) {
        cli_putc(cli, 0xfe);
    } else {
        cli_print(cli, "■");
    }
    cli_print(cli, " Never");

    cli_goto(cli, MENU_BOX_X + 4, MENU_BOX_Y + 3);
    cli_print(cli, "  Every Power On");

    cli_goto(cli, MENU_BOX_X + 2, MENU_BOX_Y + 5);
    cli_print(cli, "UTC Offset:");

    cli_goto(cli, MENU_BOX_X, MENU_BOX_Y + 8);
    cli_reverse_on(cli);
    cli_print(cli, "TAB");
    cli_reverse_off(cli);
    cli_print(cli, " to select \"Synchronize Time\" option");

    cli_goto(cli, MENU_BOX_X, MENU_BOX_Y + 9);
    cli_reverse_on(cli);
    cli_print(cli, "S");
    cli_reverse_off(cli);
    cli_print(cli, " to synchronize the time now");

    cli_goto(cli, MENU_BOX_X, MENU_BOX_Y + 10);
    cli_reverse_on(cli);
    cli_print(cli, "U");
    cli_reverse_off(cli);
    cli_print(cli, "/");
    cli_reverse_on(cli);
    cli_print(cli, "J");
    cli_reverse_off(cli);
    cli_print(cli, " to add/subtract hours to UTC offset");

    cli_goto(cli, MENU_BOX_X, MENU_BOX_Y + 11);
    cli_reverse_on(cli);
    cli_print(cli, "I");
    cli_reverse_off(cli);
    cli_print(cli, "/");
    cli_reverse_on(cli);
    cli_print(cli, "K");
    cli_reverse_off(cli);
    cli_print(cli, " to add/subtract 15 minutes to UTC offset");

    cli_goto(cli, MENU_BOX_X, MENU_BOX_Y + 12);
    cli_reverse_on(cli);
    cli_print(cli, "CTRL");
    cli_reverse_off(cli);
    cli_print(cli, "-");
    cli_reverse_on(cli);
    cli_print(cli, "X");
    cli_reverse_off(cli);
    cli_print(cli, " to return to main menu");

    draw_synchronize_time_option(cli, synchronize_time_option);
    draw_utc_offset(cli, utc_offset_min);

    while (cli_getc(cli, &c)) {
        switch (c) {
        case K_CTRL_X:
            g_config.utc_minute_offset = utc_offset_min;
            g_config.synchronize_time = synchronize_time_option;
            return;
        case K_TAB:
            synchronize_time_option ^= 1;
            draw_synchronize_time_option(cli, synchronize_time_option);
            break;
        case 'u':
            utc_offset_min += 60;
            draw_utc_offset(cli, utc_offset_min);
            break;
        case 'j':
            utc_offset_min -= 60;
            draw_utc_offset(cli, utc_offset_min);
            break;
        case 'i':
            utc_offset_min += 15;
            draw_utc_offset(cli, utc_offset_min);
            break;
        case 'k':
            utc_offset_min -= 15;
            draw_utc_offset(cli, utc_offset_min);
            break;
        case 's':
            g_config.utc_minute_offset = utc_offset_min;
            g_config.synchronize_time = synchronize_time_option;
            esp_netif_sntp_start();
            break;
        default:
            break;
        }
    }
}

void draw_synchronize_time_option(struct cli *cli, int synchronize_time_option)
{
    cli_goto(cli, MENU_BOX_X + 4, MENU_BOX_Y + 2);
    if (synchronize_time_option == 0) {
        if (cli->cp437) {
            cli_putc(cli, 0xfe);
        } else {
            cli_print(cli, "■");
        }
    } else {
        cli_putc(cli, ' ');
    }
    cli_print(cli, " Never");

    cli_goto(cli, MENU_BOX_X + 4, MENU_BOX_Y + 3);
    if (synchronize_time_option == 1) {
        if (cli->cp437) {
            cli_putc(cli, 0xfe);
        } else {
            cli_print(cli, "■");
        }
    } else {
        cli_putc(cli, ' ');
    }
    cli_print(cli, " Every Power On");
}

void draw_utc_offset(struct cli *cli, int16_t utc_offset_min)
{
    char buf[3];
    bool neg = utc_offset_min < 0;
    if (neg)
        utc_offset_min = -utc_offset_min;

    cli_goto(cli, MENU_BOX_X + 2, MENU_BOX_Y + 6);
    if (neg)
        cli_putc(cli, '-');
    else
        cli_putc(cli, '+');

    snprintf(buf, 3, "%02u", utc_offset_min / 60);
    cli_print(cli, buf);

    cli_putc(cli, ':');

    snprintf(buf, 3, "%02u", utc_offset_min % 60);
    cli_print(cli, buf);
}
