// SPDX-License-Identifier: GPL-3.0-only
#include <freertos/FreeRTOS.h>
#include <freertos/timers.h>

#include <esp_log.h>
#include <usb/hid_host.h>
#include <usb/usb_host.h>

#include "defs.h"
#include "hid.h"
#include "usb.h"

static QueueHandle_t s_hid_driver_event_queue = NULL;

void usb_task2(void *arg)
{
    struct hid_driver_event driver_event;
    while (true) {
        if (xQueueReceive(s_hid_driver_event_queue, &driver_event, portMAX_DELAY) == pdTRUE)
            usb_hid_handle_driver_event(driver_event.handle, driver_event.event, driver_event.arg);
    }
}

static void hid_queue_driver_event(
    hid_host_device_handle_t      hid_device_handle,
    const hid_host_driver_event_t event,
    void                         *arg)
{
    struct hid_driver_event driver_event = {
        .handle = hid_device_handle,
        .event = event,
        .arg = arg
    };
    xQueueSend(s_hid_driver_event_queue, &driver_event, 0);
}

void usb_task(void *arg)
{
    int res = ESP_ERR_NO_MEM;
    s_hid_driver_event_queue = xQueueCreate(8, sizeof(struct hid_driver_event));
    if (s_hid_driver_event_queue == NULL)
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
        .callback = hid_queue_driver_event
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
