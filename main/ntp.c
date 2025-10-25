// SPDX-License-Identifier: GPL-3.0-only
#include "config.h"
#include "defs.h"

#include <esp_log.h>
#include <esp_netif_sntp.h>
#include <time.h>

extern union i2c_access i2c_access;

uint8_t bin2bcd(uint8_t binary)
{
    return (binary / 10 * 0x10) + (binary % 10);
}

void ntp_sync_cb(struct timeval *tv)
{
    static bool did_startup_sync = false;
    LOG(ntp, "utc second offset: %d", (int)g_config.utc_minute_offset * 60);
    time_t     local_time = tv->tv_sec + (int)g_config.utc_minute_offset * 60;
    struct tm *the_time = gmtime(&local_time);

    i2c_access.rtc.date_time[0] = bin2bcd(the_time->tm_sec) + 0b10000000;
    i2c_access.rtc.date_time[1] = bin2bcd(the_time->tm_min);
    i2c_access.rtc.date_time[2] = bin2bcd(the_time->tm_hour);
    i2c_access.rtc.date_time[3] = bin2bcd(the_time->tm_wday);
    i2c_access.rtc.date_time[4] = bin2bcd(the_time->tm_mday);
    // tm_mon is from 0-11, RTC wants 1-12
    i2c_access.rtc.date_time[5] = bin2bcd(the_time->tm_mon + 1);
    // tm_year is difference from 1900, RTC wants 0-99
    i2c_access.rtc.date_time[6] = bin2bcd(the_time->tm_year - 100);
    i2c_access.rtc.write = true;

    if (did_startup_sync || g_config.synchronize_time == 1) {
        LOG(ntp, "synchronizing time");
        xTaskNotifyIndexed(g_lp_task, LP_MAILBOX, LP_I2C_MSG_DO_RTC_ACCESS, eSetValueWithOverwrite);
    }

    did_startup_sync = true;
}

void ntp_init()
{
    esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    config.sync_cb = ntp_sync_cb;
    esp_netif_sntp_init(&config);
}
