// SPDX-License-Identifier: GPL-3.0-only
// NimBLE host setup, scanning, pairing and bond bookkeeping for BLE HID
// devices. A background passive scan reconnects bonded devices that advertise;
// connects run one at a time on the "BLE Connect" task.
#include <string.h>

#include <esp_hidh.h>
#include <esp_log.h>
#include <esp_random.h>
#include <nvs.h>

#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"

#include "ble.h"
#include "config.h"
#include "defs.h"

#define HID_SVC_UUID16      0x1812
#define APPEARANCE_HID_MIN  0x03C0 // ..0x03CF, kbd 0x03C1, mouse 0x03C2
#define APPEARANCE_HID_MAX  0x03CF
// device names by address; the bond store keeps no names
#define NAME_NVS_NS         "blenames"

void ble_store_config_init(void);

static SemaphoreHandle_t s_lock;
static QueueHandle_t     s_connect_q;
static volatile bool     s_started;     // ble_init() done
static volatile bool     s_synced;
static volatile bool     s_user_scan;   // scan from the menu
static volatile bool     s_busy;        // connect in progress

static struct ble_dev_entry s_scan[BLE_MAX_SCAN];
static size_t               s_scan_n;

static uint8_t s_conn_addr[BLE_MAX_BONDS][6];
static size_t  s_conn_n;

static volatile ble_pair_state_t s_pair_state = BLE_PAIR_IDLE;
static volatile uint32_t         s_passkey;

static int  gap_disc_event(struct ble_gap_event *event, void *arg);
static void bg_scan_start(void);

// s_lock held
static bool is_connected_locked(const uint8_t addr[6])
{
    for (size_t i = 0; i < s_conn_n; i++)
        if (memcmp(s_conn_addr[i], addr, 6) == 0)
            return true;
    return false;
}

// the list changes in the NimBLE host task
static bool is_connected(const uint8_t addr[6])
{
    bool res;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    res = is_connected_locked(addr);
    xSemaphoreGive(s_lock);
    return res;
}

// NVS key: the address as 12 hex digits, most significant byte first
static void addr_key(const uint8_t addr[6], char key[13])
{
    snprintf(key, 13, "%02x%02x%02x%02x%02x%02x",
        addr[5], addr[4], addr[3], addr[2], addr[1], addr[0]);
}

static void name_load(const uint8_t addr[6], char *name, size_t len)
{
    nvs_handle_t nvs;
    char         key[13];

    name[0] = 0;
    if (nvs_open(NAME_NVS_NS, NVS_READONLY, &nvs) != ESP_OK)
        return;
    addr_key(addr, key);
    if (nvs_get_str(nvs, key, name, &len) != ESP_OK)
        name[0] = 0;
    nvs_close(nvs);
}

static void name_store(const uint8_t addr[6], const char *name)
{
    nvs_handle_t nvs;
    char         key[13];

    if (name == NULL || name[0] == 0 || nvs_open(NAME_NVS_NS, NVS_READWRITE, &nvs) != ESP_OK)
        return;
    addr_key(addr, key);
    nvs_set_str(nvs, key, name);
    nvs_commit(nvs);
    nvs_close(nvs);
}

// discovery

static void disc_params(struct ble_gap_disc_params *p, bool user)
{
    memset(p, 0, sizeof(*p));
    // menu scan: active (names come in scan responses), 30 of 50 ms.
    // background: passive, 20 of 160 ms, low duty so wifi still works.
    // Units are 0.625 ms.
    p->passive = user ? 0 : 1;
    p->itvl = user ? 0x0050 : 0x0100;
    p->window = user ? 0x0030 : 0x0020;
    p->filter_duplicates = 1;
}

static void bg_scan_start(void)
{
    struct ble_gap_disc_params p;
    ble_addr_t                 peers[BLE_MAX_BONDS];
    int                        n = 0;
    int                        rc;

    if (!s_synced || s_user_scan || s_busy || ble_gap_disc_active()) {
        LOG_IF(ble, "bg scan not started: synced %d user %d busy %d active %d",
            (int)s_synced, (int)s_user_scan, (int)s_busy, ble_gap_disc_active());
        return;
    }
    if (ble_store_util_bonded_peers(peers, &n, BLE_MAX_BONDS) != 0 || n == 0)
        return;
    if ((size_t)n <= s_conn_n)
        return;

    disc_params(&p, false);
    rc = ble_gap_disc(BLE_OWN_ADDR_PUBLIC, BLE_HS_FOREVER, &p, gap_disc_event, (void *)0);
    LOG_IF(ble, "bg scan for %d bonded, %u connected: rc %d", n, (unsigned)s_conn_n, rc);
}

static void user_scan_result(const struct ble_gap_disc_desc *d)
{
    struct ble_hs_adv_fields f;
    bool                     hid = false;
    size_t                   i;

    if (ble_hs_adv_parse_fields(&f, d->data, d->length_data) != 0)
        return;

    for (int u = 0; u < f.num_uuids16; u++)
        if (ble_uuid_u16(&f.uuids16[u].u) == HID_SVC_UUID16)
            hid = true;
    if (f.appearance_is_present && f.appearance >= APPEARANCE_HID_MIN && f.appearance <= APPEARANCE_HID_MAX)
        hid = true;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (i = 0; i < s_scan_n; i++)
        if (memcmp(s_scan[i].addr, d->addr.val, 6) == 0)
            break;

    // scan response has the name but no HID uuid
    if (i == s_scan_n && hid && s_scan_n < BLE_MAX_SCAN) {
        memset(&s_scan[i], 0, sizeof(s_scan[i]));
        memcpy(s_scan[i].addr, d->addr.val, 6);
        s_scan[i].addr_type = d->addr.type;
        s_scan_n++;
    }
    if (i < s_scan_n) {
        s_scan[i].rssi = d->rssi;
        if (f.appearance_is_present)
            s_scan[i].appearance = f.appearance;
        if (f.name != NULL && f.name_len > 0) {
            size_t len = f.name_len < BLE_NAME_LEN - 1 ? f.name_len : BLE_NAME_LEN - 1;
            memcpy(s_scan[i].name, f.name, len);
            s_scan[i].name[len] = 0;
        }
        s_scan[i].connected = is_connected_locked(d->addr.val);
    }
    xSemaphoreGive(s_lock);
}

static void bg_scan_result(const struct ble_gap_disc_desc *d)
{
    ble_addr_t           peers[BLE_MAX_BONDS];
    int                  n = 0;
    struct ble_dev_entry e;

    if (ble_store_util_bonded_peers(peers, &n, BLE_MAX_BONDS) != 0)
        return;
    for (int i = 0; i < n; i++) {
        // static/public addresses only, no RPA resolution
        if (ble_addr_cmp(&peers[i], &d->addr) != 0 || is_connected(d->addr.val))
            continue;
        memset(&e, 0, sizeof(e));
        memcpy(e.addr, d->addr.val, 6);
        e.addr_type = d->addr.type;
        LOG_IF(ble, "bonded peer advertising (evt %d)", (int)d->event_type);
        // the scan restarts in connect_task once the connect is over
        if (xQueueSend(s_connect_q, &e, 0) == pdTRUE)
            ble_gap_disc_cancel();
        return;
    }
}

// arg is non-NULL for the menu scan, NULL for the background scan
static int gap_disc_event(struct ble_gap_event *event, void *arg)
{
    bool user = arg != NULL;

    switch (event->type) {
    case BLE_GAP_EVENT_DISC:
        if (user)
            user_scan_result(&event->disc);
        else
            bg_scan_result(&event->disc);
        return 0;
    case BLE_GAP_EVENT_DISC_COMPLETE:
        if (user) {
            s_user_scan = false;
            bg_scan_start();
        }
        return 0;
    default:
        return 0;
    }
}

esp_err_t ble_scan_start(unsigned seconds)
{
    struct ble_gap_disc_params p;

    if (!s_started || !s_synced)
        return ESP_ERR_INVALID_STATE;
    if (ble_gap_disc_active())
        ble_gap_disc_cancel();

    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_scan_n = 0;
    xSemaphoreGive(s_lock);

    disc_params(&p, true);
    s_user_scan = true;
    if (ble_gap_disc(BLE_OWN_ADDR_PUBLIC, seconds * 1000, &p, gap_disc_event, (void *)1) != 0) {
        s_user_scan = false;
        bg_scan_start();
        return ESP_FAIL;
    }
    return ESP_OK;
}

bool ble_scanning(void)
{
    return s_user_scan;
}

size_t ble_scan_results(struct ble_dev_entry *out, size_t max)
{
    size_t n;

    if (!s_started)
        return 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    n = s_scan_n < max ? s_scan_n : max;
    memcpy(out, s_scan, n * sizeof(*out));
    xSemaphoreGive(s_lock);
    return n;
}

// pairing

// log hook from components/esp_hid
bool esp_hidh_nimble_log_enabled(void)
{
    return g_config.log.ble;
}

// passkey hook from components/esp_hid, shown here, typed on the device
void esp_hidh_nimble_passkey_action(uint16_t conn_handle, const struct ble_gap_passkey_params *params)
{
    struct ble_sm_io pk = { .action = params->action };

    LOG_IF(ble, "passkey action %d", (int)params->action);

    if (params->action == BLE_SM_IOACT_DISP) {
        // six digits, as the user types them on the keyboard
        pk.passkey = esp_random() % 1000000;
        s_passkey = pk.passkey;
        s_pair_state = BLE_PAIR_PASSKEY;
    } else if (params->action == BLE_SM_IOACT_NUMCMP) {
        // not expected with DISPLAY_ONLY; there is no way to confirm it here
        pk.numcmp_accept = 1;
    } else {
        return;
    }
    ble_sm_inject_io(conn_handle, &pk);
}

static void connect_task(void *arg)
{
    struct ble_dev_entry e;

    while (true) {
        if (xQueueReceive(s_connect_q, &e, portMAX_DELAY) != pdTRUE)
            continue;
        if (is_connected(e.addr)) {
            // a pairing screen waits for an outcome: it is already there
            if (s_pair_state == BLE_PAIR_CONNECTING)
                s_pair_state = BLE_PAIR_DONE;
            continue;
        }

        s_busy = true;
        if (ble_gap_disc_active() && !s_user_scan)
            ble_gap_disc_cancel();

        // connect + pair + discovery; every step times out in nimble_hidh.c
        LOG_IF(ble, "connecting %02x:%02x:%02x:%02x:%02x:%02x type %d",
            e.addr[5], e.addr[4], e.addr[3], e.addr[2], e.addr[1], e.addr[0], (int)e.addr_type);
        esp_hidh_dev_t *dev = esp_hidh_dev_open(e.addr, ESP_HID_TRANSPORT_BLE, e.addr_type);
        if (dev != NULL) {
            LOG_IF(ble, "connect ok");
        } else {
            LOG(ble, "connect failed");
        }
        if (s_pair_state == BLE_PAIR_CONNECTING || s_pair_state == BLE_PAIR_PASSKEY)
            s_pair_state = dev != NULL ? BLE_PAIR_DONE : BLE_PAIR_FAILED;
        if (dev != NULL && e.name[0] != 0)
            name_store(e.addr, e.name);

        s_busy = false;
        bg_scan_start();
    }
}

esp_err_t ble_pair(const struct ble_dev_entry *dev)
{
    if (!s_started || !s_synced)
        return ESP_ERR_INVALID_STATE;
    if (ble_gap_disc_active())
        ble_gap_disc_cancel();
    s_user_scan = false;
    s_pair_state = BLE_PAIR_CONNECTING;
    if (xQueueSend(s_connect_q, dev, 0) != pdTRUE) {
        s_pair_state = BLE_PAIR_FAILED;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

ble_pair_state_t ble_pair_state(uint32_t *passkey)
{
    if (passkey != NULL)
        *passkey = s_passkey;
    return s_pair_state;
}

// bonds

size_t ble_bonded(struct ble_dev_entry *out, size_t max)
{
    ble_addr_t peers[BLE_MAX_BONDS];
    int        n = 0;
    size_t     cnt = 0;

    if (!s_started || ble_store_util_bonded_peers(peers, &n, BLE_MAX_BONDS) != 0)
        return 0;
    for (int i = 0; i < n && cnt < max; i++, cnt++) {
        memset(&out[cnt], 0, sizeof(out[cnt]));
        memcpy(out[cnt].addr, peers[i].val, 6);
        out[cnt].addr_type = peers[i].type;
        out[cnt].connected = is_connected(peers[i].val);
        name_load(peers[i].val, out[cnt].name, BLE_NAME_LEN);
    }
    return cnt;
}

void ble_forget_all(void)
{
    nvs_handle_t nvs;

    if (!s_started)
        return;
    if (ble_gap_disc_active())
        ble_gap_disc_cancel();
    ble_store_clear();
    if (nvs_open(NAME_NVS_NS, NVS_READWRITE, &nvs) == ESP_OK) {
        nvs_erase_all(nvs);
        nvs_commit(nvs);
        nvs_close(nvs);
    }
}

void ble_note_connected(const uint8_t addr[6], bool connected, const char *name)
{
    if (!s_started)
        return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    size_t i;
    for (i = 0; i < s_conn_n; i++)
        if (memcmp(s_conn_addr[i], addr, 6) == 0)
            break;
    if (connected && i == s_conn_n && s_conn_n < BLE_MAX_BONDS)
        memcpy(s_conn_addr[s_conn_n++], addr, 6);
    else if (!connected && i < s_conn_n)
        memmove(s_conn_addr[i], s_conn_addr[i + 1], (--s_conn_n - i) * 6);
    xSemaphoreGive(s_lock);

    if (connected)
        name_store(addr, name);
    else
        bg_scan_start();
}

// host

static void on_sync(void)
{
    ble_hs_util_ensure_addr(0);
    s_synced = true;
    bg_scan_start();
}

static void on_reset(int reason)
{
    s_synced = false;
    LOG(ble, "host reset, reason %d", reason);
}

static void host_task(void *arg)
{
    nimble_port_run();
    nimble_port_freertos_deinit();
}

void ble_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    s_connect_q = xQueueCreate(4, sizeof(struct ble_dev_entry));

    if (nimble_port_init() != ESP_OK) {
        LOG(ble, "nimble_port_init failed; Bluetooth disabled");
        return;
    }
    ble_hid_init();

    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.reset_cb = on_reset;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
    // the passkey is shown in the menu and typed on the keyboard
    ble_hs_cfg.sm_io_cap = BLE_HS_IO_DISPLAY_ONLY;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_mitm = 1;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_store_config_init();

    // esp_hidh_dev_open() blocks on GATT callbacks that the NimBLE host task
    // delivers, so it cannot run from a GAP event there
    xTaskCreate(connect_task, "BLE Connect", 4096, NULL, 2, NULL);
    s_started = true;
    nimble_port_freertos_init(host_task);
}
