// SPDX-License-Identifier: GPL-3.0-only
// esp_hidh (BLE) to struct hid, same boot_kb/boot_mouse path as USB. Keyboard
// reports are taken as the boot layout; mouse reports are remapped to it from
// the report descriptor.
#include <string.h>

#include <esp_hidh.h>
#include <esp_log.h>

#include "ble.h"
#include "config.h"
#include "defs.h"
#include "hid.h"

// BLE HID devices open at once; a further one is closed again
#define MAX_CTX 3

// mouse field position in the input report
struct mouse_field {
    uint16_t bit;
    uint8_t  size;
    bool     present;
};

struct mouse_layout {
    struct mouse_field buttons, x, y, wheel;
};

// static, never freed: hid.c can still call set_report after a close.
// A close detaches the slot from its struct hid (host_data = NULL), so a
// late call cannot reach the device that reuses the slot.
struct ble_hid_ctx {
    bool                in_use;
    bool                closed;
    esp_hidh_dev_t     *dev;
    uint8_t             addr[6];
    struct hid         *kb;
    struct hid         *mouse;
    bool                kb_out;
    uint8_t             kb_out_map, kb_out_id;
    uint8_t             mouse_id;
    struct mouse_layout ml;
};

static struct ble_hid_ctx s_ctx[MAX_CTX];

static struct ble_hid_ctx *ctx_for(esp_hidh_dev_t *dev)
{
    for (int i = 0; i < MAX_CTX; i++)
        if (s_ctx[i].in_use && s_ctx[i].dev == dev)
            return &s_ctx[i];
    return NULL;
}

// report descriptor

static uint32_t item_u(const uint8_t *p, int n)
{
    uint32_t v = 0;
    for (int i = n - 1; i >= 0; i--)
        v = (v << 8) | p[i];
    return v;
}

// Finds the button/X/Y/wheel fields of report want_id. Bit offsets exclude
// the report ID byte, which esp_hidh does not pass on. Only the first 8
// Usage items per main item are kept; enough for mice.
static void parse_mouse_layout(const uint8_t *d, size_t len, uint8_t want_id, struct mouse_layout *ml)
{
    uint16_t page = 0, usages[8];
    uint32_t umin = 0, umax = 0, rsize = 0, rcount = 0;
    uint8_t  nusage = 0, id = 0;
    bool     have_range = false;
    uint16_t bit = 0; // offset within the wanted report

    memset(ml, 0, sizeof(*ml));
    for (size_t i = 0; i < len;) {
        uint8_t b = d[i++];
        if (b == 0xFE) { // long item: skip
            if (i + 1 < len)
                i += 2 + d[i];
            continue;
        }
        int      n = (b & 3) == 3 ? 4 : (b & 3);
        uint8_t  type = (b >> 2) & 3, tag = b >> 4;
        uint32_t v = i + n <= len ? item_u(d + i, n) : 0;
        i += n;

        if (type == 1) { // global
            if (tag == 0)
                page = (uint16_t)v;
            else if (tag == 7)
                rsize = v;
            else if (tag == 8)
                id = (uint8_t)v;
            else if (tag == 9)
                rcount = v;
        } else if (type == 2) { // local
            if (tag == 0 && nusage < 8)
                usages[nusage++] = (uint16_t)v;
            else if (tag == 1) {
                umin = v;
                have_range = true;
            } else if (tag == 2)
                umax = v;
        } else if (type == 0) { // main
            if (tag == 8 && id == want_id) { // Input
                bool constant = v & 1;
                for (uint32_t k = 0; k < rcount; k++) {
                    uint32_t u = k < nusage ? usages[k]
                        : have_range ? (umin + k <= umax ? umin + k : umax)
                        : nusage ? usages[nusage - 1] : 0;
                    uint16_t at = bit + k * rsize;
                    if (constant)
                        continue;
                    // page 0x09 Button; page 0x01 Generic Desktop: 0x30 X,
                    // 0x31 Y, 0x38 Wheel. Buttons beyond 8 are dropped.
                    if (page == 0x09 && !ml->buttons.present) {
                        ml->buttons = (struct mouse_field) { at, (uint8_t)(rcount * rsize > 8 ? 8 : rcount * rsize), true };
                    } else if (page == 0x01 && u == 0x30 && !ml->x.present) {
                        ml->x = (struct mouse_field) { at, (uint8_t)rsize, true };
                    } else if (page == 0x01 && u == 0x31 && !ml->y.present) {
                        ml->y = (struct mouse_field) { at, (uint8_t)rsize, true };
                    } else if (page == 0x01 && u == 0x38 && !ml->wheel.present) {
                        ml->wheel = (struct mouse_field) { at, (uint8_t)rsize, true };
                    }
                }
                bit += rsize * rcount;
            }
            nusage = 0;
            have_range = false;
        }
    }
}

// Field value, sign-extended if `sign`. 0 if absent, wider than 16 bits, or
// past the end of the report.
static int32_t get_field(const uint8_t *data, size_t len, const struct mouse_field *f, bool sign)
{
    uint32_t v = 0;

    if (!f->present || f->size == 0 || f->size > 16)
        return 0;
    for (int b = 0; b < f->size; b++) {
        size_t bit = f->bit + b;
        if (bit / 8 >= len)
            return 0;
        v |= (uint32_t)((data[bit / 8] >> (bit % 8)) & 1) << b;
    }
    if (sign && (v & (1u << (f->size - 1))))
        return (int32_t)(v | ~((1u << f->size) - 1));
    return (int32_t)v;
}

static uint8_t clamp8(int32_t v)
{
    return (uint8_t)(int8_t)(v > 127 ? 127 : v < -127 ? -127 : v);
}

// struct hid callbacks

static void ble_set_report(struct hid *h, uint8_t type, uint8_t id, uint8_t *rep, size_t len)
{
    struct ble_hid_ctx *c = h->host_data;

    if (c == NULL || c->closed || !c->kb_out || type != ESP_HID_REPORT_TYPE_OUTPUT)
        return;
    esp_hidh_dev_output_set(c->dev, c->kb_out_map, c->kb_out_id, rep, len);
}

static struct hid *new_hid(struct ble_hid_ctx *c, bool keyboard)
{
    struct hid      *h = calloc(1, sizeof(struct hid));
    struct hid_event ev = { .event = HID_EVENT_REGISTER_DEVICE };

    if (h == NULL)
        return NULL;
    if (!(keyboard ? boot_kb_init(h) : boot_mouse_init(h))) {
        free(h);
        return NULL;
    }
    h->set_report = ble_set_report;
    h->host_data = c;
    ev.arg = h;
    xQueueSend(g_hid_event_queue, &ev, portMAX_DELAY);
    return h;
}

static void drop_hid(struct hid *h)
{
    struct hid_event ev = { .event = HID_EVENT_UNREGISTER_DEVICE, .arg = h };

    if (h == NULL)
        return;
    h->host_data = NULL;
    h->remove(h);
    xQueueSend(g_hid_event_queue, &ev, portMAX_DELAY);
}

// esp_hidh events

static void on_open(esp_hidh_dev_t *dev)
{
    struct ble_hid_ctx    *c = NULL;
    size_t                 nrep = 0, nmap = 0;
    esp_hid_report_item_t *reps = NULL;
    esp_hid_raw_report_map_t *maps = NULL;
    bool                   want_kb = false, want_mouse = false;
    uint8_t                mouse_map = 0;

    for (int i = 0; i < MAX_CTX; i++)
        if (!s_ctx[i].in_use) {
            c = &s_ctx[i];
            break;
        }
    if (c == NULL) {
        LOG(ble, "too many BLE HID devices");
        esp_hidh_dev_close(dev);
        return;
    }
    memset(c, 0, sizeof(*c));
    c->in_use = true;
    c->dev = dev;
    memcpy(c->addr, esp_hidh_dev_bda_get(dev), 6);

    esp_hidh_dev_reports_get(dev, &nrep, &reps);
    for (size_t i = 0; i < nrep; i++) {
        if (reps[i].protocol_mode != ESP_HID_PROTOCOL_MODE_REPORT)
            continue;
        if (reps[i].usage == ESP_HID_USAGE_KEYBOARD && reps[i].report_type == ESP_HID_REPORT_TYPE_INPUT)
            want_kb = true;
        if (reps[i].usage == ESP_HID_USAGE_KEYBOARD && reps[i].report_type == ESP_HID_REPORT_TYPE_OUTPUT) {
            c->kb_out = true;
            c->kb_out_map = reps[i].map_index;
            c->kb_out_id = reps[i].report_id;
        }
        if (reps[i].usage == ESP_HID_USAGE_MOUSE && reps[i].report_type == ESP_HID_REPORT_TYPE_INPUT && !want_mouse) {
            want_mouse = true;
            c->mouse_id = reps[i].report_id;
            mouse_map = reps[i].map_index;
        }
    }
    free(reps);

    if (want_mouse) {
        esp_hidh_dev_report_maps_get(dev, &nmap, &maps);
        if (maps != NULL && mouse_map < nmap)
            parse_mouse_layout(maps[mouse_map].data, maps[mouse_map].len, c->mouse_id, &c->ml);
        if (!c->ml.x.present || !c->ml.y.present) {
            // no X/Y in the descriptor, assume the boot layout
            c->ml.buttons = (struct mouse_field) { 0, 8, true };
            c->ml.x = (struct mouse_field) { 8, 8, true };
            c->ml.y = (struct mouse_field) { 16, 8, true };
            c->ml.wheel = (struct mouse_field) { 24, 8, true };
        }
    }

    if (want_kb)
        c->kb = new_hid(c, true);
    if (want_mouse)
        c->mouse = new_hid(c, false);

    LOG_IF(ble, "opened %s (kb=%d mouse=%d)", esp_hidh_dev_name_get(dev) ?: "?", c->kb != NULL, c->mouse != NULL);
    ble_note_connected(c->addr, true, esp_hidh_dev_name_get(dev));
}

static void on_input(esp_hidh_dev_t *dev, const esp_hidh_event_data_t *p)
{
    struct ble_hid_ctx *c = ctx_for(dev);
    const uint8_t      *d = p->input.data;
    size_t              len = p->input.length;

    if (c == NULL || c->closed)
        return;

    if (p->input.usage == ESP_HID_USAGE_KEYBOARD && c->kb != NULL) {
        // boot layout (mods, reserved, 6 keys), 7 byte variant has no reserved byte
        uint8_t *r = c->kb->report_buf;
        memset(r, 0, 8);
        if (len == 7) {
            r[0] = d[0];
            memcpy(r + 2, d + 1, 6);
        } else {
            memcpy(r, d, len < 8 ? len : 8);
        }
        c->kb->handle_report(c->kb, 8);
    } else if (p->input.usage == ESP_HID_USAGE_MOUSE && c->mouse != NULL) {
        uint8_t *r = c->mouse->report_buf;
        r[0] = (uint8_t)get_field(d, len, &c->ml.buttons, false);
        r[1] = clamp8(get_field(d, len, &c->ml.x, true));
        r[2] = clamp8(get_field(d, len, &c->ml.y, true));
        r[3] = clamp8(get_field(d, len, &c->ml.wheel, true));
        c->mouse->handle_report(c->mouse, c->ml.wheel.present ? 4 : 3);
    }
}

static void on_close(esp_hidh_dev_t *dev)
{
    struct ble_hid_ctx *c = ctx_for(dev);

    LOG_IF(ble, "hid close, %s", c != NULL ? "known" : "unknown device");
    if (c != NULL) {
        c->closed = true;
        drop_hid(c->kb);
        drop_hid(c->mouse);
        c->kb = c->mouse = NULL;
        ble_note_connected(c->addr, false, NULL);
        c->in_use = false;
    }
    esp_hidh_dev_free(dev);
}

static void hidh_callback(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    esp_hidh_event_data_t *p = data;

    switch ((esp_hidh_event_t)id) {
    case ESP_HIDH_OPEN_EVENT:
        if (p->open.status == ESP_OK)
            on_open(p->open.dev);
        break;
    case ESP_HIDH_INPUT_EVENT:
        on_input(p->input.dev, p);
        break;
    case ESP_HIDH_CLOSE_EVENT:
        on_close(p->close.dev);
        break;
    default:
        break;
    }
}

void ble_hid_init(void)
{
    esp_hidh_config_t cfg = {
        .callback = hidh_callback,
        // stack of the esp_hidh event task that runs hidh_callback
        .event_stack_size = 4096,
        .callback_arg = NULL,
    };

    if (esp_hidh_init(&cfg) != ESP_OK)
        LOG(ble, "esp_hidh_init failed");
}
