// SPDX-License-Identifier: GPL-3.0-only
#include <string.h>
#include <unistd.h>

#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <esp_lcd_panel_io.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_vendor.h>
#include <esp_log.h>

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "defs.h"
#include "font6x8.h"

void screen_print(uint8_t *fb, uint8_t x, uint8_t y, char *str);
void screen_loop(esp_lcd_panel_handle_t panel_handle, uint8_t *fb);

void screen_task(void *arg)
{
    esp_err_t res;

    i2c_master_bus_handle_t i2c_bus = NULL;
    i2c_master_bus_config_t bus_config = {
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .i2c_port = 1,
        .sda_io_num = CONFIG_X_GPIO_SCR_SDA,
        .scl_io_num = CONFIG_X_GPIO_SCR_SCL,
        .flags.enable_internal_pullup = true,
    };
    res = i2c_new_master_bus(&bus_config, &i2c_bus);
    if (res != ESP_OK)
        goto fail1;

    esp_lcd_panel_io_handle_t     io_handle = NULL;
    esp_lcd_panel_io_i2c_config_t io_config = {
        .dev_addr = 0x3c,
        .scl_speed_hz = 400000,
        .control_phase_bytes = 1,
        .dc_bit_offset = 6,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
    };
    res = esp_lcd_new_panel_io_i2c(i2c_bus, &io_config, &io_handle);
    if (res != ESP_OK)
        goto fail2;

    esp_lcd_panel_handle_t     panel_handle = NULL;
    esp_lcd_panel_dev_config_t panel_config = {
        .bits_per_pixel = 1,
        .reset_gpio_num = -1
    };
    res = esp_lcd_new_panel_ssd1306(io_handle, &panel_config, &panel_handle);
    if (res != ESP_OK)
        goto fail3;

    res = esp_lcd_panel_reset(panel_handle);
    if (res != ESP_OK)
        goto fail4;

    res = esp_lcd_panel_init(panel_handle);
    if (res != ESP_OK)
        goto fail4;

    esp_lcd_panel_disp_on_off(panel_handle, true);
    esp_lcd_panel_mirror(panel_handle, true, true);

    uint8_t *fb = calloc(1, 1024);
    if (fb == NULL)
        goto fail4;

    screen_loop(panel_handle, fb);

fail4:
    esp_lcd_panel_del(panel_handle);
fail3:
    esp_lcd_panel_io_del(io_handle);
fail2:
    i2c_del_master_bus(i2c_bus);
fail1:
    vTaskDelete(NULL);
}

void screen_print(uint8_t *fb, uint8_t x, uint8_t y, char *str)
{
    size_t pos = 128 * y + x * 6;
    for (int i = 0; i < strlen(str); i++) {
        int c = str[i];
        fb[pos++] = font6x8_ascii[c][0];
        fb[pos++] = font6x8_ascii[c][1];
        fb[pos++] = font6x8_ascii[c][2];
        fb[pos++] = font6x8_ascii[c][3];
        fb[pos++] = font6x8_ascii[c][4];
        fb[pos++] = font6x8_ascii[c][5];
    }
}

void screen_erase(uint8_t *fb, uint8_t x, uint8_t y, size_t len)
{
    size_t pos = 128 * y + x * 6;
    for (int i = 0; i < len * 6; ++i) {
        fb[pos + i] = 0;
    }
}

void screen_main(esp_lcd_panel_handle_t panel_handle, uint8_t *fb)
{
    screen_print(fb, 0, 0, "SSID: None");
    screen_print(fb, 0, 1, "IP: None");
    esp_lcd_panel_draw_bitmap(panel_handle, 0, 0, 128, 64, fb);
}

void screen_loop(esp_lcd_panel_handle_t panel_handle, uint8_t *fb)
{
    struct screen_data dat;

    screen_main(panel_handle, fb);

    while (true) {
        xQueueReceive(g_scr_dat_queue, &dat, portMAX_DELAY);

        switch (dat.type) {
        case SCR_WIFI_SSID:
            screen_erase(fb, 6, 0, 15);
            char  *_dat = (char *)(dat.data);
            size_t _len = strlen(_dat);
            if (_len > 16) {
                _dat[10] = '\0';
                screen_print(fb, 6, 0, _dat);
                screen_print(fb, 15, 0, "...");
                screen_print(fb, 18, 0, &_dat[_len - 3]);
            } else {
                screen_print(fb, 6, 0, _dat);
            }
            free(dat.data);
            break;
        case SCR_IP:
            screen_erase(fb, 4, 1, 17);
            screen_print(fb, 4, 1, (char *)dat.data);
            free(dat.data);
            break;
        case SCR_UPD_PROGRESS: {
            char buf[16];
            screen_erase(fb, 0, 3, 16);
            snprintf(buf, 16, "Updating: %2.f%%", (float)(unsigned int)dat.data);
            screen_print(fb, 0, 3, buf);
            break;
        }
        }

        esp_lcd_panel_draw_bitmap(panel_handle, 0, 0, 128, 64, fb);
    }
}
