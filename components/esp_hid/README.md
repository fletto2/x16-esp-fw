# esp_hid

Copy of the `esp_hid` component from ESP-IDF v5.5.1
(`components/esp_hid`), Copyright Espressif Systems, licensed under the
Apache License 2.0 (see the SPDX headers in each file). It overrides the IDF
component of the same name in this project's build.

All local changes are in `src/nimble_hidh.c`, the NimBLE HID host, and are
marked `calypso:`. The `test_apps` directory of the original is left out. The
upstream code blocks forever on lost GATT callbacks and asserts on GATT
errors, which hangs or resets the whole firmware when a keyboard misbehaves
or moves out of range.

Local changes:

- GATT waits time out (`WAIT_CB`, 35 s). NimBLE ends a GATT procedure itself
  after 30 s; the timeout only catches a callback that never arrives. After
  one timeout the rest of the open stops waiting and the open fails.
- No asserts on GATT errors during service, characteristic and descriptor
  discovery: the failing service or characteristic is skipped, or the open
  fails.
- Discovery is bounds-checked (`MAX_SVCS` 10, `MAX_CHRS` 20, `MAX_DSCS` 20).
  Upstream writes past its stack arrays on a device with more entries.
- Discovery counters are reset before each discovery step. Upstream never
  resets the service count, so the second device opened appends past the
  first one's results.
- Result arrays and callback arguments are static, so a callback that arrives
  after a timeout does not write into a stack frame that is gone.
- A read that ends with an ATT error wakes the waiting reader instead of
  leaving it blocked. A failed PnP ID read no longer reuses the previous
  string buffer.
- Writes and subscriptions that fail to start do not wait for a callback.
- The CONNECT event finds the device being opened through a pointer that
  `esp_ble_hidh_dev_open()` sets and clears under a mutex, so a failed
  connect is reported on it instead of dereferencing NULL, and an event that
  arrives after a timeout freed the device does not use it. A connect for an
  unknown device is terminated.
- After connecting, `esp_ble_hidh_dev_open()` starts link encryption
  (`ble_gap_security_initiate`) and waits up to 30 s for it, which leaves
  time to type a passkey. HID devices need an encrypted link and NimBLE does
  not pair on its own. A disconnect during the wait ends it.
- Passkey requests go to a weak hook, `esp_hidh_nimble_passkey_action()`,
  which the application overrides to show the passkey.
- On a repeat-pairing request the stale bond is deleted and pairing retried.
- `dev->connected` is set after discovery, so a later disconnect posts a
  CLOSE event.
- Optional connect/disconnect logging through a weak hook,
  `esp_hidh_nimble_log_enabled()`.
- A pending semaphore give left over from an earlier timed-out open is
  dropped before a new open.
