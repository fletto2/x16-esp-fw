#include <esp_log.h>
#include <usb/hid_host.h>
#include <usb/usb_host.h>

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
        ESP_LOG_BUFFER_HEX_LEVEL("usb", buf, 8, ESP_LOG_ERROR);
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
        // ESP_ERROR_CHECK(hid_class_request_set_protocol(hid_device_handle, HID_REPORT_PROTOCOL_BOOT));
        // ESP_ERROR_CHECK(hid_class_request_set_idle(hid_device_handle, 0, 0));
        ESP_ERROR_CHECK(hid_host_device_start(hid_device_handle));
        break;
    }
    default:
        break;
    }
}

void usb_task(void *arg)
{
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
