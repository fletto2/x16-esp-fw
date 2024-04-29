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

// clang-format off
static uint8_t playfield[32 * 16] = {
    0, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
};
// clang-format on

static uint8_t x_pos[100] = { 1, 2, 3, 4, 5 };
static uint8_t y_pos[100] = { 0, 0, 0, 0, 0 };
static uint8_t len = 5;

static uint8_t apple_x = 10;
static uint8_t apple_y = 10;

#define DIR_UP    0
#define DIR_RIGHT 1
#define DIR_DOWN  2
#define DIR_LEFT  3

static uint8_t direction = DIR_RIGHT;

#define GPIO_UP    4
#define GPIO_LEFT  5
#define GPIO_DOWN  7
#define GPIO_RIGHT 6
#define GPIO_PAUSE 17

// up = SW3 = USER0 = GPIO4
// left = SW4 = USER1 = GPIO5
// down = SW6 = USER3 = GPIO7
// right = SW5 = USER2 = GPIO6

void snake_task(void *arg)
{
    i2c_master_bus_handle_t i2c_bus = NULL;
    i2c_master_bus_config_t bus_config = {
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .i2c_port = -1,
        .sda_io_num = 47,
        .scl_io_num = 13,
        .flags.enable_internal_pullup = true,
    };
    ESP_ERROR_CHECK(i2c_new_master_bus(&bus_config, &i2c_bus));

    esp_lcd_panel_io_handle_t     io_handle = NULL;
    esp_lcd_panel_io_i2c_config_t io_config = {
        .dev_addr = 0x3c,
        .scl_speed_hz = 400000,
        .control_phase_bytes = 1,
        .dc_bit_offset = 6,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_i2c(i2c_bus, &io_config, &io_handle));

    esp_lcd_panel_handle_t     panel_handle = NULL;
    esp_lcd_panel_dev_config_t panel_config = {
        .bits_per_pixel = 1,
        .reset_gpio_num = -1
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_ssd1306(io_handle, &panel_config, &panel_handle));

    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel_handle));
    esp_err_t ret = esp_lcd_panel_init(panel_handle);
    while (ret != ESP_OK) {
        vTaskDelay(2);
        ret = esp_lcd_panel_init(panel_handle);
        ESP_LOGE("snek", "e");
    }
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel_handle, true));
    ESP_ERROR_CHECK(esp_lcd_panel_mirror(panel_handle, true, true));

    uint8_t *screen = malloc(1024);
    memset(screen, 0, 1024);

    gpio_config_t g = {
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLUP_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
        .pin_bit_mask = (1 << GPIO_UP) | (1 << GPIO_LEFT) | (1 << GPIO_RIGHT) | (1 << GPIO_DOWN) | (1 << GPIO_PAUSE),
        .mode = GPIO_MODE_INPUT
    };
    gpio_config(&g);

    bool paused = false;
    while (true) {
        if (gpio_get_level(GPIO_UP) == 0) {
            direction = DIR_UP;
        } else if (gpio_get_level(GPIO_LEFT) == 0) {
            direction = DIR_LEFT;
        } else if (gpio_get_level(GPIO_RIGHT) == 0) {
            direction = DIR_RIGHT;
        } else if (gpio_get_level(GPIO_DOWN) == 0) {
            direction = DIR_DOWN;
        }

        if (gpio_get_level(GPIO_PAUSE) == 0) {
            paused = !paused;
        }

        if (paused)
            goto delay;

        // move head
        switch (direction) {
        case DIR_UP:
            y_pos[len - 1] -= 1;
            break;
        case DIR_LEFT:
            x_pos[len - 1] -= 1;
            break;
        case DIR_RIGHT:
            x_pos[len - 1] += 1;
            break;
        case DIR_DOWN:
            y_pos[len - 1] += 1;
            break;
        }

        if (x_pos[len - 1] > 31)
            x_pos[len - 1] = 0;
        if (y_pos[len - 1] > 15)
            y_pos[len - 1] = 0;

        playfield[y_pos[len - 1] * 32 + x_pos[len - 1]] = 1;

        // delete tail
        if (y_pos[len - 1] == apple_y && x_pos[len - 1] == apple_x) {
            x_pos[len] = apple_x;
            y_pos[len] = apple_y;
            apple_x = rand() % 32;
            apple_y = rand() % 16;
            playfield[apple_y * 32 + apple_x] = 1;
            len++;
        } else {
            playfield[y_pos[0] * 32 + x_pos[0]] = 0;

            for (uint8_t i = 0; i < (len - 1); i++) {
                x_pos[i] = x_pos[i + 1];
                y_pos[i] = y_pos[i + 1];
            }
        }

        uint8_t *seg = screen;
        for (int y = 0; y < 8; y++) {
            for (int x = 0; x < 64; x++) {
                uint8_t c1 = 0, c2 = 0;
                int     p = y * 64 + x / 2;
                c1 |= playfield[p];
                c1 |= playfield[p] << 1;
                c2 |= playfield[p];
                c2 |= playfield[p] << 1;

                c1 |= playfield[p] << 2;
                c1 |= playfield[p] << 3;
                c2 |= playfield[p] << 2;
                c2 |= playfield[p] << 3;

                p += 32;
                c1 |= playfield[p] << 4;
                c1 |= playfield[p] << 5;
                c2 |= playfield[p] << 4;
                c2 |= playfield[p] << 5;

                c1 |= playfield[p] << 6;
                c1 |= playfield[p] << 7;
                c2 |= playfield[p] << 6;
                c2 |= playfield[p] << 7;
                *seg++ = c1;
                *seg++ = c2;
            }
        }

        ESP_ERROR_CHECK(esp_lcd_panel_draw_bitmap(panel_handle, 0, 0, 128, 64, screen));

    delay:
        vTaskDelay(3);
    }
}
