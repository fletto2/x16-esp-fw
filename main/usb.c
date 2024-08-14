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

const uint8_t KEY_PRESS_CODE[0xe8] = {
    0, 0, 0, 0, 0x1f, 0x32, 0x30, 0x21, 0x13, 0x22, 0x23, 0x24, 0x18, 0x25, 0x26, 0x27, 0x34,
    0x33, 0x19, 0x1a, 0x11, 0x14, 0x20, 0x15, 0x17, 0x31, 0x12, 0x2f, 0x16, 0x2e, 0x2, 0x3,
    0x4, 0x5, 0x6, 0x7, 0x8, 0x9, 0xa, 0xb, 0x2b, 0x6e, 0xf, 0x10, 0x3d, 0xc, 0xd, 0x1b, 0x1c,
    0x31, 0, 0x28, 0x29, 0x1, 0x35, 0x36, 0x37, 0x1e, 0x70, 0x71, 0x72, 0x73, 0x74, 0x75, 0x76,
    0x77, 0x78, 0x79, 0x7a, 0x7b, 0x7c, 0x7d, 0x7e, 0x4b, 0x50, 0x55, 0x4c, 0x51, 0x56, 0x59,
    0x4f, 0x54, 0x53, 0x5a, 0x5f, 0x64, 0x69, 0x57, 0x6c, 0x5d, 0x62, 0x67, 0x5c, 0x61, 0x66,
    0x5b, 0x60, 0x65, 0x63, 0x68,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0x3a, 0x2c, 0x3c, 0, 0x40, 0x39, 0x3e, 0
};

const uint8_t KB_LIGHTS_MAP[] = {
    0b000, 0b100, 0b001, 0b101, 0b010, 0b110, 0b011, 0b111
};

static int                      s_key_state = KEY_STATE_NONE;
static int                      s_repeat_key = 0;
static TimerHandle_t            s_key_timer;
static uint8_t                  s_keys[6];
static uint8_t                  s_last_mods = 0;
static hid_host_device_handle_t s_kb_handle = NULL;
static QueueHandle_t            s_cb_queue = NULL;

static void key_press(uint8_t key)
{
    if (key > 0xe7)
        return;
    uint8_t tl_key = KEY_PRESS_CODE[key];
    if (tl_key != 0)
        xQueueSend(g_key_queue, &tl_key, 3);
}

static void key_release(uint8_t key)
{
    if (key > 0xe7)
        return;
    uint8_t tl_key = KEY_PRESS_CODE[key] + 0x80;
    if (tl_key != 0x80)
        xQueueSend(g_key_queue, &tl_key, 3);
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

static void hid_handle_kb_report(
    uint8_t *buf,
    size_t   len)
{
    if (buf[0] != s_last_mods) {
        uint8_t chgd_mods = buf[0] ^ s_last_mods;
        for (int i = 0; i < 8; i++) {
            if ((chgd_mods & (1 << i)) == 0)
                continue;

            if (buf[0] & (1 << i)) {
                key_press(0xe0 + i);
            } else {
                key_release(0xe0 + i);
            }
        }

        s_last_mods = buf[0];
    }

    for (int i = 0; i < 6; i++) {
        uint8_t *key = &s_keys[i];
        uint8_t  code = buf[2 + i];
        if (code == 0) {
            if (*key != 0) {
                key_release(*key);
                *key = 0;
            }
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
}

static void hid_handle_mouse_report(
    uint8_t *buf,
    size_t   len)
{
    g_mouse_evt[g_cur_mouse_evt].bt = buf[0] | (1 << 3);
    g_mouse_evt[g_cur_mouse_evt].x += (int8_t)buf[1];
    g_mouse_evt[g_cur_mouse_evt].y += (int8_t)buf[2];
    g_mouse_evt[g_cur_mouse_evt].w += -(int8_t)buf[3];
}

static void hid_iface_cb(
    hid_host_device_handle_t         hid_device_handle,
    const hid_host_interface_event_t event,
    void                            *arg)
{
    uint8_t               buf[8] __aligned(4);
    size_t                len;
    hid_host_dev_params_t dev_params;
    hid_host_device_get_params(hid_device_handle, &dev_params);

    switch (event) {
    case HID_HOST_INTERFACE_EVENT_INPUT_REPORT:
        if (dev_params.sub_class == HID_SUBCLASS_BOOT_INTERFACE) {
            if (dev_params.proto == HID_PROTOCOL_KEYBOARD) {
                if (hid_host_device_get_raw_input_report_data(
                        hid_device_handle,
                        buf,
                        8,
                        &len)
                    != ESP_OK)
                    return;
                hid_handle_kb_report(buf, len);
                return;
            } else if (dev_params.proto == HID_PROTOCOL_MOUSE) {
                if (hid_host_device_get_raw_input_report_data(
                        hid_device_handle,
                        buf,
                        4,
                        &len)
                    != ESP_OK)
                    return;
                hid_handle_mouse_report(buf, len);
                return;
            }
        }
        LOG_IF(usb, "unhandled input report, sub class %u, proto %u",
            (unsigned)dev_params.sub_class, (unsigned)dev_params.proto);
        break;
    case HID_HOST_INTERFACE_EVENT_DISCONNECTED:
        hid_host_device_close(hid_device_handle);
        LOG_IF(usb, "device disconnected");
        s_kb_handle = NULL;
        xTimerStop(s_key_timer, portMAX_DELAY);
        for (int i = 0; i < 6; i++) {
            if (s_keys[i] != 0) {
                key_release(s_keys[i]);
            }
        }
        for (int i = 0; i < 8; i++) {
            if ((s_last_mods & (1 << i)) != 0) {
                key_release(0xe0 + i);
            }
        }
        g_mouse_evt[0].bt = 0;
        g_mouse_evt[1].bt = 0;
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
    struct hid_cb_event cb_evt = {
        .handle = hid_device_handle,
        .event = event,
        .arg = arg
    };
    xQueueSend(s_cb_queue, &cb_evt, 0);
}

static void hid_handle_cb(
    hid_host_device_handle_t      hid_device_handle,
    const hid_host_driver_event_t event,
    void                         *arg)
{
    hid_host_dev_params_t dev_params;
    hid_host_device_get_params(hid_device_handle, &dev_params);

    switch (event) {
    case HID_HOST_DRIVER_EVENT_CONNECTED: {
        LOG_IF(usb, "device connected, interface %u, subclass %u, proto %u",
            dev_params.iface_num, dev_params.sub_class, dev_params.proto);
        if (dev_params.sub_class == HID_SUBCLASS_BOOT_INTERFACE) {
            hid_host_device_config_t dev_config = {
                .callback = hid_iface_cb,
            };
            hid_host_device_open(hid_device_handle, &dev_config);
            hid_class_request_set_protocol(hid_device_handle, HID_REPORT_PROTOCOL_BOOT);
            hid_host_device_start(hid_device_handle);

            if (dev_params.proto == HID_PROTOCOL_KEYBOARD)
                s_kb_handle = hid_device_handle;
        }
        break;
    }
    default:
        break;
    }
}

void usb_task2(void *arg)
{
    struct hid_cb_event hid_cb;
    while (true) {
        uint8_t kb_lights;

        if (xQueueReceive(s_cb_queue, &hid_cb, 0) == pdTRUE)
            hid_handle_cb(hid_cb.handle, hid_cb.event, hid_cb.arg);

        if (s_kb_handle != NULL
            && xQueueReceive(g_kb_light_queue, &kb_lights, 0) == pdTRUE) {
            LOG_IF(usb, "set lights %x", kb_lights);
            hid_class_request_set_report(s_kb_handle, 2, 0, (uint8_t *)(KB_LIGHTS_MAP + kb_lights), 1);
        }
        vTaskDelay(10);
    }
}

void usb_task(void *arg)
{
    int res = ESP_FAIL;
    // FIXME: check for NULL ptrs
    g_key_queue = xQueueCreate(128, 1);
    g_kb_light_queue = xQueueCreate(2, 1);
    s_cb_queue = xQueueCreate(8, sizeof(struct hid_cb_event));
    s_key_timer = xTimerCreate("", 1, pdFALSE, NULL, key_timer_callback);
    if (g_key_queue == 0 || g_kb_light_queue == 0 || s_cb_queue == 0 || s_key_timer == NULL)
        goto fail1;

    xTaskCreate(usb_task2, "USB2", 8192, NULL, 2, NULL);

    usb_host_config_t usb_host_config = {
        .skip_phy_setup = false,
        .intr_flags = ESP_INTR_FLAG_LEVEL1,
        .enum_filter_cb = NULL
    };
    res = usb_host_install(&usb_host_config);
    if (res != ESP_OK)
        goto fail1;

    hid_host_driver_config_t hid_host_config = {
        .create_background_task = true,
        .task_priority = 3,
        .stack_size = 8192,
        .core_id = tskNO_AFFINITY,
        .callback = hid_driver_cb
    };
    res = hid_host_install(&hid_host_config);
    if (res != ESP_OK)
        goto fail2;

    while (true) {
        uint32_t event;
        usb_host_lib_handle_events(portMAX_DELAY, &event);
    }

fail2:
    usb_host_uninstall();
fail1:
    LOG(usb, "failed to initialize: %s", esp_err_to_name(res));
    vTaskDelete(NULL);
}
