#include <freertos/FreeRTOS.h>
#include <freertos/timers.h>

#include <esp_log.h>
#include <usb/hid_host.h>
#include <usb/usb_host.h>

#include "defs.h"

#define KEY_REPEAT_DELAY pdMS_TO_TICKS(500)
#define KEY_REPEAT_SPEED pdMS_TO_TICKS(100)

#define KEY_STATE_NONE        0
#define KEY_STATE_WAIT_REPEAT 1
#define KEY_STATE_REPEAT      2

static int           s_key_state = KEY_STATE_NONE;
static int           s_repeat_key = 0;
static TimerHandle_t s_key_timer;
static uint8_t       s_keys[6];

static void key_press(uint8_t key)
{
    if (key >= 0x04 && key <= 0x1d) {
        printf("%c", key + 0x61 - 0x4);
    } else if (key == 0x28) {
        printf("\n");
    } else if (key == 0x2a) {
        printf("\b \b");
    } else if (key == 0x2c) {
        printf(" ");
    }
    fflush(stdout);
}

static void key_timer_callback(TimerHandle_t timer)
{
    if (s_key_state == KEY_STATE_WAIT_REPEAT) {
        s_key_state = KEY_STATE_REPEAT;
        xTimerChangePeriod(s_key_timer, KEY_REPEAT_SPEED, portMAX_DELAY);
        xTimerStart(s_key_timer, portMAX_DELAY);
        key_press(s_keys[s_repeat_key]);
    } else if (s_key_state == KEY_STATE_REPEAT) {
        xTimerStart(s_key_timer, portMAX_DELAY);
        key_press(s_keys[s_repeat_key]);
    }
}

static void hid_iface_cb(
    hid_host_device_handle_t         hid_device_handle,
    const hid_host_interface_event_t event,
    void                            *arg)
{
    uint8_t buf[8];
    size_t  len;

    switch (event) {
    case HID_HOST_INTERFACE_EVENT_INPUT_REPORT:
        ESP_ERROR_CHECK(hid_host_device_get_raw_input_report_data(
            hid_device_handle,
            buf,
            8,
            &len));
        //ESP_LOG_BUFFER_HEX_LEVEL("usb", buf, 8, ESP_LOG_ERROR);
        for (int i = 0; i < 6; i++) {
            uint8_t *key = &s_keys[i];
            uint8_t  code = buf[2 + i];
            if (code == 0) {
                *key = 0;
                if (s_repeat_key == i) {
                    s_key_state = KEY_STATE_NONE;
                    xTimerStop(s_key_timer, portMAX_DELAY);
                }
            } else if (*key != code) {
                s_repeat_key = i;
                s_key_state = KEY_STATE_WAIT_REPEAT;
                *key = code;
                xTimerChangePeriod(s_key_timer, KEY_REPEAT_DELAY, portMAX_DELAY);
                xTimerStart(s_key_timer, portMAX_DELAY);
                key_press(*key);
            }
        }
        break;
    case HID_HOST_INTERFACE_EVENT_DISCONNECTED:
        ESP_ERROR_CHECK(hid_host_device_close(hid_device_handle));
        break;
    case HID_HOST_INTERFACE_EVENT_TRANSFER_ERROR:
        break;
    default:
        break;
    }
}

static void hid_driver_cb(
    hid_host_device_handle_t      hid_device_handle,
    const hid_host_driver_event_t event,
    void                         *arg)
{
    switch (event) {
    case HID_HOST_DRIVER_EVENT_CONNECTED: {
        ESP_LOGE("usb", "HID_HOST_DRIVER_EVENT_CONNECTED");
        hid_host_device_config_t dev_config = {
            .callback = hid_iface_cb,
        };
        ESP_ERROR_CHECK(hid_host_device_open(hid_device_handle, &dev_config));
        ESP_ERROR_CHECK(hid_host_device_start(hid_device_handle));
        break;
    }
    default:
        break;
    }
}

void usb_task(void *arg)
{
    // FIXME: check for NULL ptrs
    g_key_queue = xQueueCreate(48, 1);
    s_key_timer = xTimerCreate("", 1, pdFALSE, NULL, key_timer_callback);

    usb_host_config_t usb_host_config = {
        .skip_phy_setup = false,
        .intr_flags = ESP_INTR_FLAG_LEVEL1,
        .enum_filter_cb = NULL
    };
    ESP_ERROR_CHECK(usb_host_install(&usb_host_config));

    hid_host_driver_config_t hid_host_config = {
        .create_background_task = true,
        .task_priority = 3,
        .stack_size = 16384,
        .core_id = 1,
        .callback = hid_driver_cb
    };
    ESP_ERROR_CHECK(hid_host_install(&hid_host_config));

    while (true) {
        uint32_t event;
        ESP_ERROR_CHECK(usb_host_lib_handle_events(portMAX_DELAY, &event));
    }
}
