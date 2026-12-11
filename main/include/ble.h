// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <esp_err.h>

// BLE HID host (keyboards / mice). The S3 is LE only, no Classic devices.

// scan results kept, bonds listed and connected at once, name incl. NUL
#define BLE_MAX_SCAN   12
#define BLE_MAX_BONDS  8
#define BLE_NAME_LEN   24

struct ble_dev_entry {
    uint8_t  addr[6]; // little-endian, as NimBLE stores it
    uint8_t  addr_type;
    uint16_t appearance;
    int8_t   rssi;
    bool     connected;
    char     name[BLE_NAME_LEN];
};

typedef enum {
    BLE_PAIR_IDLE,
    BLE_PAIR_CONNECTING,
    BLE_PAIR_PASSKEY, // type the passkey (then Enter) on the device
    BLE_PAIR_DONE,
    BLE_PAIR_FAILED,
} ble_pair_state_t;

// Starts NimBLE and the connect task. On failure Bluetooth stays off and the
// other calls return ESP_ERR_INVALID_STATE or nothing.
void ble_init(void);

// Discovery of advertising HID devices; results accumulate until the next
// start. ESP_ERR_INVALID_STATE before the host has synced, ESP_FAIL if NimBLE
// refuses the scan.
esp_err_t ble_scan_start(unsigned seconds);
bool      ble_scanning(void);
// copies up to `max` results, returns the count
size_t    ble_scan_results(struct ble_dev_entry *out, size_t max);

// Pair + connect (async). Progress / passkey via ble_pair_state().
// ESP_ERR_INVALID_STATE before sync, ESP_ERR_NO_MEM if the connect queue
// (4 entries) is full.
esp_err_t        ble_pair(const struct ble_dev_entry *dev);
ble_pair_state_t ble_pair_state(uint32_t *passkey);

// Bonded devices (connected flag filled in), and forgetting all of them.
// ble_forget_all() clears bonds and stored names; it does not disconnect.
size_t ble_bonded(struct ble_dev_entry *out, size_t max);
void   ble_forget_all(void);

// Called by the HID glue when a device connects / disconnects.
void ble_note_connected(const uint8_t addr[6], bool connected, const char *name);

// ble_hid.c: registers the HID host with esp_hid; called by ble_init()
void ble_hid_init(void);
