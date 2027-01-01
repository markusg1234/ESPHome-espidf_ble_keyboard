/**
 * BLE HID Keyboard for ESPHome — Fixed Raw Advertising & YAML Passkey logic.
 */
#include "espidf_ble_keyboard.h"
#include "host_labels.h"
#include "esphome/core/application.h"
#include "esphome/core/log.h"
#include "esphome/core/hal.h"
#include "esphome/core/version.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_gatt_defs.h"
#include "esp_gatt_common_api.h"
#include "esp_bt_defs.h"
#include "esp_idf_version.h"
#include "nvs.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <span>
#include <vector>
#ifdef USE_BLE_KB_GOTO_ROUTE
#include "goto_route.h"
#endif

namespace esphome {
namespace espidf_ble_keyboard {

static const char *TAG = "espidf_ble_keyboard";
static EspidfBleKeyboard *s_instance = nullptr;
#define GATTS_APP_ID 0x55

// Forward declarations
static esp_err_t send_keyboard_input_report(uint16_t conn_id, const uint8_t *report, uint16_t len);

// ── HID Report Descriptor ────────────────────────────────────────────────────
// Report ID 1: Standard keyboard (8 bytes)
// Report ID 2: Consumer control — media keys (2 bytes)
// Report ID 3: System control — power/sleep (1 byte)
// Report ID 4: Mouse — buttons + X/Y + scroll (4 bytes)
// Report ID 5: Absolute mouse — buttons + absolute X/Y 0..32767 (5 bytes)
static const uint8_t hid_report_map[] = {
    // ---- Keyboard (Report ID 1) ----
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01,
    0x85, 0x01,
    0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7,
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
    0x95, 0x01, 0x75, 0x08, 0x81, 0x01,
    0x95, 0x05, 0x75, 0x01, 0x05, 0x08, 0x19, 0x01, 0x29, 0x05, 0x91, 0x02,
    0x95, 0x01, 0x75, 0x03, 0x91, 0x01,
    // Key array: Logical/Usage Maximum 0x73 (F24) so F13-F24 (0x68-0x73) are in
    // range — hosts silently drop keycodes above the declared maximum. Hosts
    // cache the HID descriptor per bond: re-pair after changing this.
    0x95, 0x06, 0x75, 0x08, 0x15, 0x00, 0x25, 0x73,
    0x05, 0x07, 0x19, 0x00, 0x29, 0x73, 0x81, 0x00,
    0xC0,
    // ---- Consumer Control (Report ID 2) — media keys ----
    0x05, 0x0C,        // Usage Page (Consumer)
    0x09, 0x01,        // Usage (Consumer Control)
    0xA1, 0x01,        // Collection (Application)
    0x85, 0x02,        //   Report ID (2)
    0x15, 0x00,        //   Logical Minimum (0)
    0x26, 0xFF, 0x03,  //   Logical Maximum (1023)
    0x19, 0x00,        //   Usage Minimum (0)
    0x2A, 0xFF, 0x03,  //   Usage Maximum (1023)
    0x75, 0x10,        //   Report Size (16)
    0x95, 0x01,        //   Report Count (1)
    0x81, 0x00,        //   Input (Data, Array)
    0xC0,              // End Collection
    // ---- System Control (Report ID 3) — power/sleep ----
    0x05, 0x01,        // Usage Page (Generic Desktop)
    0x09, 0x80,        // Usage (System Control)
    0xA1, 0x01,        // Collection (Application)
    0x85, 0x03,        //   Report ID (3)
    0x15, 0x00,        //   Logical Minimum (0)
    0x26, 0xFF, 0x00,  //   Logical Maximum (255)
    0x19, 0x00,        //   Usage Minimum (0)
    0x29, 0xFF,        //   Usage Maximum (255)
    0x75, 0x08,        //   Report Size (8)
    0x95, 0x01,        //   Report Count (1)
    0x81, 0x00,        //   Input (Data, Array)
    0xC0,              // End Collection
    // ---- Mouse (Report ID 4) — buttons + X/Y movement + scroll wheel ----
    0x05, 0x01,        // Usage Page (Generic Desktop)
    0x09, 0x02,        // Usage (Mouse)
    0xA1, 0x01,        // Collection (Application)
    0x85, 0x04,        //   Report ID (4)
    0x09, 0x01,        //   Usage (Pointer)
    0xA1, 0x00,        //   Collection (Physical)
    0x05, 0x09,        //     Usage Page (Button)
    0x19, 0x01,        //     Usage Minimum (Button 1 — Left)
    0x29, 0x03,        //     Usage Maximum (Button 3 — Middle)
    0x15, 0x00,        //     Logical Minimum (0)
    0x25, 0x01,        //     Logical Maximum (1)
    0x75, 0x01,        //     Report Size (1)
    0x95, 0x03,        //     Report Count (3)
    0x81, 0x02,        //     Input (Data, Variable, Absolute)
    0x75, 0x05,        //     Report Size (5) — padding
    0x95, 0x01,        //     Report Count (1)
    0x81, 0x01,        //     Input (Constant) — padding to byte boundary
    0x05, 0x01,        //     Usage Page (Generic Desktop)
    0x09, 0x30,        //     Usage (X)
    0x09, 0x31,        //     Usage (Y)
    0x09, 0x38,        //     Usage (Wheel)
    0x15, 0x81,        //     Logical Minimum (-127)
    0x25, 0x7F,        //     Logical Maximum (127)
    0x75, 0x08,        //     Report Size (8)
    0x95, 0x03,        //     Report Count (3)
    0x81, 0x06,        //     Input (Data, Variable, Relative)
    0xC0,              //   End Collection (Physical)
    0xC0,              // End Collection (Application)
    // ---- Absolute Mouse (Report ID 5) — exact-position pointer ----
    // Reports absolute X/Y in 0..32767; host maps this range onto the screen
    // (primary monitor or whole virtual desktop, depending on host).
    0x05, 0x01,        // Usage Page (Generic Desktop)
    0x09, 0x02,        // Usage (Mouse)
    0xA1, 0x01,        // Collection (Application)
    0x85, 0x05,        //   Report ID (5)
    0x09, 0x01,        //   Usage (Pointer)
    0xA1, 0x00,        //   Collection (Physical)
    0x05, 0x09,        //     Usage Page (Button)
    0x19, 0x01,        //     Usage Minimum (Button 1 — Left)
    0x29, 0x03,        //     Usage Maximum (Button 3 — Middle)
    0x15, 0x00,        //     Logical Minimum (0)
    0x25, 0x01,        //     Logical Maximum (1)
    0x75, 0x01,        //     Report Size (1)
    0x95, 0x03,        //     Report Count (3)
    0x81, 0x02,        //     Input (Data, Variable, Absolute)
    0x75, 0x05,        //     Report Size (5) — padding
    0x95, 0x01,        //     Report Count (1)
    0x81, 0x01,        //     Input (Constant) — padding to byte boundary
    0x05, 0x01,        //     Usage Page (Generic Desktop)
    0x09, 0x30,        //     Usage (X)
    0x09, 0x31,        //     Usage (Y)
    0x16, 0x00, 0x00,  //     Logical Minimum (0)
    0x26, 0xFF, 0x7F,  //     Logical Maximum (32767)
    0x75, 0x10,        //     Report Size (16)
    0x95, 0x02,        //     Report Count (2)
    0x81, 0x02,        //     Input (Data, Variable, Absolute) — ABSOLUTE X/Y
    0xC0,              //   End Collection (Physical)
    0xC0               // End Collection (Application)
};

// Keyboard layout ASCII/Unicode tables live in keyboard_layouts.cpp.
// The active layout is selected via active_layout_ (set from YAML and NVS).

// ── Advertising Data ─────────────────────────────────────────────────────────
static uint8_t raw_adv_data[] = {
    0x02, 0x01, 0x06,           // Flags: LE General Discoverable + BR/EDR not supported
    0x03, 0x03, 0x12, 0x18,     // Complete List of 16-bit UUIDs: HID (0x1812)
    0x03, 0x19, 0xC1, 0x03      // Appearance: HID Keyboard (0x03C1)
};
// Where the appearance's low byte sits in raw_adv_data — rewritten for each
// slot as its advertising starts, because a slot can be set to look like
// something else.
static const size_t ADV_APPEARANCE_AT = 9;


static esp_ble_adv_params_t adv_params = {
    .adv_int_min       = 0x20,
    .adv_int_max       = 0x40,
    .adv_type          = ADV_TYPE_IND,
    .own_addr_type     = BLE_ADDR_TYPE_PUBLIC,
    .peer_addr         = {0},
    .peer_addr_type    = BLE_ADDR_TYPE_PUBLIC,
    .channel_map       = ADV_CHNL_ALL,
    .adv_filter_policy = ADV_FILTER_ALLOW_SCAN_ANY_CON_ANY,
};

static bool s_adv_data_set = false;
static bool s_scan_rsp_data_set = false;
static bool s_use_static_passkey = false;
static bool s_require_mitm = false;

// Multi-host: when true, next advertising cycle uses directed advertising to target host
static bool s_directed_adv_pending = false;
  static std::atomic<bool> s_directed_adv_active{false};
  static std::atomic<uint32_t> s_directed_adv_start_ms{0};
  static esp_bd_addr_t s_directed_addr = {};
static esp_ble_addr_type_t s_directed_addr_type = BLE_ADDR_TYPE_PUBLIC;

// Whether the controller is believed to be advertising, and when a cycle was
// last asked for. Nothing retried a cycle that never got going: a start that
// fails is logged and dropped, and advertising is only ever started from the
// adv-data completion events, so one of those going missing leaves the keyboard
// silent until the next host switch — which from the outside is indisting-
// uishable from a host that simply has not come back.
static std::atomic<bool> s_adv_running{false};
// For ESP_GAP_BLE_AUTH_CMPL_EVT: whose keys came last, since a host that is back after
// pairing earlier hands over none, and whether link_slot_ is known for certain
// (slot_certain_). Bluedroid's callbacks only.
static esp_bd_addr_t s_keys_from = {};
static bool s_link_slot_certain = true;
static std::atomic<uint32_t> s_adv_attempt_ms{0};
// Long enough that a slow stack is not talked over, short enough that a host
// looking for this keyboard finds it before anyone gives up and reaches for the
// phone's Bluetooth page.
static constexpr uint32_t ADV_RETRY_MS = 10000;

#ifdef USE_BLE_KB_PRESENCE
#ifndef CONFIG_BT_BLE_42_SCAN_EN
#error "presence_scan needs CONFIG_BT_BLE_42_SCAN_EN: y in the esp32 sdkconfig_options"
#endif
// Presence test. Short passive scans, started and stopped by loop(), listening
// for the bonded hosts' own advertising. A phone advertises on a private address
// that rotates; Bluedroid resolves it against the IRK each bond holds before the
// report reaches the GAP callback, and hands it over under the address the bond
// is filed under — so telling which slot was heard is an address compare.
//
// A scan has to be out of the way whenever the advertising address changes:
// Bluedroid refuses a new random address while one runs, and advertising then
// goes out under the previous slot's address, inviting the wrong host back.
// do_start_advertising() stops it first. Both are queued to the same Bluedroid
// task and run in the order they were posted, so the only hazard is loop()
// posting a start between that stop and the address change — the lock.
static SemaphoreHandle_t s_scan_lock = nullptr;
static std::atomic<bool> s_scan_on{false};  // started, and not stopped since
static std::atomic<bool> s_scan_start_failed{false};
static std::atomic<bool> s_rand_addr_set{false};
static uint32_t s_scan_started_ms = 0;  // loop() only
static uint32_t s_scan_stopped_ms = 0;  // loop() only
// Reports from Bluedroid's task to loop(): one writer, one reader, no lock. The
// controller's duplicate filter reports each device once per scan, so this only
// has to hold the burst at the start of one — and each carries the one signal
// strength reading that scan got.
static constexpr uint8_t SEEN_RING = 64;
struct SeenReport {
    esp_bd_addr_t bda;
    int8_t rssi;
};
static SeenReport s_seen_ring[SEEN_RING];
static std::atomic<uint8_t> s_seen_head{0};
static std::atomic<uint8_t> s_seen_tail{0};
static std::atomic<uint32_t> s_seen_dropped{0};
// 30 ms in every 320 — ESPHome's own scanner default, which shares the radio with
// Wi-Fi comfortably. Ten seconds a scan, because the duplicate filter reports each
// device once per scan: a host still in range is heard again on the next one.
static constexpr uint16_t SCAN_INTERVAL = 0x200;  // 0.625 ms units
static constexpr uint16_t SCAN_WINDOW = 0x30;
static constexpr uint32_t SCAN_ON_MS = 10000;
static constexpr uint32_t SCAN_OFF_MS = 2000;
// Nothing this soon after an advertising cycle began: its host may be on the way
// back, and a directed cycle is over in 1.28 s anyway.
static constexpr uint32_t SCAN_ADV_QUIET_MS = 3000;
static constexpr uint32_t SCAN_RETRY_MS = 30000;
static constexpr uint32_t PRESENCE_GONE_MS = 60000;
#endif

// The stack's bond list, read into one kept buffer rather than a fresh heap copy
// per question. It is asked a lot — a /hosts answer asks up to three times for
// each slot, and every reconnect asks again — and each copy took ~100 B per bond
// off a heap that runs ~23 KB from empty: the device ran out of memory in exactly
// such a copy in the seconds after an upload (2026-10-22). The buffer is the size
// of the bonds actually held, grown when a host is added and never freed, so it
// costs what one copy did without the churn. Asked from Bluedroid's task, the
// loop, the web server and the action task, hence the lock; it is held only
// around the read and the scan, and nothing done under it asks again.
static esp_ble_bond_dev_t *s_bond_list = nullptr;
static int s_bond_list_cap = 0;
static StaticSemaphore_t s_bond_list_lock_buf;
static SemaphoreHandle_t s_bond_list_lock = nullptr;  // made at the top of setup()

// Runs fn(list, count) over the bonds; false, without calling fn, when the list
// cannot be read. fn must not ask for the list again — the lock is not recursive.
template<typename F> static bool with_bond_list(F &&fn) {
    if (s_bond_list_lock == nullptr) return false;
    xSemaphoreTake(s_bond_list_lock, portMAX_DELAY);
    int count = esp_ble_get_bond_device_num();  // ESP_FAIL while Bluedroid is down
    bool ok = count >= 0;
    if (ok && count > s_bond_list_cap) {
        // malloc rather than new: short of memory, this answer fails instead of
        // the whole device aborting.
        auto *grown = static_cast<esp_ble_bond_dev_t *>(malloc(sizeof(esp_ble_bond_dev_t) * count));
        if (grown == nullptr) {
            ok = false;
        } else {
            free(s_bond_list);
            s_bond_list = grown;
            s_bond_list_cap = count;
        }
    }
    if (ok && count > 0) ok = esp_ble_get_bond_device_list(&count, s_bond_list) == ESP_OK;
    if (ok) fn(static_cast<const esp_ble_bond_dev_t *>(s_bond_list), count);
    xSemaphoreGive(s_bond_list_lock);
    return ok;
}


static void maybe_reset_bonds_after_security_config_change() {
    if (s_instance == nullptr) {
        return;
    }

    const bool has_passkey = s_instance->has_passkey();
    const uint8_t current_has_passkey = has_passkey ? 1 : 0;
    const uint32_t current_passkey = has_passkey ? s_instance->passkey() : 0;
    const uint8_t current_sc_mode = s_instance->passkey_secure_connections() ? 1 : 0;

    nvs_handle_t handle;
    esp_err_t open_ret = nvs_open("espidf_ble_kb", NVS_READWRITE, &handle);
    if (open_ret != ESP_OK) {
        ESP_LOGW(TAG, "NVS: Failed to open espidf_ble_kb namespace (%d)", open_ret);
        return;
    }

    uint8_t stored_has_passkey = 0;
    uint32_t stored_passkey = 0;
    uint8_t stored_sc_mode = 0;
    bool has_stored_security_cfg = false;

    esp_err_t has_pk_ret = nvs_get_u8(handle, "has_pk", &stored_has_passkey);
    esp_err_t passkey_ret = nvs_get_u32(handle, "passkey", &stored_passkey);
    esp_err_t sc_ret = nvs_get_u8(handle, "pk_sc", &stored_sc_mode);

    if (has_pk_ret == ESP_OK || passkey_ret == ESP_OK || sc_ret == ESP_OK) {
        has_stored_security_cfg = true;
    }

    bool security_cfg_changed = false;
    if (has_stored_security_cfg) {
        security_cfg_changed = (stored_has_passkey != current_has_passkey) ||
                               (stored_sc_mode != current_sc_mode) ||
                               ((current_has_passkey == 1) && (stored_passkey != current_passkey));
    }

    if (security_cfg_changed) {
        ESP_LOGW(TAG, "Passkey or pairing mode changed; clearing bonds");
        // The removal is only queued to Bluedroid's task, so the list being walked
        // stays as read.
        const bool read = with_bond_list([](const esp_ble_bond_dev_t *list, int count) {
            for (int i = 0; i < count; i++) {
                esp_err_t rm_ret = esp_ble_remove_bond_device(const_cast<uint8_t *>(list[i].bd_addr));
                if (rm_ret != ESP_OK) {
                    ESP_LOGW(TAG, "Failed to remove bond #%d (%d)", i, rm_ret);
                } else {
                    s_instance->bond_log_record(BOND_LOSS_CONFIG, 0, 0xFF, list[i].bd_addr);
                }
            }
        });
        if (!read) ESP_LOGW(TAG, "Failed to read bonded device list");
    }

    nvs_set_u8(handle, "has_pk", current_has_passkey);
    nvs_set_u32(handle, "passkey", current_passkey);
    nvs_set_u8(handle, "pk_sc", current_sc_mode);
    nvs_commit(handle);
    nvs_close(handle);
}

static void request_host_friendly_conn_params(const esp_bd_addr_t bda) {
    esp_ble_conn_update_params_t conn_params = {};
    memcpy(conn_params.bda, bda, sizeof(esp_bd_addr_t));
    conn_params.min_int = 0x06;  // 7.5ms — BLE spec minimum, ideal for HID
    conn_params.max_int = 0x0C;  // 15ms
    conn_params.latency = 0;
    conn_params.timeout = 400;

    esp_err_t ret = esp_ble_gap_update_conn_params(&conn_params);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "GAP: Conn param update request failed (%d)", ret);
    }
}

static void apply_security_params(bool use_static_passkey) {
    esp_ble_auth_req_t auth_req = ESP_LE_AUTH_BOND;
    esp_ble_io_cap_t iocap = ESP_IO_CAP_NONE;
    uint8_t key_size = 16;
    uint8_t init_key = ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK;
    uint8_t rsp_key = ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK;

    // Resolve effective passkey: per-slot overrides global
    bool effective_has_passkey = false;
    uint32_t effective_passkey = 0;
    bool effective_sc = false;
    if (s_instance) {
        s_instance->get_active_slot_passkey(effective_has_passkey, effective_passkey, effective_sc);
    }

    if (use_static_passkey && effective_has_passkey) {
        bool use_sc = effective_sc;
        if (use_sc) {
#if defined(ESP_LE_AUTH_REQ_SC_MITM_BOND)
            auth_req = ESP_LE_AUTH_REQ_SC_MITM_BOND;
            ESP_LOGI(TAG, "Pairing: static passkey (SC MITM bond)");
#elif defined(ESP_LE_AUTH_REQ_MITM_BOND)
            auth_req = ESP_LE_AUTH_REQ_MITM_BOND;
            ESP_LOGW(TAG, "secure_connections: no SC MITM here, using legacy MITM bond");
#elif defined(ESP_LE_AUTH_REQ_MITM)
            auth_req = static_cast<esp_ble_auth_req_t>(ESP_LE_AUTH_BOND | ESP_LE_AUTH_REQ_MITM);
            ESP_LOGW(TAG, "secure_connections: using MITM fallback");
#else
            auth_req = ESP_LE_AUTH_BOND;
            ESP_LOGW(TAG, "secure_connections: no MITM here, bonding only");
#endif
        } else {
#if defined(ESP_LE_AUTH_REQ_MITM_BOND)
            auth_req = ESP_LE_AUTH_REQ_MITM_BOND;
#elif defined(ESP_LE_AUTH_REQ_MITM)
            auth_req = static_cast<esp_ble_auth_req_t>(ESP_LE_AUTH_BOND | ESP_LE_AUTH_REQ_MITM);
#else
            auth_req = ESP_LE_AUTH_BOND;
#endif
            ESP_LOGI(TAG, "Pairing: static passkey (legacy MITM bond)");
        }
        iocap = ESP_IO_CAP_OUT;
        uint32_t passkey = effective_passkey;
        esp_ble_gap_set_security_param(ESP_BLE_SM_SET_STATIC_PASSKEY, &passkey, sizeof(passkey));
        s_use_static_passkey = true;
        s_require_mitm = true;
        ESP_LOGI(TAG, "Setting passkey: %06lu (slot %u)", (unsigned long) passkey,
                 s_instance ? s_instance->active_host_slot() : 0);
    } else {
#if defined(ESP_LE_AUTH_REQ_SC_BOND)
        auth_req = ESP_LE_AUTH_REQ_SC_BOND;
#else
        auth_req = ESP_LE_AUTH_BOND;
#endif
        s_use_static_passkey = false;
        s_require_mitm = false;
        ESP_LOGI(TAG, "Pairing: Just Works (host picks security)");
    }

    esp_ble_gap_set_security_param(ESP_BLE_SM_AUTHEN_REQ_MODE, &auth_req, sizeof(uint8_t));
    esp_ble_gap_set_security_param(ESP_BLE_SM_IOCAP_MODE, &iocap, sizeof(uint8_t));
    esp_ble_gap_set_security_param(ESP_BLE_SM_MAX_KEY_SIZE, &key_size, sizeof(uint8_t));
    esp_ble_gap_set_security_param(ESP_BLE_SM_SET_INIT_KEY, &init_key, sizeof(uint8_t));
    esp_ble_gap_set_security_param(ESP_BLE_SM_SET_RSP_KEY, &rsp_key, sizeof(uint8_t));
}

#ifdef USE_BLE_KB_WAKE
// Advertising is set up from several tasks, and what to set up changes as a wake packet
// begins and ends. Two at once, or one begun before such a change, can leave the radio
// with some of each: the packet's bytes from the wrong address, or still going out when
// its time is up. One asked for just before a host connects can come on after it, and
// then nothing ends it. All three are noticed, and loop() sets it up again (wake_poll_).
static std::atomic<uint32_t> s_adv_again_ms{0};  // when one was last noticed; 0 = all is well
static std::atomic<uint32_t> s_wake_changes{0};
static std::atomic<uint8_t> s_adv_setups{0};
static void adv_again() { s_adv_again_ms = millis() | 1; }
struct AdvSetup {
    const uint32_t changes{s_wake_changes.load()};
    AdvSetup() {
        if (s_adv_setups.fetch_add(1) != 0) adv_again();
    }
    ~AdvSetup() {
        s_adv_setups.fetch_sub(1);
        if (s_wake_changes.load() != changes) adv_again();
    }
};

// The address to send from. Null only ends a presence scan, for the listener's own. The
// stack takes no address during a scan either: see do_start_advertising().
static void wake_address(uint8_t *from) {
#ifdef USE_BLE_KB_PRESENCE
    const bool locked = s_scan_lock != nullptr && xSemaphoreTake(s_scan_lock, pdMS_TO_TICKS(50)) == pdTRUE;
    if (s_scan_on.exchange(false)) esp_ble_gap_stop_scanning();
    if (from != nullptr) s_rand_addr_set = true;
#endif
    if (from != nullptr) esp_ble_gap_set_rand_addr(from);
#ifdef USE_BLE_KB_PRESENCE
    if (locked) xSemaphoreGive(s_scan_lock);
#endif
}

// Whether a wake packet or the listener has the radio (wake_packets.cpp). A packet is
// set up here in place of the usual advertising, and starts as that does, once the
// stack has taken its data. While it listens the keyboard stays quiet.
static bool wake_has_radio() {
    if (s_instance == nullptr) return false;
    WakeAdvert w;
    const WakeRadio radio = s_instance->wake_advert_(w);
    if (radio == WakeRadio::OFF) {
        // A packet's type first. The stack's task may start with these at any moment, and refuses
        // one nobody can connect to as often as this: nothing went out for ADV_RETRY_MS.
        if (adv_params.adv_type == ADV_TYPE_NONCONN_IND) adv_params.adv_type = ADV_TYPE_IND;
        adv_params.adv_int_min = 0x20;  // as at the top of this file
        adv_params.adv_int_max = 0x40;
        return false;
    }
    // A call to one host that this cuts short is made again afterwards, unless the
    // packet lets that host connect already.
    if (w.connectable) s_directed_adv_pending = false;
    else if (s_directed_adv_active && !s_instance->is_connected()) s_directed_adv_pending = true;
    s_directed_adv_active = false;
    // The packet itself may be on the air already, when it is a host leaving or a host
    // switch that starts advertising, and the stack takes no address then.
    esp_ble_gap_stop_advertising();
    wake_address(radio == WakeRadio::SENDING && !w.from_public ? w.from : nullptr);
    if (radio == WakeRadio::LISTENING) return true;
    adv_params.own_addr_type = w.from_public ? BLE_ADDR_TYPE_PUBLIC : BLE_ADDR_TYPE_RANDOM;
    adv_params.adv_type = w.connectable ? ADV_TYPE_IND : ADV_TYPE_NONCONN_IND;
    memset(adv_params.peer_addr, 0, sizeof(esp_bd_addr_t));
    adv_params.adv_int_min = w.interval;
    adv_params.adv_int_max = std::min<uint16_t>(w.interval + 0x10, 0x4000);
    s_adv_data_set = false;
    s_scan_rsp_data_set = false;
    if (esp_ble_gap_config_adv_data_raw(w.data, w.len) != ESP_OK ||
        esp_ble_gap_config_scan_rsp_data_raw(nullptr, 0) != ESP_OK)
        ESP_LOGE(TAG, "GAP: Failed to config the wake packet");
    return true;
}

#endif
#ifdef USE_BLE_KB_REMOTE_CODES
static void describe_reports();
#endif
#ifdef USE_BLE_KB_REMOTE_IDENTITY
// A slot with remote_identity: calls the way that remote does and answers a scan with its
// name. False for the others, which call as they always do.
static bool call_as_remote() {
    const RemoteIdentity *who = s_instance == nullptr ? nullptr : s_instance->remote_identity_of(s_instance->active_host_slot());
    if (who == nullptr) return false;
    uint8_t name[ESP_BLE_SCAN_RSP_DATA_LEN_MAX];
    const size_t len = strnlen(who->name, sizeof(name) - 2);
    name[0] = (uint8_t) (len + 1);
    name[1] = 0x09;  // Complete Local Name
    memcpy(name + 2, who->name, len);
    const bool own = who->len == 0;
    if (esp_ble_gap_config_adv_data_raw(own ? raw_adv_data : const_cast<uint8_t *>(who->advert), own ? sizeof(raw_adv_data) : who->len) != ESP_OK ||
        esp_ble_gap_config_scan_rsp_data_raw(name, len + 2) != ESP_OK)
        ESP_LOGE(TAG, "GAP: Failed to config the remote's advert");
    return true;
}

#endif
static void do_start_advertising() {
    s_adv_attempt_ms = millis();
#ifdef USE_BLE_KB_REMOTE_CODES
    describe_reports();  // before the active host can connect
#endif
#ifdef USE_BLE_KB_WAKE
    const AdvSetup setup;
    if (wake_has_radio()) return;
#endif
    // A slot can be marked as never advertising — a remote page whose keys drive
    // Home Assistant rather than a connected host. Gated here rather than at each
    // caller: advertising starts from four places (services up at boot, after a
    // disconnect, a host switch, and the directed-advertising timeout), and a
    // fifth added later is covered by being here.
    if (s_instance != nullptr && !s_instance->slot_broadcasts(s_instance->active_host_slot())) {
        // Nothing to invite here. An invitation left over from a switch that was
        // overtaken before its link dropped would otherwise mark a directed cycle
        // as running, and loop()'s timeout would stop and restart it on every
        // pass until the next switch to a slot that advertises.
        s_directed_adv_pending = false;
        s_directed_adv_active = false;
        ESP_LOGD(TAG, "ADV: slot %u does not advertise; staying quiet",
                 s_instance->active_host_slot());
        return;
    }
    // Each cycle owns this: set for a directed one, cleared for an undirected
    // one. It used to be set where directed advertising began and cleared only
    // by a connect or by its own 2 s timeout, so switching host again inside
    // those two seconds carried it into the next slot's undirected cycle — and
    // loop()'s timeout then stopped and restarted the advertising that slot's
    // host was already answering. A phone that has its advertising pulled away
    // mid-reconnect waits to be told to connect by hand.
    s_directed_adv_active = s_directed_adv_pending;
    // Set per-slot random address so each slot appears as a different BLE device.
    // This prevents hosts bonded to other slots from auto-reconnecting.
    if (s_instance) {
        uint8_t slot = s_instance->active_host_slot();
        const uint8_t *laddr = s_instance->get_slot_addr(slot);
#ifdef USE_BLE_KB_PRESENCE
        // A scan still running would get the address change below refused. The
        // wait is bounded: this also runs on Bluedroid's own task.
        const bool locked = s_scan_lock != nullptr && xSemaphoreTake(s_scan_lock, pdMS_TO_TICKS(50)) == pdTRUE;
        if (s_scan_on.exchange(false)) esp_ble_gap_stop_scanning();
        s_rand_addr_set = true;
#endif
        esp_ble_gap_set_rand_addr(const_cast<uint8_t *>(laddr));
#ifdef USE_BLE_KB_PRESENCE
        if (locked) xSemaphoreGive(s_scan_lock);
#endif
        adv_params.own_addr_type = BLE_ADDR_TYPE_RANDOM;
        // A keyboard, unless this slot's hosts: entry says otherwise. A watch
        // whose Bluetooth menu lists only audio devices finds an "audio" slot
        // and pairs with it. Once connected it is the same keyboard: nothing
        // past this advert changes.
        const uint16_t look = s_instance->get_host_slot_config(slot).appearance;
        raw_adv_data[ADV_APPEARANCE_AT] = look & 0xFF;
        raw_adv_data[ADV_APPEARANCE_AT + 1] = look >> 8;
        ESP_LOGD(TAG, "ADV: slot %u %02X:%02X:%02X:%02X:%02X:%02X, appearance 0x%04X", slot,
                 laddr[0], laddr[1], laddr[2], laddr[3], laddr[4], laddr[5], look);
    }

    // If directed advertising is requested, target the specific bonded host
    if (s_directed_adv_pending) {
        s_directed_adv_pending = false;
        s_directed_adv_start_ms = millis();
        ESP_LOGI(TAG, "ADV: directed to %02X:%02X:%02X:%02X:%02X:%02X",
                 s_directed_addr[0], s_directed_addr[1], s_directed_addr[2],
                 s_directed_addr[3], s_directed_addr[4], s_directed_addr[5]);
        esp_ble_adv_params_t dir_params = adv_params;
        dir_params.adv_type = ADV_TYPE_DIRECT_IND_HIGH;
        memcpy(dir_params.peer_addr, s_directed_addr, sizeof(esp_bd_addr_t));
        dir_params.peer_addr_type = s_directed_addr_type;
        // Set adv data then start (directed low-duty still needs adv data on some stacks)
        s_adv_data_set = false;
        s_scan_rsp_data_set = false;
        esp_ble_gap_config_adv_data_raw(raw_adv_data, sizeof(raw_adv_data));
        std::string dev_name = (s_instance != nullptr) ? s_instance->device_name() : "ESP32 BLE KB";
        std::vector<uint8_t> scan_rsp;
        scan_rsp.push_back(static_cast<uint8_t>(dev_name.length() + 1));
        scan_rsp.push_back(0x09);
        for (char c : dev_name) scan_rsp.push_back(static_cast<uint8_t>(c));
        esp_ble_gap_config_scan_rsp_data_raw(scan_rsp.data(), static_cast<uint16_t>(scan_rsp.size()));
        // Override adv_params for this cycle — the GAP completion handler will use dir_params
        adv_params.adv_type = ADV_TYPE_DIRECT_IND_HIGH;
        memcpy(adv_params.peer_addr, s_directed_addr, sizeof(esp_bd_addr_t));
        adv_params.peer_addr_type = s_directed_addr_type;
        return;
    }

    // Normal undirected advertising (pairing mode / default)
    adv_params.adv_type = ADV_TYPE_IND;
    memset(adv_params.peer_addr, 0, sizeof(esp_bd_addr_t));
    adv_params.adv_filter_policy = ADV_FILTER_ALLOW_SCAN_ANY_CON_ANY;

    s_adv_data_set = false;
    s_scan_rsp_data_set = false;
#ifdef USE_BLE_KB_REMOTE_IDENTITY
    if (call_as_remote()) return;  // begins once the stack has taken both, as below
#endif
    esp_err_t adv_ret = esp_ble_gap_config_adv_data_raw(raw_adv_data, sizeof(raw_adv_data));
    std::string dev_name = (s_instance != nullptr) ? s_instance->device_name() : "ESP32 BLE KB";
    std::vector<uint8_t> scan_rsp;
    scan_rsp.push_back(static_cast<uint8_t>(dev_name.length() + 1));
    scan_rsp.push_back(0x09);  // Complete Local Name AD type
    for (char c : dev_name) scan_rsp.push_back(static_cast<uint8_t>(c));
    esp_err_t scan_ret = esp_ble_gap_config_scan_rsp_data_raw(scan_rsp.data(), static_cast<uint16_t>(scan_rsp.size()));

    if (adv_ret != ESP_OK) {
        ESP_LOGE(TAG, "GAP: Failed to config adv data (%d)", adv_ret);
        s_adv_data_set = true;
    }
    if (scan_ret != ESP_OK) {
        ESP_LOGE(TAG, "GAP: Failed to config scan rsp data (%d)", scan_ret);
        s_scan_rsp_data_set = true;
    }
    if (s_adv_data_set && s_scan_rsp_data_set) {
        esp_ble_gap_start_advertising(&adv_params);
    }
}

// ── GAP Event Handler ────────────────────────────────────────────────────────
static void gap_event_handler(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param) {
#ifdef USE_BLE_KB_WAKE_LISTEN
    if (s_instance != nullptr && s_instance->wake_heard_(event, param)) return;
#endif
#ifdef USE_BLE_KB_REMOTE_LEARN
    if (s_instance != nullptr && s_instance->learn_gap_(event, param)) return;
#endif
    switch (event) {
        case ESP_GAP_BLE_ADV_DATA_SET_COMPLETE_EVT:
        case ESP_GAP_BLE_ADV_DATA_RAW_SET_COMPLETE_EVT:
            s_adv_data_set = true;
            if (s_scan_rsp_data_set) esp_ble_gap_start_advertising(&adv_params);
            break;
        case ESP_GAP_BLE_SCAN_RSP_DATA_SET_COMPLETE_EVT:
        case ESP_GAP_BLE_SCAN_RSP_DATA_RAW_SET_COMPLETE_EVT:
            s_scan_rsp_data_set = true;
            if (s_adv_data_set) esp_ble_gap_start_advertising(&adv_params);
            break;
        case ESP_GAP_BLE_ADV_START_COMPLETE_EVT:
            if (param->adv_start_cmpl.status == ESP_BT_STATUS_SUCCESS) {
                s_adv_running = true;
                ESP_LOGI(TAG, "GAP: Advertising started");
            } else {
                // Left false on purpose: loop()'s watchdog is what tries again.
                s_adv_running = false;
                ESP_LOGE(TAG, "GAP: Advertising start failed (%d)", param->adv_start_cmpl.status);
            }
#ifdef USE_BLE_KB_WAKE
            if (s_adv_running.load() && s_instance != nullptr && s_instance->wake_stray_advert_()) adv_again();
#endif
            break;
        case ESP_GAP_BLE_ADV_STOP_COMPLETE_EVT:
            s_adv_running = false;
            break;
#ifdef USE_BLE_KB_WAKE
        case ESP_GAP_BLE_SET_STATIC_RAND_ADDR_EVT:
            // The stack takes no address while an advert is on, and one asked for
            // earlier can begin just before it.
            if (param->set_rand_addr_cmpl.status != ESP_BT_STATUS_SUCCESS) adv_again();
            break;
#endif
        case ESP_GAP_BLE_SEC_REQ_EVT:
            esp_ble_gap_security_rsp(param->ble_security.ble_req.bd_addr,
                                     s_instance == nullptr || s_instance->may_pair_(param->ble_security.ble_req.bd_addr));
            break;
        case ESP_GAP_BLE_KEY_EVT:
            memcpy(s_keys_from, param->ble_security.ble_key.bd_addr, sizeof(esp_bd_addr_t));
            break;
        case ESP_GAP_BLE_PASSKEY_REQ_EVT:
            if (s_instance && s_use_static_passkey) {
                bool pk_has; uint32_t pk_val; bool pk_sc;
                s_instance->get_active_slot_passkey(pk_has, pk_val, pk_sc);
                esp_ble_passkey_reply(param->ble_security.ble_req.bd_addr, true, pk_val);
            } else {
                esp_ble_passkey_reply(param->ble_security.ble_req.bd_addr, false, 0);
            }
            break;
        case ESP_GAP_BLE_PASSKEY_NOTIF_EVT:
            ESP_LOGD(TAG, "GAP: Passkey %06lu", (unsigned long) param->ble_security.key_notif.passkey);
            break;
        case ESP_GAP_BLE_NC_REQ_EVT:
            esp_ble_confirm_reply(param->ble_security.key_notif.bd_addr, true);
            break;
        case ESP_GAP_BLE_AUTH_CMPL_EVT:
            if (param->ble_security.auth_cmpl.success) {
                ESP_LOGI(TAG, "GAP: Pairing Successful");
                if (s_instance) {
                    // Settled before anything is announced: a peer turned away
                    // because its slot is taken must not flash the paired sensors
                    // on, or count as a link ready for keys, on its way out.
                    bool refused = false;
                    // Matched by identity, so a phone that reconnected on a fresh
                    // resolvable address is still recognised as the slot's owner.
                    int8_t known = s_instance->find_slot_for_peer(param->ble_security.auth_cmpl.bd_addr);
                    // The slot it connected to, whatever has been switched to since.
                    const uint8_t slot = s_instance->slot_linked_(param->ble_security.auth_cmpl.bd_addr);
                    // A bonded slot belongs to its host until it is forgotten.
                    // An unoccupied slot, or one holding an address whose bond
                    // is gone (restored backup, cleared stale bond), is free to
                    // take — refusing those would strand the owner. So is one we
                    // can no longer identify, where the owner returning on a
                    // rotated address looks exactly like a stranger.
                    const bool taken = s_instance->get_host_slot(slot).occupied &&
                                       s_instance->host_slot_bonded(slot) &&
                                       s_instance->host_slot_identifiable(slot);
                    const bool just_paired = memcmp(s_keys_from, param->ble_security.auth_cmpl.bd_addr,
                                                    sizeof(esp_bd_addr_t)) == 0;
                    if (known == (int8_t) slot ||
                        (known >= 0 && !just_paired && (taken || !s_link_slot_certain))) {
                        ESP_LOGI(TAG, "Reconnected host already in slot %d", known);
                    } else if (taken) {
                        s_instance->queue_host_reject(param->ble_security.auth_cmpl.bd_addr, slot, false);
                        refused = true;
                    } else {
                        // New host, or one that paired on this slot after another: the
                        // pairing it has fits only here, so that one is free again.
                        if (known >= 0) s_instance->clear_moved_host_((uint8_t) known, slot);
                        s_instance->assign_host_slot_(
                            slot,
                            param->ble_security.auth_cmpl.bd_addr,
                            (esp_ble_addr_type_t) param->ble_security.auth_cmpl.addr_type);
                        s_instance->save_host_slots_();
                    }
                    if (!refused) {
                        s_instance->queue_paired_state(true);
                        s_instance->mark_link_secure();
                        // Identity is only available once keys have been exchanged, so
                        // the address published at connect time may have been the
                        // rotating one — republish now that it can be resolved.
                        s_instance->queue_host_mac_update();
                    }
                }
            } else {
                uint8_t fail_reason = param->ble_security.auth_cmpl.fail_reason;
                ESP_LOGE(TAG, "GAP: Pairing Failed (0x%02X)", fail_reason);

                // Whether the bond survives this depends on the ESP-IDF underneath.
                // Up to 5.5.5 (ESPHome 2026.9 and older) Bluedroid's
                // btc_dm_ble_auth_cmpl_evt() (btc_dm.c, the `default:` branch) calls
                // btc_dm_remove_ble_bonding_keys() on *every* pairing failure
                // except SMP_PAIR_NOT_SUPPORT — so a procedure that merely timed
                // out because the link went away takes the bond with it. 5.5.6
                // (ESPHome 2026.10) keeps the bond when we are the peripheral, unless
                // CONFIG_BT_BLE_SMP_REMOVE_BOND_ON_PAIR_FAIL_AS_PERIPHERAL brings the
                // old way back. Either way the removal is done before this callback
                // runs, so asking whether the bond is still there answers for both.
                // The codes that reach here are all offset by
                // BTA_DM_AUTH_FAIL_BASE (HCI_ERR_MAX_ERR + 10 = 0x4D):
                //   0x66 SMP_CONN_TOUT   — link dropped mid-pairing
                //   0x63 SMP_RSP_TIMEOUT — peer stopped answering
                //   0x61 SMP_ENC_FAIL, 0x65 SMP_FAIL
                // A host whose bond went keeps its own copy of the key, so it does not
                // re-pair on its own and has to be paired again by hand. This component
                // cannot veto the removal, so record it — that record is the only
                // trace the event leaves behind.
                if (s_instance && fail_reason != 0x52) {
                    const uint8_t *faddr = param->ble_security.auth_cmpl.bd_addr;
                    int8_t fslot = s_instance->find_slot_for_peer(faddr);
                    bool kept = fslot >= 0 ? s_instance->host_slot_bonded((uint8_t) fslot)
                                           : s_instance->peer_is_bonded(faddr);
                    if (kept) {
                        ESP_LOGI(TAG, "GAP: The bond was kept");
                    } else {
                        ESP_LOGW(TAG, "GAP: The bond was dropped; pair again from the host");
                        s_instance->queue_bond_log(BOND_LOSS_STACK, fail_reason,
                                                   fslot >= 0 ? (uint8_t) fslot : 0xFF, faddr);
                    }
                }

                bool fb_has, fb_sc; uint32_t fb_pk;
                if (s_instance) s_instance->get_active_slot_passkey(fb_has, fb_pk, fb_sc);
                if (s_instance &&
                    fb_has &&
                    s_use_static_passkey &&
                    !fb_sc &&
                    fail_reason == 0x51) {
                    ESP_LOGW(TAG, "GAP: Passkey rejected (0x51), falling back to Just Works");
                    apply_security_params(false);
                    esp_ble_remove_bond_device(param->ble_security.auth_cmpl.bd_addr);
                }
                // Advertising restart is handled in DISCONNECT_EVT to avoid duplicate restarts.
            }
            memset(s_keys_from, 0, sizeof(esp_bd_addr_t));
            break;
        case ESP_GAP_BLE_REMOVE_BOND_DEV_COMPLETE_EVT:
            // Only update paired state if we're actually connected.
            // During 0x51 passkey fallback, bond removal happens while disconnected
            // and should not briefly flash the paired sensor ON.
            if (s_instance && s_instance->is_connected()) {
                s_instance->queue_paired_state(esp_ble_get_bond_device_num() > 0);
            }
            break;
        case ESP_GAP_BLE_UPDATE_CONN_PARAMS_EVT:
            ESP_LOGD(TAG, "GAP: Conn params status=%d int=%u latency=%u timeout=%u",
                     param->update_conn_params.status,
                     param->update_conn_params.conn_int,
                     param->update_conn_params.latency,
                     param->update_conn_params.timeout);
            break;
        case ESP_GAP_BLE_READ_RSSI_COMPLETE_EVT:
            if (s_instance) {
            s_instance->rssi_pending_ = false;
                if (param->read_rssi_cmpl.status == ESP_BT_STATUS_SUCCESS) {
                    s_instance->pending_rssi_value_ = param->read_rssi_cmpl.rssi;
                    s_instance->pending_rssi_update_ = true;
                }
            }
            break;
#ifdef USE_BLE_KB_PRESENCE
        case ESP_GAP_BLE_SCAN_PARAM_SET_COMPLETE_EVT:
            if (param->scan_param_cmpl.status != ESP_BT_STATUS_SUCCESS)
                ESP_LOGW(TAG, "Presence: scan parameters refused (%d)", param->scan_param_cmpl.status);
            break;
        case ESP_GAP_BLE_SCAN_START_COMPLETE_EVT:
            if (param->scan_start_cmpl.status != ESP_BT_STATUS_SUCCESS) s_scan_start_failed = true;
            break;
        case ESP_GAP_BLE_SCAN_RESULT_EVT:
            if (param->scan_rst.search_evt == ESP_GAP_SEARCH_INQ_RES_EVT) {
                const uint8_t head = s_seen_head.load(std::memory_order_relaxed);
                const uint8_t next = (uint8_t) ((head + 1) % SEEN_RING);
                if (next == s_seen_tail.load(std::memory_order_acquire)) {
                    s_seen_dropped.fetch_add(1, std::memory_order_relaxed);
                } else {
                    memcpy(s_seen_ring[head].bda, param->scan_rst.bda, sizeof(esp_bd_addr_t));
                    s_seen_ring[head].rssi = (int8_t) param->scan_rst.rssi;
                    s_seen_head.store(next, std::memory_order_release);
                }
            }
            break;
#endif
        default:
            break;
    }
}

// ── GATT Attribute Tables (one per service — ESP-IDF requires separate tables) ─

// Encrypted permission shorthands — iOS requires these on HID characteristics
#define PERM_R          ESP_GATT_PERM_READ
#define PERM_RW         (ESP_GATT_PERM_READ | ESP_GATT_PERM_WRITE)
#define PERM_R_ENC      ESP_GATT_PERM_READ_ENCRYPTED
#define PERM_W_ENC      ESP_GATT_PERM_WRITE_ENCRYPTED
#define PERM_RW_ENC     (ESP_GATT_PERM_READ_ENCRYPTED | ESP_GATT_PERM_WRITE_ENCRYPTED)

static const uint16_t UUID_PRI_SERVICE        = ESP_GATT_UUID_PRI_SERVICE;
static const uint16_t UUID_CHAR_DECLARE       = ESP_GATT_UUID_CHAR_DECLARE;
static const uint16_t UUID_CHAR_CLIENT_CONFIG = ESP_GATT_UUID_CHAR_CLIENT_CONFIG;
static const uint16_t UUID_RPT_REF_DESCR      = ESP_GATT_UUID_RPT_REF_DESCR;
static const uint16_t UUID_DIS_SVC            = 0x180A;
static const uint16_t UUID_PNP_ID             = 0x2A50;
static const uint16_t UUID_MFR_NAME           = 0x2A29;
static const uint16_t UUID_BAS_SVC            = 0x180F;
static const uint16_t UUID_BATTERY_LEVEL      = 0x2A19;
static const uint16_t UUID_HID_SVC            = ESP_GATT_UUID_HID_SVC;
static const uint16_t UUID_HID_INFORMATION    = ESP_GATT_UUID_HID_INFORMATION;
static const uint16_t UUID_HID_REPORT_MAP     = ESP_GATT_UUID_HID_REPORT_MAP;
static const uint16_t UUID_HID_CONTROL_POINT  = ESP_GATT_UUID_HID_CONTROL_POINT;
static const uint16_t UUID_HID_PROTO_MODE     = ESP_GATT_UUID_HID_PROTO_MODE;
static const uint16_t UUID_HID_REPORT         = ESP_GATT_UUID_HID_REPORT;
static const uint16_t UUID_HID_BOOT_KB_INPUT  = 0x2A22;
static const uint16_t UUID_HID_BOOT_KB_OUTPUT = 0x2A32;

static const uint8_t PROP_READ        = ESP_GATT_CHAR_PROP_BIT_READ;
static const uint8_t PROP_WRITE_NR    = ESP_GATT_CHAR_PROP_BIT_WRITE_NR;
static const uint8_t PROP_RW_NR       = ESP_GATT_CHAR_PROP_BIT_READ | ESP_GATT_CHAR_PROP_BIT_WRITE_NR;
static const uint8_t PROP_READ_WRITE  = ESP_GATT_CHAR_PROP_BIT_READ | ESP_GATT_CHAR_PROP_BIT_WRITE | ESP_GATT_CHAR_PROP_BIT_WRITE_NR;
static const uint8_t PROP_READ_NOTIFY = ESP_GATT_CHAR_PROP_BIT_READ | ESP_GATT_CHAR_PROP_BIT_NOTIFY;

// ── DIS (Device Information Service) ─────────────────────────────────────────
static uint8_t  pnp_id_val[7]     = {0x01, 0xE5, 0x02, 0xB2, 0xA1, 0x00, 0x01};
static const char mfr_name_val[]  = "Espressif";

enum { DIS_IDX_SVC, DIS_IDX_PNP_CHAR, DIS_IDX_PNP_VAL, DIS_IDX_MFR_CHAR, DIS_IDX_MFR_VAL, DIS_IDX_NB };
static uint16_t dis_handle_table[DIS_IDX_NB];
static const esp_gatts_attr_db_t dis_attr_db[DIS_IDX_NB] = {
    [DIS_IDX_SVC]      = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_PRI_SERVICE, PERM_R, 2, 2, (uint8_t *)&UUID_DIS_SVC}},
    [DIS_IDX_PNP_CHAR] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_CHAR_DECLARE, PERM_R, 1, 1, (uint8_t *)&PROP_READ}},
    [DIS_IDX_PNP_VAL]  = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_PNP_ID, PERM_R, sizeof(pnp_id_val), sizeof(pnp_id_val), pnp_id_val}},
    [DIS_IDX_MFR_CHAR] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_CHAR_DECLARE, PERM_R, 1, 1, (uint8_t *)&PROP_READ}},
    [DIS_IDX_MFR_VAL]  = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_MFR_NAME, PERM_R, sizeof(mfr_name_val) - 1, sizeof(mfr_name_val) - 1, (uint8_t *)mfr_name_val}},
};

// ── BAS (Battery Service) ────────────────────────────────────────────────────
static uint8_t  battery_level_val = 100;
static uint16_t battery_ccc_val   = 0;

enum { BAS_IDX_SVC, BAS_IDX_BAT_CHAR, BAS_IDX_BAT_VAL, BAS_IDX_BAT_CCC, BAS_IDX_NB };
static uint16_t bas_handle_table[BAS_IDX_NB];
static const esp_gatts_attr_db_t bas_attr_db[BAS_IDX_NB] = {
    [BAS_IDX_SVC]      = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_PRI_SERVICE, PERM_R, 2, 2, (uint8_t *)&UUID_BAS_SVC}},
    [BAS_IDX_BAT_CHAR] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_CHAR_DECLARE, PERM_R, 1, 1, (uint8_t *)&PROP_READ_NOTIFY}},
    [BAS_IDX_BAT_VAL]  = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_BATTERY_LEVEL, PERM_R, 1, 1, &battery_level_val}},
    [BAS_IDX_BAT_CCC]  = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_CHAR_CLIENT_CONFIG, PERM_RW, 2, 2, (uint8_t *)&battery_ccc_val}},
};

// ── HID Service ──────────────────────────────────────────────────────────────
static uint8_t  hid_info_val[4]       = {0x11, 0x01, 0x00, 0x03};
static uint8_t  hid_ctrl_val          = 0;
static uint8_t  proto_mode_val        = 0x01;
static uint8_t  boot_kb_in_val[8]     = {0};
static uint16_t boot_kb_in_ccc_val    = 0;
static uint8_t  boot_kb_out_val[1]    = {0};
static uint8_t  report_val[8]         = {0};
static uint16_t report_ccc_val        = 0;
static uint8_t  report_ref_val[2]     = {0x01, 0x01};
static uint8_t  report_out_val[1]     = {0};
static uint8_t  report_out_ref_val[2] = {0x01, 0x02};
static uint8_t  consumer_val[2]       = {0};
static uint16_t consumer_ccc_val      = 0;
static uint8_t  consumer_ref_val[2]   = {0x02, 0x01};
static uint8_t  system_val            = 0;
static uint16_t system_ccc_val        = 0;
static uint8_t  system_ref_val[2]     = {0x03, 0x01};
static uint8_t  mouse_val[4]          = {0};  // buttons, X, Y, wheel
static uint16_t mouse_ccc_val         = 0;
static uint8_t  mouse_ref_val[2]      = {0x04, 0x01};
static uint8_t  abs_mouse_val[5]      = {0};  // buttons, X_lo, X_hi, Y_lo, Y_hi
static uint16_t abs_mouse_ccc_val     = 0;
static uint8_t  abs_mouse_ref_val[2]  = {0x05, 0x01};

enum {
    IDX_SVC,
    IDX_CHAR_HID_INFO,     IDX_CHAR_HID_INFO_VAL,
    IDX_CHAR_REPORT_MAP,   IDX_CHAR_REPORT_MAP_VAL,
    IDX_CHAR_HID_CTRL,     IDX_CHAR_HID_CTRL_VAL,
    IDX_CHAR_PROTO_MODE,   IDX_CHAR_PROTO_MODE_VAL,
    IDX_CHAR_BOOT_KB_IN,   IDX_CHAR_BOOT_KB_IN_VAL,
    IDX_CHAR_BOOT_KB_IN_CCC,
    IDX_CHAR_BOOT_KB_OUT,  IDX_CHAR_BOOT_KB_OUT_VAL,
    IDX_CHAR_REPORT,       IDX_CHAR_REPORT_VAL,
    IDX_CHAR_REPORT_CCC,
    IDX_CHAR_REPORT_REF,
    IDX_CHAR_REPORT_OUT,   IDX_CHAR_REPORT_OUT_VAL,
    IDX_CHAR_REPORT_OUT_REF,
    IDX_CHAR_CONSUMER,     IDX_CHAR_CONSUMER_VAL,
    IDX_CHAR_CONSUMER_CCC,
    IDX_CHAR_CONSUMER_REF,
    IDX_CHAR_SYSTEM,       IDX_CHAR_SYSTEM_VAL,
    IDX_CHAR_SYSTEM_CCC,
    IDX_CHAR_SYSTEM_REF,
    IDX_CHAR_MOUSE,        IDX_CHAR_MOUSE_VAL,
    IDX_CHAR_MOUSE_CCC,
    IDX_CHAR_MOUSE_REF,
    IDX_CHAR_ABS_MOUSE,    IDX_CHAR_ABS_MOUSE_VAL,
    IDX_CHAR_ABS_MOUSE_CCC,
    IDX_CHAR_ABS_MOUSE_REF,
    HID_IDX_NB,
};

static uint16_t hid_handle_table[HID_IDX_NB];
static esp_gatt_if_t s_gatts_if = ESP_GATT_IF_NONE;
static uint16_t s_hid_report_handle = 0;
static uint16_t s_hid_output_report_handle = 0;
static uint16_t s_boot_kb_input_handle = 0;
static uint16_t s_boot_kb_output_handle = 0;
static uint16_t s_proto_mode_handle = 0;
static uint16_t s_boot_kb_input_ccc_handle = 0;
static uint16_t s_hid_report_ccc_handle = 0;
static uint16_t s_consumer_report_handle = 0;
static uint16_t s_consumer_ccc_handle = 0;
static uint16_t s_system_report_handle = 0;
static uint16_t s_system_ccc_handle = 0;
static uint16_t s_mouse_report_handle = 0;
static uint16_t s_mouse_ccc_handle = 0;
static uint16_t s_abs_mouse_report_handle = 0;
static uint16_t s_abs_mouse_ccc_handle = 0;

static const esp_gatts_attr_db_t hid_attr_db[HID_IDX_NB] = {
    [IDX_SVC] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_PRI_SERVICE, PERM_R, sizeof(uint16_t), sizeof(uint16_t), (uint8_t *)&UUID_HID_SVC}},
    [IDX_CHAR_HID_INFO] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_CHAR_DECLARE, PERM_R, 1, 1, (uint8_t *)&PROP_READ}},
    [IDX_CHAR_HID_INFO_VAL] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_HID_INFORMATION, PERM_R_ENC, sizeof(hid_info_val), sizeof(hid_info_val), hid_info_val}},
    [IDX_CHAR_REPORT_MAP] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_CHAR_DECLARE, PERM_R, 1, 1, (uint8_t *)&PROP_READ}},
    [IDX_CHAR_REPORT_MAP_VAL] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_HID_REPORT_MAP, PERM_R_ENC, sizeof(hid_report_map), sizeof(hid_report_map), (uint8_t *)hid_report_map}},
    [IDX_CHAR_HID_CTRL] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_CHAR_DECLARE, PERM_R, 1, 1, (uint8_t *)&PROP_WRITE_NR}},
    [IDX_CHAR_HID_CTRL_VAL] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_HID_CONTROL_POINT, PERM_W_ENC, 1, 1, &hid_ctrl_val}},
    [IDX_CHAR_PROTO_MODE] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_CHAR_DECLARE, PERM_R, 1, 1, (uint8_t *)&PROP_RW_NR}},
    [IDX_CHAR_PROTO_MODE_VAL] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_HID_PROTO_MODE, PERM_RW_ENC, 1, 1, &proto_mode_val}},
    // Boot keyboard input report
    [IDX_CHAR_BOOT_KB_IN] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_CHAR_DECLARE, PERM_R, 1, 1, (uint8_t *)&PROP_READ_NOTIFY}},
    [IDX_CHAR_BOOT_KB_IN_VAL] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_HID_BOOT_KB_INPUT, PERM_R_ENC, sizeof(boot_kb_in_val), sizeof(boot_kb_in_val), boot_kb_in_val}},
    [IDX_CHAR_BOOT_KB_IN_CCC] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_CHAR_CLIENT_CONFIG, PERM_RW_ENC, sizeof(boot_kb_in_ccc_val), sizeof(boot_kb_in_ccc_val), (uint8_t *)&boot_kb_in_ccc_val}},
    // Boot keyboard output report
    [IDX_CHAR_BOOT_KB_OUT] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_CHAR_DECLARE, PERM_R, 1, 1, (uint8_t *)&PROP_READ_WRITE}},
    [IDX_CHAR_BOOT_KB_OUT_VAL] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_HID_BOOT_KB_OUTPUT, PERM_RW_ENC, sizeof(boot_kb_out_val), sizeof(boot_kb_out_val), boot_kb_out_val}},
    [IDX_CHAR_REPORT] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_CHAR_DECLARE, PERM_R, 1, 1, (uint8_t *)&PROP_READ_NOTIFY}},
    [IDX_CHAR_REPORT_VAL] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_HID_REPORT, PERM_R_ENC, sizeof(report_val), sizeof(report_val), report_val}},
    [IDX_CHAR_REPORT_CCC] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_CHAR_CLIENT_CONFIG, PERM_RW_ENC, sizeof(report_ccc_val), sizeof(report_ccc_val), (uint8_t *)&report_ccc_val}},
    [IDX_CHAR_REPORT_REF] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_RPT_REF_DESCR, PERM_R_ENC, sizeof(report_ref_val), sizeof(report_ref_val), report_ref_val}},
    [IDX_CHAR_REPORT_OUT] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_CHAR_DECLARE, PERM_R, 1, 1, (uint8_t *)&PROP_READ_WRITE}},
    [IDX_CHAR_REPORT_OUT_VAL] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_HID_REPORT, PERM_RW_ENC, sizeof(report_out_val), sizeof(report_out_val), report_out_val}},
    [IDX_CHAR_REPORT_OUT_REF] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_RPT_REF_DESCR, PERM_R_ENC, sizeof(report_out_ref_val), sizeof(report_out_ref_val), report_out_ref_val}},
    // Consumer control report (Report ID 2)
    [IDX_CHAR_CONSUMER] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_CHAR_DECLARE, PERM_R, 1, 1, (uint8_t *)&PROP_READ_NOTIFY}},
    [IDX_CHAR_CONSUMER_VAL] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_HID_REPORT, PERM_R_ENC, sizeof(consumer_val), sizeof(consumer_val), consumer_val}},
    [IDX_CHAR_CONSUMER_CCC] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_CHAR_CLIENT_CONFIG, PERM_RW_ENC, sizeof(consumer_ccc_val), sizeof(consumer_ccc_val), (uint8_t *)&consumer_ccc_val}},
    [IDX_CHAR_CONSUMER_REF] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_RPT_REF_DESCR, PERM_R_ENC, sizeof(consumer_ref_val), sizeof(consumer_ref_val), consumer_ref_val}},
    // System control report (Report ID 3)
    [IDX_CHAR_SYSTEM] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_CHAR_DECLARE, PERM_R, 1, 1, (uint8_t *)&PROP_READ_NOTIFY}},
    [IDX_CHAR_SYSTEM_VAL] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_HID_REPORT, PERM_R_ENC, sizeof(system_val), sizeof(system_val), &system_val}},
    [IDX_CHAR_SYSTEM_CCC] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_CHAR_CLIENT_CONFIG, PERM_RW_ENC, sizeof(system_ccc_val), sizeof(system_ccc_val), (uint8_t *)&system_ccc_val}},
    [IDX_CHAR_SYSTEM_REF] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_RPT_REF_DESCR, PERM_R_ENC, sizeof(system_ref_val), sizeof(system_ref_val), system_ref_val}},
    // Mouse report (Report ID 4)
    [IDX_CHAR_MOUSE] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_CHAR_DECLARE, PERM_R, 1, 1, (uint8_t *)&PROP_READ_NOTIFY}},
    [IDX_CHAR_MOUSE_VAL] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_HID_REPORT, PERM_R_ENC, sizeof(mouse_val), sizeof(mouse_val), mouse_val}},
    [IDX_CHAR_MOUSE_CCC] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_CHAR_CLIENT_CONFIG, PERM_RW_ENC, sizeof(mouse_ccc_val), sizeof(mouse_ccc_val), (uint8_t *)&mouse_ccc_val}},
    [IDX_CHAR_MOUSE_REF] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_RPT_REF_DESCR, PERM_R_ENC, sizeof(mouse_ref_val), sizeof(mouse_ref_val), mouse_ref_val}},
    // Absolute mouse report (Report ID 5)
    [IDX_CHAR_ABS_MOUSE] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_CHAR_DECLARE, PERM_R, 1, 1, (uint8_t *)&PROP_READ_NOTIFY}},
    [IDX_CHAR_ABS_MOUSE_VAL] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_HID_REPORT, PERM_R_ENC, sizeof(abs_mouse_val), sizeof(abs_mouse_val), abs_mouse_val}},
    [IDX_CHAR_ABS_MOUSE_CCC] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_CHAR_CLIENT_CONFIG, PERM_RW_ENC, sizeof(abs_mouse_ccc_val), sizeof(abs_mouse_ccc_val), (uint8_t *)&abs_mouse_ccc_val}},
    [IDX_CHAR_ABS_MOUSE_REF] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&UUID_RPT_REF_DESCR, PERM_R_ENC, sizeof(abs_mouse_ref_val), sizeof(abs_mouse_ref_val), abs_mouse_ref_val}},
};

#ifdef USE_BLE_KB_REMOTE_IDENTITY
// Who the active host reads that this is: its TV's own remote for one with remote_identity:,
// or as ever this keyboard, whose stack gives its kind of device as 0.
static esp_err_t describe_maker(uint8_t slot) {
    const RemoteIdentity *who = s_instance->remote_identity_of(slot);
    esp_err_t err = esp_ble_gap_set_device_name(who == nullptr ? s_instance->device_name().c_str() : who->name);
    if (err == ESP_OK)
        err = esp_ble_gap_config_local_icon(who == nullptr ? 0 : s_instance->get_host_slot_config(slot).appearance);
    if (err == ESP_OK)
        err = esp_ble_gatts_set_attr_value(dis_handle_table[DIS_IDX_PNP_VAL], sizeof(pnp_id_val),
                                           who == nullptr || who->ids[0] == 0 ? pnp_id_val : who->ids);
    return err;
}

#endif
#ifdef USE_BLE_KB_REMOTE_CODES
// Which reports the active host gets to read of. One with remote_codes: has the report of
// its TV's own remote where the others have the absolute mouse, the last part of
// hid_report_map: the same characteristic with another number, so that nothing is moved or
// added for a host that keeps an older copy of the rest.
static void describe_reports() {
    if (s_instance == nullptr || hid_handle_table[IDX_SVC] == 0) return;  // not up yet, and asked again once it is
    uint8_t slot;
    do {
        slot = s_instance->active_host_slot();
        const RemoteCodes *codes = s_instance->remote_codes_of(slot);
        uint8_t reference[2] = {codes == nullptr ? abs_mouse_ref_val[0] : codes->id, abs_mouse_ref_val[1]};
        esp_err_t err;
        if (codes == nullptr) {
            err = esp_ble_gatts_set_attr_value(hid_handle_table[IDX_CHAR_REPORT_MAP_VAL], sizeof(hid_report_map), hid_report_map);
        } else {
            std::vector<uint8_t> map(hid_report_map, hid_report_map + sizeof(hid_report_map) - REMOTE_CODES_LEN);
            map.insert(map.end(), codes->description, codes->description + codes->len);
            err = esp_ble_gatts_set_attr_value(hid_handle_table[IDX_CHAR_REPORT_MAP_VAL], map.size(), map.data());
        }
        if (err == ESP_OK)
            err = esp_ble_gatts_set_attr_value(hid_handle_table[IDX_CHAR_ABS_MOUSE_REF], sizeof(reference), reference);
#ifdef USE_BLE_KB_REMOTE_IDENTITY
        if (err == ESP_OK) err = describe_maker(slot);
#endif
        if (err != ESP_OK) ESP_LOGE(TAG, "GATTS: Slot %u's reports weren't set: %s", slot, esp_err_to_name(err));
        // Another task may have switched host and set that one's before these.
    } while (slot != s_instance->active_host_slot());
}

#endif
// Service instance IDs for create_attr_tab
#define SVC_INST_DIS  0
#define SVC_INST_BAS  1
#define SVC_INST_HID  2

static uint8_t s_services_started = 0;

// ── GATTS Event Handler ──────────────────────────────────────────────────────
static void gatts_event_handler(esp_gatts_cb_event_t event, esp_gatt_if_t gatts_if, esp_ble_gatts_cb_param_t *param) {
#ifdef USE_BLE_KB_REMOTE_LEARN
    if (s_instance != nullptr && s_instance->learn_server_(event, param)) return;
#endif
    switch (event) {
        case ESP_GATTS_REG_EVT:
            s_gatts_if = gatts_if;
            esp_ble_gap_set_device_name(s_instance ? s_instance->device_name().c_str() : "ESP32 BLE KB");
            // Create each service as a separate attribute table
            esp_ble_gatts_create_attr_tab(dis_attr_db, gatts_if, DIS_IDX_NB, SVC_INST_DIS);
            esp_ble_gatts_create_attr_tab(bas_attr_db, gatts_if, BAS_IDX_NB, SVC_INST_BAS);
            esp_ble_gatts_create_attr_tab(hid_attr_db, gatts_if, HID_IDX_NB, SVC_INST_HID);
            break;
        case ESP_GATTS_CREAT_ATTR_TAB_EVT: {
            if (param->add_attr_tab.status != ESP_GATT_OK) {
                ESP_LOGE(TAG, "GATTS: Attr table create failed (svc=%u status=%d)",
                         param->add_attr_tab.svc_inst_id, param->add_attr_tab.status);
                break;
            }
            uint8_t svc_id = param->add_attr_tab.svc_inst_id;
            if (svc_id == SVC_INST_DIS) {
                memcpy(dis_handle_table, param->add_attr_tab.handles, sizeof(dis_handle_table));
                esp_ble_gatts_start_service(dis_handle_table[DIS_IDX_SVC]);
            } else if (svc_id == SVC_INST_BAS) {
                memcpy(bas_handle_table, param->add_attr_tab.handles, sizeof(bas_handle_table));
                esp_ble_gatts_start_service(bas_handle_table[BAS_IDX_SVC]);
            } else if (svc_id == SVC_INST_HID) {
                memcpy(hid_handle_table, param->add_attr_tab.handles, sizeof(hid_handle_table));
                s_proto_mode_handle = hid_handle_table[IDX_CHAR_PROTO_MODE_VAL];
                s_boot_kb_input_handle = hid_handle_table[IDX_CHAR_BOOT_KB_IN_VAL];
                s_boot_kb_input_ccc_handle = hid_handle_table[IDX_CHAR_BOOT_KB_IN_CCC];
                s_boot_kb_output_handle = hid_handle_table[IDX_CHAR_BOOT_KB_OUT_VAL];
                s_hid_report_handle = hid_handle_table[IDX_CHAR_REPORT_VAL];
                s_hid_report_ccc_handle = hid_handle_table[IDX_CHAR_REPORT_CCC];
                s_hid_output_report_handle = hid_handle_table[IDX_CHAR_REPORT_OUT_VAL];
                s_consumer_report_handle = hid_handle_table[IDX_CHAR_CONSUMER_VAL];
                s_consumer_ccc_handle = hid_handle_table[IDX_CHAR_CONSUMER_CCC];
                s_system_report_handle = hid_handle_table[IDX_CHAR_SYSTEM_VAL];
                s_system_ccc_handle = hid_handle_table[IDX_CHAR_SYSTEM_CCC];
                s_mouse_report_handle = hid_handle_table[IDX_CHAR_MOUSE_VAL];
                s_mouse_ccc_handle = hid_handle_table[IDX_CHAR_MOUSE_CCC];
                s_abs_mouse_report_handle = hid_handle_table[IDX_CHAR_ABS_MOUSE_VAL];
                s_abs_mouse_ccc_handle = hid_handle_table[IDX_CHAR_ABS_MOUSE_CCC];
                esp_ble_gatts_start_service(hid_handle_table[IDX_SVC]);
            }
            break;
        }
        case ESP_GATTS_START_EVT:
            s_services_started++;
            ESP_LOGD(TAG, "GATTS: Service started (%u/3)", s_services_started);
            if (s_services_started < 3) break;
            ESP_LOGI(TAG, "GATTS: All services started (DIS + BAS + HID)");
            do_start_advertising();
            break;
        case ESP_GATTS_CONNECT_EVT: {
#ifdef USE_BLE_KB_USB
            // A host that was already connecting when the switch to the USB port
            // stopped advertising: the keys are the PC's now, so it goes at once.
            if (s_instance != nullptr && s_instance->usb_slot_active()) {
                ESP_LOGW(TAG, "GATTS: A host connected while the USB port is the host; closing it");
                s_adv_running = false;
                esp_ble_gatts_close(gatts_if, param->connect.conn_id);
                break;
            }
#endif
            ESP_LOGI(TAG, "GATTS: Connected");
            s_adv_running = false;   // the controller stops advertising on connect
            if (s_instance) {
                s_link_slot_certain = s_instance->slot_certain_();
                s_instance->set_connected(true, param->connect.conn_id,
                                          (int8_t) s_instance->slot_called_(param->connect.remote_bda));
                memcpy(s_instance->peer_addr_, param->connect.remote_bda, sizeof(esp_bd_addr_t));
                s_instance->queue_host_mac_update();
            }
            proto_mode_val = 0x01;
            report_ccc_val = 0;
            boot_kb_in_ccc_val = 0;
            consumer_ccc_val = 0;
            system_ccc_val = 0;
            mouse_ccc_val = 0;
            abs_mouse_ccc_val = 0;
            battery_ccc_val = 0;
            request_host_friendly_conn_params(param->connect.remote_bda);
            // Ask for encryption only when this peer has no bond yet.
            //
            // On a peripheral, esp_ble_set_encryption() does not mean "encrypt with
            // the key we already have". btm_ble_set_encryption() (btm_ble.c) falls
            // through every sec_act to SMP_Pair(), which as slave sends a security
            // request and parks the device record in BTM_SEC_STATE_AUTHENTICATING —
            // it notices the peer already holds an LTK and does it anyway. That
            // opened a timeable SMP procedure on every single reconnect.
            //
            // It cost real bonds. If the link drops while that procedure is open the
            // stack completes it as SMP_CONN_TOUT, and Bluedroid deletes the bond
            // from flash on almost any pairing failure (btc_dm.c,
            // btc_dm_ble_auth_cmpl_evt). The host keeps its own copy of the key, so
            // it never re-pairs itself and has to be paired again by hand. A TV that
            // sleeps hits that window often enough to lose its bond every few days.
            //
            // Skipping it for a bonded peer is safe: every HID attribute is
            // encryption-gated (PERM_R_ENC / PERM_W_ENC / PERM_RW_ENC), so a host
            // that does not encrypt on its own is refused the moment it touches the
            // HID service and encrypts then. First-time pairing still asks, which is
            // the case that actually needs the request.
            if (s_instance != nullptr && s_instance->peer_is_bonded(param->connect.remote_bda)) {
                ESP_LOGD(TAG, "GATTS: Peer bonded; the host starts encryption");
            } else {
                esp_ble_sec_act_t sec_act = s_require_mitm ? ESP_BLE_SEC_ENCRYPT_MITM : ESP_BLE_SEC_ENCRYPT_NO_MITM;
                esp_ble_set_encryption(param->connect.remote_bda, sec_act);
            }
            break;
        }
        case ESP_GATTS_DISCONNECT_EVT: {
#ifdef USE_BLE_KB_USB
            // The host closed just above, while the USB port holds the link: that
            // link is not this one, so it is left alone.
            if (s_instance != nullptr && s_instance->usb_linked()) {
                ESP_LOGD(TAG, "GATTS: A closed host left; the USB port keeps the link");
                break;
            }
#endif
            ESP_LOGI(TAG, "GATTS: Disconnected");
            uint8_t dc_reason = param->disconnect.reason;
            {
                char peer_str[18] = "??:??:??:??:??:??";
                if (s_instance) format_bd_addr(s_instance->peer_addr_, peer_str);
                ESP_LOGD(TAG, "GATTS: Disconnect reason 0x%02X (peer %s)", dc_reason, peer_str);
            }

            // An encryption-related disconnect from a host we know may mean its bond
            // has gone stale — the peer no longer holds a key that matches ours.
            //
            // Only 0x06 (PIN or Key Missing) actually says that. 0x05 (Auth Failure)
            // is what a peer sends when encryption could not complete for any reason,
            // including a security-procedure collision, and 0x3D (MIC Failure) is a
            // radio-layer symptom — one corrupt-but-CRC-valid packet, or Wi-Fi/BLE
            // coexistence pressure, on a device that also serves a web page. Treating
            // either as proof of a stale key throws away a working bond that would
            // have re-encrypted fine on the next attempt, and the host then has to be
            // paired again by hand. So the bond is kept and only the log says so.
            //
            // Deliberately not written to the bond log: a host in a bad spot can drop
            // this way every few seconds, and each record is an NVS write. That is an
            // unbounded write path driven by a peer's behaviour rather than the user's,
            // and it would churn the eight-slot ring until the record worth keeping
            // scrolled out of it.
            if (s_instance && (dc_reason == 0x05 || dc_reason == 0x06 || dc_reason == 0x3D)) {
                bool is_zero = true;
                for (int i = 0; i < 6; i++) {
                    if (s_instance->peer_addr_[i] != 0) { is_zero = false; break; }
                }
                // Matched through find_slot_for_peer rather than a raw compare, so a
                // host that came back on a rotated address cannot aim this at the
                // wrong slot.
                int8_t hit = is_zero ? -1 : s_instance->find_slot_for_peer(s_instance->peer_addr_);
                if (hit >= 0) {
                    uint8_t i = (uint8_t) hit;
                    if (dc_reason == 0x06) {
                        ESP_LOGW(TAG, "GATTS: Slot %u lost our key (0x06); removing the bond", i);
                        s_instance->remove_host_bonds_(i, s_instance->peer_addr_, false);
                        s_instance->queue_bond_log(BOND_LOSS_DISCONNECT, dc_reason, i,
                                                   s_instance->peer_addr_);
                    } else {
                        ESP_LOGW(TAG, "GATTS: Encryption disconnect 0x%02X, slot %u; bond kept", dc_reason, i);
                    }
                }
            }

            if (s_instance) {
                s_instance->set_connected(false, 0);
                // Host-side unpair often appears only as disconnect.
                s_instance->queue_paired_state(false);
                s_instance->rssi_pending_ = false;
                s_instance->pending_rssi_nan_ = true;
                s_instance->queue_host_mac_update();
                // Nothing may act on this address until the next connect fills it
                // in. Left standing, it would let a disconnect that arrives without
                // a fresh connect point bond removal at whoever was here last.
                // Safe to clear: both readers (publish_host_mac_,
                // remember_host_identity_) return early once disconnected.
                memset(s_instance->peer_addr_, 0, sizeof(esp_bd_addr_t));
            }
            proto_mode_val = 0x01;
            report_ccc_val = 0;
            boot_kb_in_ccc_val = 0;
            consumer_ccc_val = 0;
            system_ccc_val = 0;
            mouse_ccc_val = 0;
            abs_mouse_ccc_val = 0;
            battery_ccc_val = 0;
            do_start_advertising();
            break;
        }
        case ESP_GATTS_WRITE_EVT:
            if (param->write.handle == s_proto_mode_handle && param->write.len > 0) {
                proto_mode_val = param->write.value[0];
                ESP_LOGD(TAG, "GATTS: Protocol mode set to 0x%02X", proto_mode_val);
            }
            if (param->write.handle == s_hid_report_ccc_handle && param->write.len >= 2) {
                report_ccc_val = static_cast<uint16_t>(param->write.value[0]) |
                                 (static_cast<uint16_t>(param->write.value[1]) << 8);
                ESP_LOGD(TAG, "GATTS: Report input CCC=0x%04X", report_ccc_val);
            }
            if (param->write.handle == s_boot_kb_input_ccc_handle && param->write.len >= 2) {
                boot_kb_in_ccc_val = static_cast<uint16_t>(param->write.value[0]) |
                                     (static_cast<uint16_t>(param->write.value[1]) << 8);
                ESP_LOGD(TAG, "GATTS: Boot KB input CCC=0x%04X", boot_kb_in_ccc_val);
            }
            if (param->write.handle == s_consumer_ccc_handle && param->write.len >= 2) {
                consumer_ccc_val = static_cast<uint16_t>(param->write.value[0]) |
                                   (static_cast<uint16_t>(param->write.value[1]) << 8);
                ESP_LOGI(TAG, "GATTS: Consumer CCC=0x%04X (media keys)", consumer_ccc_val);
            }
            if (param->write.handle == s_system_ccc_handle && param->write.len >= 2) {
                system_ccc_val = static_cast<uint16_t>(param->write.value[0]) |
                                 (static_cast<uint16_t>(param->write.value[1]) << 8);
                ESP_LOGI(TAG, "GATTS: System CCC=0x%04X (power/sleep)", system_ccc_val);
            }
            if (param->write.handle == s_mouse_ccc_handle && param->write.len >= 2) {
                mouse_ccc_val = static_cast<uint16_t>(param->write.value[0]) |
                                (static_cast<uint16_t>(param->write.value[1]) << 8);
                ESP_LOGI(TAG, "GATTS: Mouse CCC=0x%04X", mouse_ccc_val);
            }
            if (param->write.handle == s_abs_mouse_ccc_handle && param->write.len >= 2) {
                abs_mouse_ccc_val = static_cast<uint16_t>(param->write.value[0]) |
                                    (static_cast<uint16_t>(param->write.value[1]) << 8);
                ESP_LOGI(TAG, "GATTS: Abs mouse CCC=0x%04X (absolute pointer)", abs_mouse_ccc_val);
#ifdef USE_BLE_KB_REMOTE_CODES
                if (s_instance) s_instance->remote_codes_wanted_((abs_mouse_ccc_val & 0x0001) != 0);
#endif
            }
            if (param->write.handle == bas_handle_table[BAS_IDX_BAT_CCC] && param->write.len >= 2) {
                battery_ccc_val = static_cast<uint16_t>(param->write.value[0]) |
                                  (static_cast<uint16_t>(param->write.value[1]) << 8);
                ESP_LOGI(TAG, "GATTS: Battery CCC=0x%04X", battery_ccc_val);
                // A fresh subscriber holds only whatever the attribute read gave
                // it, which for a host that connected before the first reading is
                // the startup default. Push the current level now instead of
                // waiting for it to change.
                if ((battery_ccc_val & 0x0001) != 0 && s_instance) s_instance->queue_battery_notify();
            }
            if ((param->write.handle == s_hid_output_report_handle || param->write.handle == s_boot_kb_output_handle) &&
                param->write.len > 0) {
                ESP_LOGD(TAG, "GATTS: Keyboard LED report 0x%02X", param->write.value[0]);
                if (s_instance) s_instance->queue_led_state(param->write.value[0]);
            }
            break;
#ifdef USE_BLE_KB_REMOTE_CODES
        case ESP_GATTS_READ_EVT:  // the stack has answered it
            if (param->read.handle == hid_handle_table[IDX_CHAR_REPORT_MAP_VAL] && param->read.offset == 0 && s_instance)
                s_instance->remote_codes_read_();
#ifdef USE_BLE_KB_REMOTE_IDENTITY
            if ((param->read.handle == dis_handle_table[DIS_IDX_PNP_VAL] || param->read.handle == dis_handle_table[DIS_IDX_MFR_VAL]) && s_instance)
                s_instance->remote_identity_read_(param->read.handle == dis_handle_table[DIS_IDX_PNP_VAL]);
#endif
            break;
#endif
        default:
            break;
    }
}

// ── Multi-Host Slot Management ──────────────────────────────────────────────

void EspidfBleKeyboard::generate_slot_addrs_() {
    // Generate random static BLE addresses for each slot and persist to NVS.
    // Random static addresses have the two MSBs set to 11.
    nvs_handle_t handle;
    if (nvs_open("espidf_ble_kb", NVS_READWRITE, &handle) != ESP_OK) return;

    for (uint8_t i = 0; i < MAX_HOST_SLOTS; i++) {
        char key[16];
        snprintf(key, sizeof(key), "slot%u_laddr", i);
#ifdef USE_BLE_KB_REMOTE_IDENTITY
        // As its TV's remote it is another device than the keyboard: see new_slot_addr_().
        if (remote_identity_of(i) != nullptr) snprintf(key, sizeof(key), "slot%u_raddr", i);
#endif
        size_t len = sizeof(esp_bd_addr_t);
        if (nvs_get_blob(handle, key, slot_addrs_[i], &len) == ESP_OK) {
            ESP_LOGI(TAG, "Loaded slot %u local addr: %02X:%02X:%02X:%02X:%02X:%02X", i,
                     slot_addrs_[i][0], slot_addrs_[i][1], slot_addrs_[i][2],
                     slot_addrs_[i][3], slot_addrs_[i][4], slot_addrs_[i][5]);
        } else {
            // Generate new random static address
            esp_fill_random(slot_addrs_[i], 6);
            slot_addrs_[i][0] |= 0xC0;  // MSBs = 11 → random static
            nvs_set_blob(handle, key, slot_addrs_[i], sizeof(esp_bd_addr_t));
            ESP_LOGI(TAG, "Generated slot %u local addr: %02X:%02X:%02X:%02X:%02X:%02X", i,
                     slot_addrs_[i][0], slot_addrs_[i][1], slot_addrs_[i][2],
                     slot_addrs_[i][3], slot_addrs_[i][4], slot_addrs_[i][5]);
        }
    }
    nvs_commit(handle);
    nvs_close(handle);
}

void EspidfBleKeyboard::load_host_slots_() {
    nvs_handle_t handle;
    if (nvs_open("espidf_ble_kb", NVS_READONLY, &handle) != ESP_OK) return;

    uint8_t slot_count = 0;
    if (nvs_get_u8(handle, "host_cnt", &slot_count) == ESP_OK) {
        for (uint8_t i = 0; i < slot_count && i < MAX_HOST_SLOTS; i++) {
            char key[16];
            snprintf(key, sizeof(key), "host%u_addr", i);
            size_t len = sizeof(esp_bd_addr_t);
            if (nvs_get_blob(handle, key, hosts_[i].addr, &len) == ESP_OK) {
                hosts_[i].occupied = true;
                snprintf(key, sizeof(key), "host%u_type", i);
                uint8_t addr_type = 0;
                if (nvs_get_u8(handle, key, &addr_type) == ESP_OK) {
                    hosts_[i].addr_type = (esp_ble_addr_type_t) addr_type;
                }
                snprintf(key, sizeof(key), "host%u_id", i);
                size_t id_len = sizeof(esp_bd_addr_t);
                hosts_[i].has_identity =
                    nvs_get_blob(handle, key, hosts_[i].identity, &id_len) == ESP_OK;
                ESP_LOGI(TAG, "Loaded host slot %u: %02X:%02X:%02X:%02X:%02X:%02X", i,
                         hosts_[i].addr[0], hosts_[i].addr[1], hosts_[i].addr[2],
                         hosts_[i].addr[3], hosts_[i].addr[4], hosts_[i].addr[5]);
            }
        }
    }

    uint8_t active = 0;
    if (nvs_get_u8(handle, "host_act", &active) == ESP_OK && active < MAX_HOST_SLOTS) {
        active_slot_ = active;
    }

    nvs_close(handle);

    // Up to 1.24.0 a slot could be given the identity of another slot's host. It gets
    // its own again when its host connects.
    for (uint8_t i = 0; i < MAX_HOST_SLOTS; i++) {
        for (uint8_t j = 0; j < MAX_HOST_SLOTS && hosts_[i].occupied && hosts_[i].has_identity; j++) {
            if (j == i || !hosts_[j].occupied) continue;
            if (memcmp(hosts_[i].identity, hosts_[j].addr, sizeof(esp_bd_addr_t)) != 0) continue;
            ESP_LOGW(TAG, "Host slot %u held the identity of slot %u's host; dropped", i, j);
            hosts_[i].has_identity = false;
        }
    }
}

bool EspidfBleKeyboard::peer_is_bonded(const esp_bd_addr_t addr) const {
    bool found = false;
    with_bond_list([&](const esp_ble_bond_dev_t *list, int count) {
        for (int i = 0; i < count && !found; i++) {
            const auto &dev = list[i];
            // The connection address, and the identity the record was filed under —
            // a host that rotates its address is bonded under the latter, so a peer
            // arriving on a fresh RPA matches only the second test.
            found = memcmp(dev.bd_addr, addr, sizeof(esp_bd_addr_t)) == 0 ||
                    ((dev.bond_key.key_mask & ESP_BLE_ID_KEY_MASK) != 0 &&
                     memcmp(dev.bond_key.pid_key.static_addr, addr, sizeof(esp_bd_addr_t)) == 0);
        }
    });
    return found;
}

bool EspidfBleKeyboard::host_slot_bonded(uint8_t slot) const {
    if (slot >= MAX_HOST_SLOTS || !hosts_[slot].occupied) return false;
    // The address the slot stores is only what the host last connected with, and
    // a phone rotates that every ~15 minutes while the stack keeps filing the bond
    // under the identity address. Checking `addr` alone reported every phone here
    // as unbonded — two healthy hosts were flagged by the boot census before this
    // was fixed. So try the identity too, the same order find_slot_for_peer uses.
    if (peer_is_bonded(hosts_[slot].addr)) return true;
    if (hosts_[slot].has_identity && peer_is_bonded(hosts_[slot].identity)) return true;
    esp_bd_addr_t identity;
    if (peer_identity_addr(hosts_[slot].addr, identity) && peer_is_bonded(identity)) return true;
    return false;
}

void format_bd_addr(const esp_bd_addr_t addr, char out[18]) {
    snprintf(out, 18, "%02X:%02X:%02X:%02X:%02X:%02X",
             addr[0], addr[1], addr[2], addr[3], addr[4], addr[5]);
}

// ── Bond-loss recorder ───────────────────────────────────────────────────────
// A bond can vanish days before anyone tries the host again, by which time the
// log that would have explained it is gone. NVS is the only place a reason
// survives that gap, so every removal writes one record here.

void EspidfBleKeyboard::bond_log_init_() {
    nvs_handle_t handle;
    if (nvs_open("espidf_ble_kb", NVS_READWRITE, &handle) != ESP_OK) return;

    size_t len = sizeof(bond_log_);
    // A blob of a different size came from a different build of this struct.
    // Start clean rather than reinterpret bytes that no longer mean what they did.
    if (nvs_get_blob(handle, "bondlog", &bond_log_, &len) != ESP_OK || len != sizeof(bond_log_))
        bond_log_ = BondLogBlob{};

    bond_log_.boot_seq++;
    nvs_set_blob(handle, "bondlog", &bond_log_, sizeof(bond_log_));
    nvs_commit(handle);
    nvs_close(handle);

    ESP_LOGI(TAG, "Bond log: boot #%lu, %u past event(s) on record",
             (unsigned long) bond_log_.boot_seq, (unsigned) bond_log_.count);
}

void EspidfBleKeyboard::bond_log_save_() {
    nvs_handle_t handle;
    if (nvs_open("espidf_ble_kb", NVS_READWRITE, &handle) != ESP_OK) return;
    nvs_set_blob(handle, "bondlog", &bond_log_, sizeof(bond_log_));
    nvs_commit(handle);
    nvs_close(handle);
}

void EspidfBleKeyboard::bond_log_record(uint8_t cause, uint8_t reason, uint8_t slot,
                                        const esp_bd_addr_t addr) {
    esp_bd_addr_t peer{};
    if (addr != nullptr) memcpy(peer, addr, sizeof(esp_bd_addr_t));
    char peer_str[18];
    format_bd_addr(peer, peer_str);

    // One record per cause per peer per boot. Several of these are driven by what
    // a peer does rather than by the user — a device that keeps failing to pair,
    // or one being turned away from a taken slot, retries as fast as it likes —
    // and every record is an NVS write. Without this, such a device could write
    // flash in a loop and push the record worth keeping out of the ring. The
    // first occurrence is the one that carries the information; the repeats only
    // say it is still happening, which the log already does.
    if (bond_log_.count > 0) {
        uint8_t newest = (uint8_t) ((bond_log_.head + BOND_LOG_SLOTS - 1) % BOND_LOG_SLOTS);
        const BondLossRecord &p = bond_log_.rec[newest];
        if (p.cause == cause && p.boot_seq == bond_log_.boot_seq &&
            memcmp(p.addr, peer, sizeof(esp_bd_addr_t)) == 0) {
            ESP_LOGW(TAG, "Bond log: cause=%u reason=0x%02X addr=%s seen this boot",
                     (unsigned) cause, (unsigned) reason, peer_str);
            return;
        }
    }

    BondLossRecord &r = bond_log_.rec[bond_log_.head];
    r.cause = cause;
    r.reason = reason;
    r.slot = slot;
    memcpy(r.addr, peer, sizeof(esp_bd_addr_t));
    r.uptime_s = millis() / 1000;
    r.boot_seq = bond_log_.boot_seq;

    bond_log_.head = (uint8_t) ((bond_log_.head + 1) % BOND_LOG_SLOTS);
    if (bond_log_.count < BOND_LOG_SLOTS) bond_log_.count++;
    bond_log_save_();

    ESP_LOGW(TAG, "Bond log: cause=%u reason=0x%02X slot=%u addr=%s (boot #%lu, +%lus)",
             (unsigned) cause, (unsigned) reason, (unsigned) slot, peer_str,
             (unsigned long) r.boot_seq, (unsigned long) r.uptime_s);
}

std::string EspidfBleKeyboard::bond_log_json() const {
    std::string json = "{\"boot\":";
    json += std::to_string(bond_log_.boot_seq);
    json += ",\"events\":[";
    // Newest first. Whoever opens this has just found a host unpaired and wants
    // the last thing that happened, not the oldest thing still remembered.
    for (uint8_t i = 0; i < bond_log_.count; i++) {
        uint8_t idx = (uint8_t) ((bond_log_.head + BOND_LOG_SLOTS - 1 - i) % BOND_LOG_SLOTS);
        const BondLossRecord &r = bond_log_.rec[idx];
        char addr_str[18];
        format_bd_addr(r.addr, addr_str);
        char buf[160];
        snprintf(buf, sizeof(buf),
                 "%s{\"cause\":%u,\"reason\":%u,\"slot\":%d,\"addr\":\"%s\","
                 "\"uptime\":%lu,\"boot\":%lu}",
                 i ? "," : "", (unsigned) r.cause, (unsigned) r.reason,
                 r.slot == 0xFF ? -1 : (int) r.slot, addr_str,
                 (unsigned long) r.uptime_s, (unsigned long) r.boot_seq);
        json += buf;
    }
    json += "]}";
    return json;
}

void EspidfBleKeyboard::bond_census_() {
    with_bond_list([](const esp_ble_bond_dev_t *list, int count) {
        ESP_LOGI(TAG, "Bond census: the stack holds %d bond(s)", count);
        for (int i = 0; i < count; i++) {
            char addr_str[18];
            format_bd_addr(list[i].bd_addr, addr_str);
            ESP_LOGI(TAG, "Bond census: bonded %s", addr_str);
        }
    });

    // An occupied slot with no bond is the signature of a bond that went away
    // while nothing was watching. If this component removed it, a record from
    // that moment is already here saying why; if not, this is the only trace
    // there will ever be.
    for (uint8_t slot = 0; slot < MAX_HOST_SLOTS; slot++) {
        if (!hosts_[slot].occupied || host_slot_bonded(slot)) continue;
        char addr_str[18];
        format_bd_addr(hosts_[slot].addr, addr_str);
        ESP_LOGW(TAG, "Bond census: slot %u (%s) has no bond; pair it again", slot, addr_str);

        // The condition persists across reboots, so recording it every boot would
        // fill the ring with copies of itself and push the event that caused it
        // out the far end. Once per address is the whole value.
        bool already = false;
        for (uint8_t i = 0; i < bond_log_.count && !already; i++) {
            const BondLossRecord &r = bond_log_.rec[i];
            already = r.cause == BOND_LOSS_MISSING &&
                      memcmp(r.addr, hosts_[slot].addr, sizeof(esp_bd_addr_t)) == 0;
        }
        if (!already) bond_log_record(BOND_LOSS_MISSING, 0, slot, hosts_[slot].addr);
    }
}

bool EspidfBleKeyboard::peer_id_keys_(const esp_bd_addr_t addr, esp_ble_pid_keys_t &out) const {
    bool found = false;
    with_bond_list([&](const esp_ble_bond_dev_t *list, int count) {
        for (int i = 0; i < count && !found; i++) {
            const auto &dev = list[i];
            // A peer sends its ID key only if it distributed one, and everything this
            // resolves — the identity address, the IRK — lives inside that key.
            if ((dev.bond_key.key_mask & ESP_BLE_ID_KEY_MASK) == 0) continue;
            // Match either way round: callers hold the connection address at connect
            // time, but a stored slot may already have been matched to the identity.
            if (memcmp(dev.bd_addr, addr, sizeof(esp_bd_addr_t)) == 0 ||
                memcmp(dev.bond_key.pid_key.static_addr, addr, sizeof(esp_bd_addr_t)) == 0) {
                memcpy(&out, &dev.bond_key.pid_key, sizeof(esp_ble_pid_keys_t));
                found = true;
            }
        }
    });
    return found;
}

bool EspidfBleKeyboard::peer_identity_addr(const esp_bd_addr_t addr, esp_bd_addr_t &out) const {
    esp_ble_pid_keys_t keys;
    if (!peer_id_keys_(addr, keys)) return false;
    // An ID key with no address in it leaves nothing stable to report — say so
    // rather than hand back six zeroes.
    bool identity_set = false;
    for (int b = 0; b < 6; b++) {
        if (keys.static_addr[b] != 0) { identity_set = true; break; }
    }
    if (!identity_set) return false;
    memcpy(out, keys.static_addr, sizeof(esp_bd_addr_t));
    return true;
}

bool EspidfBleKeyboard::peer_irk(const esp_bd_addr_t addr, uint8_t out[16]) const {
    esp_ble_pid_keys_t keys;
    if (!peer_id_keys_(addr, keys)) return false;
    // Same reasoning as the identity address above: an all-zero key is not one, and
    // handing back sixteen zeroes would look like a real answer to whatever is
    // being fed with it.
    bool irk_set = false;
    for (int b = 0; b < 16; b++) {
        if (keys.irk[b] != 0) { irk_set = true; break; }
    }
    if (!irk_set) return false;
    // Reversed, deliberately. Bluedroid keeps the IRK in the order it arrived over
    // the air, which is least-significant byte first — see SMP_Encrypt() in
    // smp_keys.c, which does REVERSE_ARRAY_TO_STREAM on the key before handing it
    // to AES. Everything that consumes an IRK as text wants the other order:
    // ESPHome's resolve_irk() memcpy's the configured hex straight in as the AES
    // key, and Home Assistant's private_ble_device does the same. Handing over the
    // stored order produces a key that looks perfectly valid and matches nothing.
    for (int b = 0; b < 16; b++) out[b] = keys.irk[15 - b];
    return true;
}

int8_t EspidfBleKeyboard::find_slot_for_peer(const esp_bd_addr_t peer) const {
    // Copied first: peer_addr_ is often what is asked about, and a disconnect clears it.
    esp_bd_addr_t addr;
    memcpy(addr, peer, sizeof(esp_bd_addr_t));
    auto slot_where = [this](auto &&is_it) -> int8_t {
        for (uint8_t i = 0; i < MAX_HOST_SLOTS; i++)
            if (hosts_[i].occupied && is_it(hosts_[i])) return (int8_t) i;
        return -1;
    };
    // Raw match first — it is free, and covers every host that uses a public
    // address as well as a slot whose stored address has not rotated yet.
    int8_t slot = slot_where([&](const HostSlot &h) { return memcmp(h.addr, addr, sizeof(esp_bd_addr_t)) == 0; });
    if (slot >= 0) return slot;

    // Otherwise by identity, so a phone that came back on a fresh resolvable address
    // is still recognised as the host that owns the slot.
    with_bond_list([&](const esp_ble_bond_dev_t *list, int count) {
        // The identity of the host bonded under an address, or nullptr. Matched either
        // way round, as peer_id_keys_() does.
        static const esp_bd_addr_t none = {};
        auto identity_of = [&](const esp_bd_addr_t a) -> const uint8_t * {
            for (int i = 0; i < count; i++) {
                const auto &dev = list[i];
                if ((dev.bond_key.key_mask & ESP_BLE_ID_KEY_MASK) == 0) continue;
                const uint8_t *id = dev.bond_key.pid_key.static_addr;
                if (memcmp(dev.bd_addr, a, sizeof(esp_bd_addr_t)) != 0 && memcmp(id, a, sizeof(esp_bd_addr_t)) != 0) continue;
                return memcmp(id, none, sizeof(esp_bd_addr_t)) != 0 ? id : nullptr;
            }
            return nullptr;
        };
        const uint8_t *id = identity_of(addr);
        if (id == nullptr) return;
        auto same = [&](const uint8_t *other) { return other != nullptr && memcmp(other, id, sizeof(esp_bd_addr_t)) == 0; };
        // The bond a slot's own address has says whose the slot is.
        slot = slot_where([&](const HostSlot &h) { return same(h.addr) || same(identity_of(h.addr)); });
        // Without one it is the identity remembered for the slot, which does not go stale
        // when the host rotates, but was another host's now and then up to 1.24.0.
        if (slot < 0)
            slot = slot_where([&](const HostSlot &h) { return h.has_identity && identity_of(h.addr) == nullptr && same(h.identity); });
    });
    return slot;
}

bool EspidfBleKeyboard::host_slot_identifiable(uint8_t slot) const {
    if (slot >= MAX_HOST_SLOTS || !hosts_[slot].occupied) return false;
    // A remembered identity is the strongest case: it cannot go stale.
    if (hosts_[slot].has_identity) return true;
    // A fixed address is its own identity — anything that does not match it is a
    // different device, full stop. Same RPA test as the advertising path uses.
    if ((hosts_[slot].addr[0] >> 6) != 0x01) return true;
    // A rotating one is only meaningful while it still resolves back to an identity.
    esp_bd_addr_t id;
    return peer_identity_addr(hosts_[slot].addr, id);
}

// The first thing that went wrong, the commit included.
static esp_err_t close_storage(nvs_handle_t handle, esp_err_t err) {
    const esp_err_t done = nvs_commit(handle);
    nvs_close(handle);
    return err != ESP_OK ? err : done;
}

// One of a slot's settings, a text under <prefix><slot>, or nothing there when it is
// empty. Its setter saves first and changes the setting after, so one that storage
// refuses stays what it was, here and after a restart.
static bool save_slot_text(const char *prefix, uint8_t slot, const char *what, const std::string &text) {
    char key[12];
    snprintf(key, sizeof(key), "%s%u", prefix, (unsigned) slot);
    nvs_handle_t handle;
    esp_err_t err = nvs_open("espidf_ble_kb", NVS_READWRITE, &handle);
    if (err == ESP_OK) {
        err = text.empty() ? nvs_erase_key(handle, key) : nvs_set_str(handle, key, text.c_str());
        if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;   // clearing one that was never set
        err = close_storage(handle, err);
    }
    if (err != ESP_OK) ESP_LOGW(TAG, "%s for host %u not saved: %s", what, (unsigned) slot, esp_err_to_name(err));
    return err == ESP_OK;
}

static std::string join_names(const std::vector<std::string> &names) {
    std::string out;
    for (const auto &n : names) {
        if (!out.empty()) out += ",";
        out += n;
    }
    return out;
}

// The hosts there are first, then what the empty slots still hold, so a host that moves
// to another slot leaves its old one only once it is in the new. When storage refuses
// one, what the empty slots held may be the room it needs: they are cleared and it is
// tried again, but not with or_nothing, which has to be able to put everything back.
bool EspidfBleKeyboard::save_host_slots_(bool or_nothing) {
    nvs_handle_t handle;
    esp_err_t err = nvs_open("espidf_ble_kb", NVS_READWRITE, &handle);
    if (err == ESP_OK) {
        // The first thing refused, with everything after it still tried.
        auto put = [&err](esp_err_t done) { if (err == ESP_OK && done != ESP_ERR_NVS_NOT_FOUND) err = done; };
        // How far load_host_slots_() looks goes first: without it a new host in the
        // last slot isn't found, and raised for nothing it finds an empty slot.
        uint8_t count = 0;
        for (uint8_t i = 0; i < MAX_HOST_SLOTS; i++)
            if (hosts_[i].occupied) count = i + 1;
        auto write = [&]() {
            put(nvs_set_u8(handle, "host_cnt", count));
            for (uint8_t i = 0; i < MAX_HOST_SLOTS; i++) {
                if (!hosts_[i].occupied) continue;
                char key[12];
                snprintf(key, sizeof(key), "host%u_addr", i);
                put(nvs_set_blob(handle, key, hosts_[i].addr, sizeof(esp_bd_addr_t)));
                snprintf(key, sizeof(key), "host%u_type", i);
                put(nvs_set_u8(handle, key, (uint8_t) hosts_[i].addr_type));
                snprintf(key, sizeof(key), "host%u_id", i);
                put(hosts_[i].has_identity ? nvs_set_blob(handle, key, hosts_[i].identity, sizeof(esp_bd_addr_t))
                                           : nvs_erase_key(handle, key));
            }
            put(nvs_set_u8(handle, "host_act", active_slot_));
        };
        write();
        const bool refused = err != ESP_OK;
        if (!refused || !or_nothing) {
            err = ESP_OK;
            for (uint8_t i = 0; i < MAX_HOST_SLOTS; i++) {
                if (hosts_[i].occupied) continue;
                for (const char *part : {"addr", "type", "id"}) {
                    char key[12];
                    snprintf(key, sizeof(key), "host%u_%s", i, part);
                    put(nvs_erase_key(handle, key));
                }
            }
            if (refused) write();
        }
        err = close_storage(handle, err);
    }
    if (err != ESP_OK) ESP_LOGW(TAG, "Host slots not saved: %s", esp_err_to_name(err));
    return err == ESP_OK;
}

// A backup's host, put back in its slot, or refused with every slot as it was: the
// second save takes out what the first got in, for which that left room.
bool EspidfBleKeyboard::restore_host_slot(uint8_t slot, const esp_bd_addr_t addr, esp_ble_addr_type_t addr_type) {
    const std::vector<HostSlot> was(hosts_, hosts_ + MAX_HOST_SLOTS);
    assign_host_slot_(slot, addr, addr_type);
    if (save_host_slots_(true)) return true;
    std::copy(was.begin(), was.end(), hosts_);
    save_host_slots_();
    return false;
}

// ── Per-host action overrides (YAML defaults + NVS, web-editable) ─
//
// Stored one NVS entry per slot, value the slot's overrides serialised as
// "name=action\n" records. Names reject '=', '|', whitespace and newlines so a
// payload can never break the encoding it is stored in.
//
// The entry is a blob under "ovb<slot>". It used to be a string under
// "ovr<slot>", but NVS caps a string at 4000 bytes and a full slot of 32 is up
// to 9216 — so the old key is still read, and erased on the slot's next save.

bool EspidfBleKeyboard::valid_override_name(const std::string &name) {
    if (name.empty() || name.size() > 31) return false;
    for (char c : name) {
        if (c == '=' || c == '|' || c == '\n' || c == '\r' || c == ' ' || c == '\t')
            return false;
    }
    return true;
}

void EspidfBleKeyboard::set_host_slot_override(uint8_t slot, const std::string &name,
                                               const std::string &action) {
    if (slot >= MAX_HOST_SLOTS || !valid_override_name(name) || action.empty()) return;
    for (auto &o : yaml_overrides_[slot]) {
        if (o.name == name) { o.action = action; return; }
    }
    if (yaml_overrides_[slot].size() < MAX_OVERRIDES)
        yaml_overrides_[slot].push_back({name, action});
    // Compile-time configuration, so it is kept either way — but saying so beats
    // finding out when the web page refuses every save.
    if (override_text() > MAX_OVERRIDE_TEXT)
        ESP_LOGW(TAG, "YAML overrides: %u chars, over %u; page saves refused",
                 (unsigned) override_text(), (unsigned) MAX_OVERRIDE_TEXT);
}

size_t EspidfBleKeyboard::override_text() const {
    size_t n = 0;
    for (uint8_t s = 0; s < MAX_HOST_SLOTS; s++) {
        for (const auto &o : nvs_overrides_[s]) n += o.name.size() + o.action.size();
        for (const auto &o : yaml_overrides_[s]) n += o.name.size() + o.action.size();
    }
    return n;
}

bool EspidfBleKeyboard::find_override_(uint8_t slot, const std::string &name, std::string &out) const {
    if (slot >= MAX_HOST_SLOTS) return false;
    LockGuard guard(shared_lock_);
    for (const auto *list : {&nvs_overrides_[slot], &yaml_overrides_[slot]}) {
        for (const auto &o : *list) {
            if (o.name != name) continue;
            out = o.action;
            return true;
        }
    }
    return false;
}

int8_t EspidfBleKeyboard::key_override_(const std::string &name, std::string &out) const {
    const int8_t page = timer_page_();
    if (page >= 0 && find_override_((uint8_t) page, name, out)) return page;
    const uint8_t active = active_slot_;
    return find_override_(active, name, out) ? (int8_t) active : (int8_t) -1;
}

int8_t EspidfBleKeyboard::spare_override_(int8_t page, const std::string &name, std::string &out) const {
    return page >= 0 && find_override_((uint8_t) page, name, out) ? page : key_override_(name, out);
}

bool EspidfBleKeyboard::is_spare_key_(const std::string &name) {
    return is_spare_action(is_long_name(name) ? name.substr(0, name.size() - 5) : name);
}

bool EspidfBleKeyboard::key_here_(int slot, const std::string &name, std::string &body, KeyRun &run) const {
    const bool nested = override_depth_ != 0;
    if (nested && !is_spare_key_(name)) return false;
    // The page the Host Action it is named in is on, until its steps visit a host.
    const int8_t page = nested && key_run_ != nullptr && key_run_->page && page_left_ctx_ < 0 ? key_run_->slot
                                                                                              : (int8_t) -1;
    if (slot >= 0)
        run.slot = find_override_((uint8_t) slot, name, body) ? (int8_t) slot : (int8_t) -1;
    else
        run.slot = spare_override_(page, name, body);
    if (run.slot < 0) return false;
    run.name = &name;
    run.page = slot >= 0 || run.slot == page;
    run.up = key_run_;
    if (!nested) return true;
    const char *why = override_depth_ >= MAX_KEY_DEPTH ? "too many Host Actions inside each other" : nullptr;
    for (const KeyRun *r = key_run_; r != nullptr && why == nullptr; r = r->up)
        if (r->slot == run.slot && *r->name == name) why = "it is running already";
    if (why != nullptr) {
        ESP_LOGW(TAG, "%s in a Host Action not run: %s", name.c_str(), why);
        body.clear();
    }
    return true;
}

bool EspidfBleKeyboard::held_body_(int slot, const std::string &name, std::string &body) const {
    KeyRun run;
    if (!key_here_(slot, name, body, run)) return false;
    int8_t page = run.page ? run.slot : (int8_t) -1;
    std::string next;
    for (uint8_t n = override_depth_ + 1; n < MAX_KEY_DEPTH && is_spare_key_(body); n++) {
        const int8_t from = spare_override_(page, body, next);
        if (from < 0) break;
        if (from != page) page = -1;
        body.swap(next);
    }
    return true;
}

EspidfBleKeyboard::OverrideSave EspidfBleKeyboard::set_override(uint8_t slot, const std::string &name,
                                                               const std::string &action) {
    if (slot >= MAX_HOST_SLOTS || !valid_override_name(name)) return OverrideSave::BAD;
    if (action.empty() || action.size() > 255) return OverrideSave::BAD;
    if (action.find('\n') != std::string::npos || action.find('\r') != std::string::npos)
        return OverrideSave::BAD;

    auto &list = nvs_overrides_[slot];
    for (auto &o : list) {
        if (o.name != name) continue;
        // Replacing one counts only what it adds, so an edit that shortens an
        // action is never refused.
        if (action.size() > o.action.size() &&
            override_text() + (action.size() - o.action.size()) > MAX_OVERRIDE_TEXT)
            return OverrideSave::TEXT_FULL;
        std::string was = action;
        {
            LockGuard guard(shared_lock_);
            o.action.swap(was);  // `was` is the old text from here
        }
        if (!save_overrides_(slot)) {
            LockGuard guard(shared_lock_);
            o.action.swap(was);  // RAM must not claim what storage lost
            return OverrideSave::WRITE_FAILED;
        }
        ESP_LOGI(TAG, "Override slot %u: %s -> %s", (unsigned) slot, name.c_str(), action.c_str());
        return OverrideSave::OK;
    }
    if (list.size() >= MAX_OVERRIDES) return OverrideSave::HOST_FULL;
    if (override_text() + name.size() + action.size() > MAX_OVERRIDE_TEXT) return OverrideSave::TEXT_FULL;
    {
        LockGuard guard(shared_lock_);
        list.push_back({name, action});
    }
    if (!save_overrides_(slot)) {
        LockGuard guard(shared_lock_);
        list.pop_back();
        return OverrideSave::WRITE_FAILED;
    }
    ESP_LOGI(TAG, "Override slot %u: %s -> %s", (unsigned) slot, name.c_str(), action.c_str());
    // A new long-press key: the card learns it from the hold sensor.
    if (is_long_name(name) && slot == style_slot()) request_publish_(PUB_HOLD);
    return OverrideSave::OK;
}

EspidfBleKeyboard::OverrideSave EspidfBleKeyboard::clear_override(uint8_t slot, const std::string &name) {
    if (slot >= MAX_HOST_SLOTS) return OverrideSave::BAD;
    auto &list = nvs_overrides_[slot];
    for (size_t i = 0; i < list.size(); i++) {
        if (list[i].name != name) continue;
        ButtonInfo gone;
        {
            LockGuard guard(shared_lock_);
            gone = std::move(list[i]);
            list.erase(list.begin() + i);
        }
        // Writes the rest of the list anew, so unlike a macro's delete it needs room.
        if (!save_overrides_(slot)) {
            LockGuard guard(shared_lock_);
            list.insert(list.begin() + i, std::move(gone));
            return OverrideSave::WRITE_FAILED;
        }
        ESP_LOGI(TAG, "Cleared override slot %u: %s", (unsigned) slot, name.c_str());
        if (is_long_name(name) && slot == style_slot()) request_publish_(PUB_HOLD);
        return OverrideSave::OK;
    }
    return OverrideSave::BAD;
}

// Names for Host Actions (host_labels.h): one NVS blob a slot, ovl<slot>. As many
// lines as a slot holds Host Actions, each a 31-byte name and a 31-byte label.
static const size_t MAX_LABEL_BLOB = (size_t) EspidfBleKeyboard::MAX_OVERRIDES * 64;

std::string EspidfBleKeyboard::override_labels(uint8_t slot) const {
    std::string blob;
    if (slot >= MAX_HOST_SLOTS) return blob;
    nvs_handle_t handle;
    if (nvs_open("espidf_ble_kb", NVS_READONLY, &handle) != ESP_OK) return blob;
    char key[12];
    snprintf(key, sizeof(key), "ovl%u", (unsigned) slot);
    size_t len = 0;
    if (nvs_get_blob(handle, key, nullptr, &len) == ESP_OK && len > 0 && len <= MAX_LABEL_BLOB) {
        blob.resize(len);
        if (nvs_get_blob(handle, key, &blob[0], &len) != ESP_OK) blob.clear();
    }
    nvs_close(handle);
    return blob;
}

bool EspidfBleKeyboard::set_override_label(uint8_t slot, const std::string &name, const std::string &label) {
    if (slot >= MAX_HOST_SLOTS || !valid_override_name(name) || (!label.empty() && !label_ok(label)))
        return false;
    const std::string was = override_labels(slot);
    const std::string blob = label_put(was, name, label);
    if (blob == was) return true;
    if (blob.size() > MAX_LABEL_BLOB) return false;
    nvs_handle_t handle;
    if (nvs_open("espidf_ble_kb", NVS_READWRITE, &handle) != ESP_OK) return false;
    char key[12];
    snprintf(key, sizeof(key), "ovl%u", (unsigned) slot);
    esp_err_t err = blob.empty() ? nvs_erase_key(handle, key) : nvs_set_blob(handle, key, blob.data(), blob.size());
    if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;   // clearing one that was never written
    if (err == ESP_OK) err = nvs_commit(handle);
    nvs_close(handle);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Name for %s on host %u not saved: %s", name.c_str(), (unsigned) slot, esp_err_to_name(err));
        return false;
    }
    edits_++;   // open pages read Host Actions again
#ifdef USE_BLE_KB_KEY_NAMES
    if (slot == style_slot()) request_publish_(PUB_KEY_NAMES);
#endif
    ESP_LOGI(TAG, "Host %u: %s is called %s", (unsigned) slot, name.c_str(), label.empty() ? "(nothing)" : label.c_str());
    return true;
}

void EspidfBleKeyboard::load_overrides_() {
    nvs_handle_t handle;
    if (nvs_open("espidf_ble_kb", NVS_READONLY, &handle) != ESP_OK) return;

    for (uint8_t slot = 0; slot < MAX_HOST_SLOTS; slot++) {
        char key[12];
        // Cap: MAX_OVERRIDES records of "name=action\n" (31 + 1 + 255 + 1)
        const size_t cap = (size_t) MAX_OVERRIDES * 288 + 1;
        std::string blob;
        size_t len = 0;
        snprintf(key, sizeof(key), "ovb%u", slot);
        if (nvs_get_blob(handle, key, nullptr, &len) == ESP_OK && len > 0) {
            if (len > cap) {
                ESP_LOGW(TAG, "Slot %u overrides too big (%u B), ignored",
                         (unsigned) slot, (unsigned) len);
                continue;
            }
            blob.resize(len);
            if (nvs_get_blob(handle, key, &blob[0], &len) != ESP_OK) continue;
        } else {
            // Written by firmware from before the blob, which stored a string.
            snprintf(key, sizeof(key), "ovr%u", slot);
            if (nvs_get_str(handle, key, nullptr, &len) != ESP_OK || len == 0 || len > cap) continue;
            std::vector<char> buf(len);
            if (nvs_get_str(handle, key, buf.data(), &len) != ESP_OK) continue;
            blob = buf.data();
        }

        size_t start = 0;
        while (start < blob.size() && nvs_overrides_[slot].size() < MAX_OVERRIDES) {
            size_t end = blob.find('\n', start);
            if (end == std::string::npos) end = blob.size();
            std::string line = blob.substr(start, end - start);
            start = end + 1;

            size_t eq = line.find('=');
            if (eq == std::string::npos) continue;
            std::string name = line.substr(0, eq);
            std::string action = line.substr(eq + 1);
            if (!valid_override_name(name) || action.empty()) continue;

            nvs_overrides_[slot].push_back({name, action});
            ESP_LOGD(TAG, "Loaded override slot %u: %s -> %s", (unsigned) slot, name.c_str(),
                     action.c_str());
        }
        // One line a slot rather than one an override: a full set is 32 of them
        // on each of several slots, every boot.
        if (!nvs_overrides_[slot].empty())
            ESP_LOGI(TAG, "Loaded %u override(s) for slot %u", (unsigned) nvs_overrides_[slot].size(),
                     (unsigned) slot);
    }
    nvs_close(handle);
}

bool EspidfBleKeyboard::save_overrides_(uint8_t slot) {
    if (slot >= MAX_HOST_SLOTS) return false;
    edits_++;   // the list in memory has changed, whether or not it saves
    nvs_handle_t handle;
    if (nvs_open("espidf_ble_kb", NVS_READWRITE, &handle) != ESP_OK) return false;

    char key[12], legacy[12];
    snprintf(key, sizeof(key), "ovb%u", slot);
    snprintf(legacy, sizeof(legacy), "ovr%u", slot);

    bool ok = true;
    if (nvs_overrides_[slot].empty()) {
        const esp_err_t err = nvs_erase_key(handle, key);
        ok = err == ESP_OK || err == ESP_ERR_NVS_NOT_FOUND;
    } else {
        std::string blob;
        for (const auto &o : nvs_overrides_[slot]) {
            blob += o.name;
            blob += '=';
            blob += o.action;
            blob += '\n';
        }
        ok = nvs_set_blob(handle, key, blob.data(), blob.size()) == ESP_OK;
    }
    // Only once the blob is safely down: a failed write leaves the old string
    // for the next boot to read, rather than nothing at all.
    if (ok) nvs_erase_key(handle, legacy);
    ok = nvs_commit(handle) == ESP_OK && ok;
    nvs_close(handle);
    if (!ok) ESP_LOGW(TAG, "Could not save the overrides for slot %u", (unsigned) slot);
    return ok;
}

// ── Per-host hidden remote buttons (NVS-persisted) ────────────────
//
// One NVS entry per slot (key "hid<slot>"), value a comma-separated list of
// action names. Presentation only: nothing here touches execute_action(), so a
// hidden button's action still runs from macros, YAML and the API.

std::string EspidfBleKeyboard::hidden_csv(uint8_t slot) const {
    std::string out;
    if (slot >= MAX_HOST_SLOTS) return out;
    LockGuard guard(shared_lock_);
    for (const auto &n : hidden_[slot]) {
        if (!out.empty()) out += ",";
        out += n;
    }
    return out;
}

EspidfBleKeyboard::SlotSave EspidfBleKeyboard::set_hidden(uint8_t slot, const std::vector<std::string> &names) {
    if (slot >= MAX_HOST_SLOTS || names.size() > MAX_HIDDEN) return SlotSave::BAD;
    for (const auto &n : names) {
        // valid_override_name() already rejects '=', '|' and whitespace; the
        // comma is this list's own separator.
        if (!valid_override_name(n) || n.find(',') != std::string::npos) return SlotSave::BAD;
    }
    if (!save_slot_text("hid", slot, "Hidden buttons", join_names(names))) return SlotSave::WRITE_FAILED;
    {
        LockGuard guard(shared_lock_);
        hidden_[slot] = names;
    }
    if (slot == style_slot()) request_publish_(PUB_HIDDEN);
    ESP_LOGI(TAG, "Hidden buttons for host %u: %u", (unsigned) slot, (unsigned) names.size());
    return SlotSave::OK;
}

void EspidfBleKeyboard::publish_hidden_() {
    if (hidden_sensor_ == nullptr) return;
    std::string csv = hidden_csv(style_slot());
    // Home Assistant rejects state strings over 255 chars. Truncate on a name
    // boundary — a half name would be silently meaningless to the card.
    if (csv.size() > 255) {
        size_t cut = csv.rfind(',', 255);
        csv = (cut == std::string::npos) ? "" : csv.substr(0, cut);
        unsigned kept = 0;
        for (char c : csv) if (c == ',') kept++;
        if (!csv.empty()) kept++;
        ESP_LOGW(TAG, "Host %u hidden list over 255 chars; sent %u name(s)",
                 (unsigned) style_slot(), kept);
    }
    hidden_sensor_->publish_state(csv);
}

void EspidfBleKeyboard::publish_host_mac_() {
    if (host_mac_sensor_ == nullptr) return;
    if (!is_connected_) {
        host_mac_sensor_->publish_state("");
        return;
    }
#ifdef USE_BLE_KB_USB
    if (usb_linked_.load()) {
        host_mac_sensor_->publish_state("USB");  // a cable has no address
        return;
    }
#endif

    char addr_str[18];
    esp_bd_addr_t identity;
    if (peer_identity_addr(peer_addr_, identity)) {
        format_bd_addr(identity, addr_str);
        if (memcmp(identity, peer_addr_, sizeof(esp_bd_addr_t)) != 0) {
            // Worth a log line: this is the Android case, and it is the only place
            // the rotating address and the stable one can be seen side by side.
            char conn_str[18];
            format_bd_addr(peer_addr_, conn_str);
            ESP_LOGD(TAG, "Host identity %s (connected as %s)", addr_str, conn_str);
        }
    } else {
        // Not bonded yet, or the host distributed no ID key. The connection
        // address is all there is — fine for a host with a fixed address, and it
        // will be replaced once pairing completes.
        format_bd_addr(peer_addr_, addr_str);
    }
    host_mac_sensor_->publish_state(addr_str);
}

#ifdef USE_BLE_KB_HOST_EVENTS
// The connected host the way the host_mac sensor shows it, for on_connect.
void EspidfBleKeyboard::format_host_mac_(char out[18]) const {
#ifdef USE_BLE_KB_USB
    if (usb_linked_.load()) {
        strcpy(out, "USB");
        return;
    }
#endif
    esp_bd_addr_t identity;
    if (peer_identity_addr(peer_addr_, identity)) format_bd_addr(identity, out);
    else format_bd_addr(peer_addr_, out);
}

// From check_on_connect_(), once a link is ready: on_connect for the slot's own
// host, once a link. A macro that switches away and straight back makes the
// same link ready again.
void EspidfBleKeyboard::announce_connect_(uint8_t slot) {
#ifdef USE_BLE_KB_USB
    if (!usb_linked_.load())  // the USB port's PC is never a stranger
#endif
    if (find_slot_for_peer(peer_addr_) != (int8_t) slot) return;  // a stranger about to be refused
    const uint32_t link = link_seq_.load();
    if (announced_slot_ >= 0 && announced_seq_ == link) return;
    announced_slot_ = (int8_t) slot;
    announced_seq_ = link;
    if (connect_callbacks_.empty()) return;
    char mac[18];
    format_host_mac_(mac);
    const std::string mac_str = mac;
    for (auto &cb : connect_callbacks_) cb(slot, mac_str);
}

// From loop(): on_disconnect once the announced link has gone, and
// on_host_switch when the active slot has changed. Switches made between two
// passes arrive as one; a host picked again while active only reconnects.
void EspidfBleKeyboard::host_events_loop_(bool switched) {
    if (announced_slot_ >= 0 && (!is_connected_ || link_seq_.load() != announced_seq_)) {
        const uint8_t gone = (uint8_t) announced_slot_;
        announced_slot_ = -1;
        for (auto &cb : disconnect_callbacks_) cb(gone);
    }
    const uint8_t now_slot = active_slot_;
    if (switched && now_slot != reported_slot_) {
        const uint8_t was = reported_slot_;
        reported_slot_ = now_slot;
        for (auto &cb : host_switch_callbacks_) cb(was, now_slot);
    }
}

#endif
void EspidfBleKeyboard::remember_host_identity_() {
    if (!is_connected_) return;
    // Only resolvable while the host is connected: the bond table is keyed on the
    // address in use, so once a phone rotates away from the one the slot stored,
    // nothing can map that slot back to an identity. Catching it here is what
    // makes the address survive the rotation.
    // One copy for both questions: a host that hangs up in between clears peer_addr_,
    // and its identity must not end up on whichever slot is active by then.
    esp_bd_addr_t peer, identity;
    memcpy(peer, peer_addr_, sizeof(esp_bd_addr_t));
    if (!peer_identity_addr(peer, identity)) return;

    // One on no slot is about to be refused, or is given its slot as its pairing
    // completes, and then comes by here again.
    const int8_t slot = find_slot_for_peer(peer);
    if (slot < 0 || !hosts_[slot].occupied) return;

    if (hosts_[slot].has_identity &&
        memcmp(hosts_[slot].identity, identity, sizeof(esp_bd_addr_t)) == 0)
        return;  // unchanged — don't churn NVS on every connect

    memcpy(hosts_[slot].identity, identity, sizeof(esp_bd_addr_t));
    hosts_[slot].has_identity = true;
    save_host_slots_();

    char id_str[18];
    format_bd_addr(identity, id_str);
    ESP_LOGI(TAG, "Host slot %d identity recorded: %s", (int) slot, id_str);
}

void EspidfBleKeyboard::reject_host_() {
    char addr_str[18];
    format_bd_addr(reject_addr_, addr_str);
    if (reject_elsewhere_)
        ESP_LOGW(TAG, "Refused %s: it is paired on slot %u; forget it there first", addr_str, reject_slot_);
    else
        ESP_LOGW(TAG, "Refused %s: slot %u is bonded; forget it first", addr_str, reject_slot_);
#ifdef USE_BLE_KB_HOST_EVENTS
    // on_pair_refused names the device by its identity, which only its bond
    // holds, and that may be about to be removed.
    std::string refused = addr_str;
    esp_bd_addr_t identity;
    if (peer_identity_addr(reject_addr_, identity)) {
        char id_str[18];
        format_bd_addr(identity, id_str);
        refused = id_str;
    }
#endif
    // Removes this peer's bond only — the slot owner's bond is a separate entry. One
    // turned away because of the bond it has on another slot keeps that.
    if (!reject_elsewhere_) {
        esp_ble_remove_bond_device(reject_addr_);
        bond_log_record(BOND_LOSS_REJECT, 0, reject_slot_, reject_addr_);
    }
    if (is_connected_) esp_ble_gatts_close(s_gatts_if, conn_id_);
    // The close is asynchronous, so is_connected_ is still true this pass. Drop any
    // publish still queued for this peer rather than announce a host we just
    // refused (pairing no longer queues one for it); the disconnect will queue its
    // own and the sensor clears then.
    pending_host_mac_update_.store(false);
#ifdef USE_BLE_KB_HOST_EVENTS
    for (auto &cb : pair_refused_callbacks_) cb(refused);
#endif
}

void EspidfBleKeyboard::load_hidden_() {
    nvs_handle_t handle;
    if (nvs_open("espidf_ble_kb", NVS_READONLY, &handle) != ESP_OK) return;

    for (uint8_t slot = 0; slot < MAX_HOST_SLOTS; slot++) {
        char key[12];
        snprintf(key, sizeof(key), "hid%u", slot);

        size_t len = 0;
        if (nvs_get_str(handle, key, nullptr, &len) != ESP_OK || len == 0) continue;
        if (len > MAX_HIDDEN * 33 + 1) {
            ESP_LOGW(TAG, "Slot %u hidden list too big (%u B), ignored",
                     (unsigned) slot, (unsigned) len);
            continue;
        }

        std::vector<char> buf(len);
        if (nvs_get_str(handle, key, buf.data(), &len) != ESP_OK) continue;

        std::string blob(buf.data());
        size_t start = 0;
        while (start < blob.size() && hidden_[slot].size() < MAX_HIDDEN) {
            size_t end = blob.find(',', start);
            if (end == std::string::npos) end = blob.size();
            std::string name = blob.substr(start, end - start);
            start = end + 1;
            if (valid_override_name(name)) hidden_[slot].push_back(name);
        }
        if (!hidden_[slot].empty())
            ESP_LOGI(TAG, "Loaded %u hidden button(s) for host %u",
                     (unsigned) hidden_[slot].size(), (unsigned) slot);
    }
    nvs_close(handle);
}

// ── Per-host remote style + custom styles (NVS-persisted) ─────────
//
// Presentation that lives entirely in the browser: the device remembers an id
// per host and a handful of user-authored style documents, and never looks
// inside either. Keeping the firmware out of the layout is what lets a new
// built-in style ship as a page change alone, and what lets a style the page
// invents outlive a firmware that has never heard of it.

bool EspidfBleKeyboard::valid_style_id(const std::string &id) {
    if (id.empty() || id.size() > MAX_STYLE_LEN) return false;
    for (char c : id) {
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return false;
    }
    return true;
}

const std::string &EspidfBleKeyboard::get_remote_style(uint8_t slot) const {
    static const std::string none;
    return slot < MAX_HOST_SLOTS ? remote_style_[slot] : none;
}

EspidfBleKeyboard::SlotSave EspidfBleKeyboard::set_remote_style(uint8_t slot, const std::string &id) {
    if (slot >= MAX_HOST_SLOTS) return SlotSave::BAD;
    if (!id.empty() && !valid_style_id(id)) return SlotSave::BAD;
    if (!save_slot_text("rst", slot, "Remote style", id)) return SlotSave::WRITE_FAILED;
    {
        LockGuard guard(shared_lock_);
        remote_style_[slot] = id;
    }
    if (slot == style_slot()) request_publish_(PUB_STYLE);
    ESP_LOGI(TAG, "Remote style for host %u: %s", (unsigned) slot,
             id.empty() ? "(default)" : id.c_str());
    return SlotSave::OK;
}

// Empty for the default style, which is what the card reads as "draw the full
// remote". No length guard needed — a style id is 15 characters at most, far
// inside the 255 that truncates the button lists.
void EspidfBleKeyboard::publish_remote_style_() {
    if (remote_style_sensor_ == nullptr) return;
    std::string id;
    {
        LockGuard guard(shared_lock_);
        id = remote_style_[style_slot()];
    }
    remote_style_sensor_->publish_state(id);
}

// ── LCD panel values ─────────────────────────────────────────────────────────

// A reading as the panel should show it. The unit and the decimals come from
// the sensor unless the YAML overrode them, so "21.4 °C" needs no format string
// anywhere — which is the point: neither renderer knows what kind of entity is
// behind a key, and neither should have to.
static std::string format_lcd_number(float value, int8_t decimals, const std::string &unit) {
    if (std::isnan(value)) return "";
    int d = decimals < 0 ? 1 : (decimals > 4 ? 4 : decimals);
    // Deliberately not snprintf("%.*f"). printf's float conversion is the
    // hungriest frame in this whole chain, and the chain runs on the main task,
    // which has 3584 bytes — less than the web task it used to run on. Scaling
    // to an integer and printing that keeps the formatter out of it entirely.
    static const int32_t POW10[5] = {1, 10, 100, 1000, 10000};
    const int32_t scale = POW10[d];
    float scaled = value * (float) scale;
    // Round half away from zero, as %f does.
    int64_t fixed = (int64_t) (scaled < 0 ? scaled - 0.5f : scaled + 0.5f);
    const bool neg = fixed < 0;
    if (neg) fixed = -fixed;
    char buf[32];
    if (d == 0) {
        snprintf(buf, sizeof(buf), "%s%lld", neg ? "-" : "", (long long) fixed);
    } else {
        // The fraction is zero-padded by hand rather than with "%0*lld": the
        // runtime width is something the compiler cannot bound, so it warns the
        // output may be truncated however large the buffer is. d is 1-4 here.
        char frac[6];
        int64_t f = fixed % scale;
        for (int i = d - 1; i >= 0; i--) { frac[i] = (char) ('0' + (f % 10)); f /= 10; }
        frac[d] = 0;
        snprintf(buf, sizeof(buf), "%s%lld.%s", neg ? "-" : "",
                 (long long) (fixed / scale), frac);
    }
    std::string out = buf;
    if (!unit.empty()) {
        out += " ";
        out += unit;
    }
    return out;
}

void EspidfBleKeyboard::add_source_sensor(const std::string &key, sensor::Sensor *s,
                                       const std::string &unit, int8_t decimals) {
    if (s == nullptr || sources_.size() >= MAX_SOURCES) return;
    Source src;
    src.key = key;
    src.num = s;
    src.unit = unit;
    src.decimals = decimals;
    sources_.push_back(src);
    // Flag only — the callback can fire from any task, and publishing an API
    // state from there is not this component's to do. loop() picks it up.
    s->add_on_state_callback([this](float) { this->pending_lcd_publish_.store(true); });
}

void EspidfBleKeyboard::add_source_text_sensor(const std::string &key, text_sensor::TextSensor *s) {
    if (s == nullptr || sources_.size() >= MAX_SOURCES) return;
    Source src;
    src.key = key;
    src.txt = s;
    sources_.push_back(src);
    s->add_on_state_callback([this](std::string) { this->pending_lcd_publish_.store(true); });
}

void EspidfBleKeyboard::add_source_binary_sensor(const std::string &key, binary_sensor::BinarySensor *s) {
    if (s == nullptr || sources_.size() >= MAX_SOURCES) return;
    Source src;
    src.key = key;
    src.flag = s;
    sources_.push_back(src);
    // Each switch-on is counted (once_note_state), for once: steps that run
    // again after one. By index, which stays put: sources are all added during
    // setup.
    const size_t at = sources_.size() - 1;
    s->add_on_state_callback([this, at](bool on) {
        Source &me = this->sources_[at];
        once_note_state(me.last, me.ons, on);
        this->pending_lcd_publish_.store(true);
    });
}

const EspidfBleKeyboard::Source *EspidfBleKeyboard::flag_source_(const std::string &key) const {
    for (const auto &src : sources_)
        if (src.key == key && src.flag != nullptr) return &src;
    return nullptr;
}

bool EspidfBleKeyboard::source_bool(const std::string &key, bool &out) const {
#ifdef USE_BLE_KB_PC_HELPER
    if (pc_helper_bool_(key, out)) return true;  // pc_mute, pc_app=<name>
#endif
    for (const auto &src : sources_) {
        if (src.key != key || src.flag == nullptr) continue;
        if (!src.flag->has_state()) return false;   // nothing heard yet
        out = src.flag->state;
        return true;
    }
    return false;
}

#ifdef USE_TEXT
void EspidfBleKeyboard::add_source_text(const std::string &key, text::Text *t) {
    if (t == nullptr || sources_.size() >= MAX_SOURCES) return;
    Source src;
    src.key = key;
    src.fld = t;
    sources_.push_back(src);
    t->add_on_state_callback([this](std::string) { this->pending_lcd_publish_.store(true); });
}
#endif

std::string EspidfBleKeyboard::host_label(uint8_t slot) const {
    // The same order the /hosts response gives the host bar — the YAML name,
    // then the switch_host button's own — so a panel never disagrees with it.
    if (slot < MAX_HOST_SLOTS && host_slot_configs_[slot].name != nullptr)
        return host_slot_configs_[slot].name;
    char want[24];
    snprintf(want, sizeof(want), "switch_host:%u", (unsigned) slot);
    for (const auto &btn : buttons_) {
        if (btn.action == want) return btn.name;
    }
    return "Host " + std::to_string((unsigned) slot + 1);
}

std::vector<std::pair<std::string, std::string>> EspidfBleKeyboard::lcd_values() const {
    std::vector<std::pair<std::string, std::string>> out;
#ifdef USE_BLE_KB_PC_HELPER
    out.reserve(sources_.size() + 17);  // pc_cpu and pc_mem_free, on top of those below
#endif
    // The most there can be: 12 built-ins, the PC Helper's 3 and the sources.
    // Fewer, and the list grows part-way, briefly holding two copies of itself.
    out.reserve(sources_.size() + 15);

    // The built-ins first: they cost nothing to produce and need no YAML, which
    // is what lets an imported style say something useful straight away.
    out.emplace_back("@host", host_label(active_slot_));
    out.emplace_back("@slot", std::to_string((unsigned) active_slot_));
    // A slot with no radio is not disconnected — there is nothing to connect to,
    // and "Disconnected" on a deliberate IR page reads as a fault.
#ifdef USE_BLE_KB_USB
    if (active_slot_ == usb_slot_) out.emplace_back("@state", usb_state_text_());
    else
#endif
    out.emplace_back("@state", !slot_broadcasts(active_slot_) ? "No BLE"
                               : (is_paired_ ? "Paired" : (is_connected_ ? "Connected" : "Disconnected")));
    out.emplace_back("@layout", active_layout_id());
    out.emplace_back("@battery", std::to_string((unsigned) battery_level()) + "%");
    if (has_rssi_) out.emplace_back("@rssi", std::to_string((int) last_rssi_) + " dBm");
    // Left out entirely until something has happened, so a panel shows its own
    // dashes rather than an empty line pretending to be a reading.
    {
        LockGuard guard(shared_lock_);
        if (!last_action_.empty()) out.emplace_back("@last", last_action_);
        if (station_[active_slot_][0] != '\0') out.emplace_back("@station", station_[active_slot_]);
    }
    // The screen keyboard text is being spelled on, while there is one.
    {
        std::string keys = screen_keys_armed();
        if (!keys.empty()) out.emplace_back("@keys", std::move(keys));
    }
    {
        LockGuard guard(shared_lock_);
        if (!lcd_msg_.empty()) out.emplace_back("@msg", lcd_msg_);
    }
    // The soonest after: timer's time left, while one is set.
    if (!timer_lcd_.empty()) out.emplace_back("@timer", timer_lcd_);
    {
        const HostSlot &h = hosts_[active_slot_];
        if (h.occupied) {
            char addr[18];
            format_bd_addr(h.has_identity ? h.identity : h.addr, addr);
            out.emplace_back("@mac", addr);
        }
    }
#ifdef USE_BLE_KB_PC_HELPER
    pc_helper_lcd_values_(out);  // pc_volume, pc_mute, pc_app, pc_cpu, pc_mem_free
#endif

    for (const auto &src : sources_) {
        std::string value;
        if (src.num != nullptr) {
            if (src.num->has_state()) {
                // get_accuracy_decimals() is not const upstream; the pointer is
                // what this const method holds const, not the sensor behind it.
                sensor::Sensor *s = src.num;
                int8_t d = src.decimals >= 0 ? src.decimals : s->get_accuracy_decimals();
                std::string unit = src.unit.empty() ? s->get_unit_of_measurement_ref().str() : src.unit;
                value = format_lcd_number(s->state, d, unit);
            }
        } else if (src.flag != nullptr) {
            // The literal on/off a style's lit: token and the if: action test.
            if (src.flag->has_state()) value = src.flag->state ? "on" : "off";
        } else if (src.txt != nullptr) {
            if (src.txt->has_state()) value = src.txt->state;
#ifdef USE_TEXT
        } else if (src.fld != nullptr) {
            if (src.fld->has_state()) value = src.fld->state;
#endif
        }
        // A source with no state yet is left out rather than sent as empty, so
        // the panel keeps its dashes instead of going blank.
        if (!value.empty()) out.emplace_back(src.key, value);
    }
    return out;
}

// Escapes only what JSON demands. Values are entity states and user-set names,
// so a quote or a backslash is unremarkable and a control character is not
// worth a second code path — it simply doesn't travel.
static void lcd_json_escape(const std::string &in, std::string &out) {
    for (char c : in) {
        if (c == '"' || c == '\\') { out += '\\'; out += c; }
        else if ((unsigned char) c >= 0x20) out += c;
    }
}

// Which values keep their place when the whole map will not fit the 255
// characters a Home Assistant state holds. Whatever came last used to be the one
// to go, which meant a source the user declared losing out to a built-in they
// never put on a panel. Order of loss, last to go first:
//
//   0  a declared source — the reason `sources:` was written at all
//   1  @state @last @station @keys @msg @timer — changing state nothing else reports
//   2  @battery @rssi @layout — device facts, rarely on a panel
//   3  @host @slot @mac — the card already derives these from its /hosts poll,
//      so losing them costs nothing while it can reach the device
//
// The device's own page is unaffected either way: /status serves the full map.
static uint8_t lcd_sensor_rank(const std::string &key) {
    if (key.empty() || key[0] != '@') return 0;
    if (key == "@state" || key == "@last" || key == "@station" || key == "@keys" || key == "@msg" || key == "@timer")
        return 1;
    if (key == "@battery" || key == "@rssi" || key == "@layout") return 2;
    return 3;
}

// Built here, on the main loop, for whoever asks. See append_lcd_status().
// One walk of the sources produces both strings: the full object /status
// serves, and the clamped one the text sensor can carry. It used to be two
// walks a second, each with its own chain of frames.
void EspidfBleKeyboard::rebuild_lcd_status_() {
    static const size_t HA_STATE_MAX = 255;
    const auto values = lcd_values();
    // Formatted once and read twice — the two strings differ only in which
    // entries they take and in what order, not in how one is written.
    std::vector<std::string> entries;
    entries.reserve(values.size());
    std::string full = "{";
    full.reserve(240);
    for (const auto &kv : values) {
        std::string entry;
        entry.reserve(kv.first.size() + kv.second.size() + 8);
        entry += "\"";
        lcd_json_escape(kv.first, entry);
        entry += "\":\"";
        lcd_json_escape(kv.second, entry);
        entry += "\"";
        if (full.size() > 1) full += ",";
        full += entry;
        entries.push_back(std::move(entry));
    }
    full += "}";

    // Whole entries or nothing, so what the sensor carries always parses; and by
    // rank, so what is lost is what matters least. A rank that does not fit does
    // not stop a later, shorter one from getting in.
    // `lost` is what nothing else can tell the card; `derived` is @host, @slot
    // and @mac, which it reads off its own host list — losing those is the
    // design working, not a problem to report.
    std::string clamped = "{", lost, derived;
    clamped.reserve(HA_STATE_MAX + 2);
    for (uint8_t rank = 0; rank <= 3; rank++) {
        for (size_t i = 0; i < entries.size(); i++) {
            if (lcd_sensor_rank(values[i].first) != rank) continue;
            const size_t sep = clamped.size() > 1 ? 1 : 0;
            if (clamped.size() + sep + entries[i].size() + 1 > HA_STATE_MAX) {
                std::string &bucket = rank == 3 ? derived : lost;
                if (!bucket.empty()) bucket += ", ";
                bucket += values[i].first;
                continue;
            }
            if (sep) clamped += ",";
            clamped += entries[i];
        }
    }
    clamped += "}";

    // Named, and only when the set changes: this runs up to once a second, and a
    // warning repeating at that rate is what a user actually notices. Silent
    // without the sensor — nothing is being sent to Home Assistant to clamp —
    // and silent for the derived three, which cost the card nothing. Any set of
    // sources at all pushes those out, so warning about them would mean warning
    // nearly everybody about nothing.
    if (lost != last_lcd_drop_) {
        last_lcd_drop_ = lost;
        if (!lost.empty() && lcd_sensor_ != nullptr)
            ESP_LOGW(TAG, "HA state full (255 chars), left out: %s", lost.c_str());
    }
    // Braced because ESP_LOGV compiles to nothing below VERBOSE, which leaves an
    // empty if-body and a -Wempty-body warning in every normal build.
    if (!derived.empty()) {
        ESP_LOGV(TAG, "Left out of the Home Assistant state, and read from /hosts instead: %s",
                 derived.c_str());
    }
    lcd_sensor_json_.swap(clamped);   // the loop's alone
    LockGuard guard(shared_lock_);
    lcd_status_json_.swap(full);
}

void EspidfBleKeyboard::publish_lcd_() {
    if (lcd_sensor_ == nullptr) return;
    if (lcd_sensor_json_ == last_lcd_json_) return;   // states stream; publish on change
    last_lcd_json_ = lcd_sensor_json_;
    lcd_sensor_->publish_state(lcd_sensor_json_);
}

// "bcast" holds what each slot did when last saved, which is all older firmware
// reads. "bcpick" marks the slots whose bit is a choice made on the device, and
// "bcyaml" the hosts: entries' advertise: values the device last booted with.
void EspidfBleKeyboard::load_broadcast_() {
    // The YAML's, until NVS says otherwise — for good on a device whose
    // namespace does not exist yet.
    broadcast_mask_ = yaml_advertise_;
    nvs_handle_t handle;
    if (nvs_open("espidf_ble_kb", NVS_READWRITE, &handle) != ESP_OK) return;
    const uint16_t all = (uint16_t) ((1u << MAX_HOST_SLOTS) - 1);
    uint16_t v, mask = 0xFFFF, pick = 0, yaml = 0xFFFF;
    const bool had_mask = nvs_get_u16(handle, "bcast", &v) == ESP_OK;
    if (had_mask) mask = v;
    // Before advertise: every slot advertised unless the tick turned it off, so
    // there a cleared bit is a choice made on the device and a set bit is none.
    if (nvs_get_u16(handle, "bcpick", &v) == ESP_OK) pick = v;
    else if (had_mask) pick = (uint16_t) (~mask & all);
    // None saved: the firmware before advertise:, on which every slot did.
    if (nvs_get_u16(handle, "bcyaml", &v) == ESP_OK) yaml = v;
    // A reflash that changed a host's advertise: hands that host back to the
    // YAML, so the flash takes effect without a trip to Host Actions.
    const uint16_t changed = (uint16_t) ((yaml ^ yaml_advertise_) & all);
    if (changed != 0) {
        for (uint8_t s = 0; s < MAX_HOST_SLOTS; s++)
            if (changed & pick & (1u << s))
                ESP_LOGI(TAG, "Host slot %u: advertise: changed in the YAML, which replaces the device's choice", s);
        pick &= (uint16_t) ~changed;
        nvs_set_u16(handle, "bcyaml", yaml_advertise_);
        nvs_set_u16(handle, "bcpick", pick);
        nvs_commit(handle);
    }
    nvs_close(handle);
    broadcast_pick_ = pick;
    broadcast_mask_ = (uint16_t) ((mask & pick) | (yaml_advertise_ & ~pick));
    for (uint8_t s = 0; s < MAX_HOST_SLOTS; s++)
#ifdef USE_BLE_KB_USB
        if (s != usb_slot_)  // the USB port, said by usb_setup_()
#endif
        if (!slot_broadcasts(s))
            ESP_LOGI(TAG, "Host slot %u does not advertise (%s)", s, (pick & (1u << s)) ? "set on the device" : "YAML");
}

// Both or neither: a pick alone would be read with the old mask. The first goes back
// to what it was when the second is refused, for which writing it left room.
bool EspidfBleKeyboard::save_broadcast_(uint16_t mask, uint16_t pick) {
    nvs_handle_t handle;
    esp_err_t err = nvs_open("espidf_ble_kb", NVS_READWRITE, &handle);
    if (err == ESP_OK) {
        uint16_t was = 0;
        const bool had = nvs_get_u16(handle, "bcpick", &was) == ESP_OK;
        err = nvs_set_u16(handle, "bcpick", pick);
        if (err == ESP_OK) {
            err = nvs_set_u16(handle, "bcast", mask);
            if (err != ESP_OK) {
                if (had) nvs_set_u16(handle, "bcpick", was);
                else nvs_erase_key(handle, "bcpick");
            }
        }
        err = close_storage(handle, err);
    }
    if (err != ESP_OK) ESP_LOGW(TAG, "Which hosts advertise was not saved: %s", esp_err_to_name(err));
    return err == ESP_OK;
}

EspidfBleKeyboard::SlotSave EspidfBleKeyboard::set_slot_broadcast(uint8_t slot, bool on, bool must_save) {
    if (slot >= MAX_HOST_SLOTS) return SlotSave::BAD;
#ifdef USE_BLE_KB_USB
    if (slot == usb_slot_) {
        ESP_LOGW(TAG, "Host slot %u is the USB port, which has no Bluetooth to turn on or off", slot);
        return SlotSave::BAD;
    }
#endif
    const uint16_t bit = (uint16_t) (1u << slot);
    const bool was = (broadcast_mask_ & bit) != 0;
    // The YAML's own value is kept as no choice, so a reflash that changes it
    // still takes effect.
    const bool yaml = (yaml_advertise_ & bit) != 0;
    const uint16_t pick = on == yaml ? (uint16_t) (broadcast_pick_ & ~bit) : (uint16_t) (broadcast_pick_ | bit);
    if (was == on && pick == broadcast_pick_) return SlotSave::OK;
    const uint16_t mask = on ? (uint16_t) (broadcast_mask_ | bit) : (uint16_t) (broadcast_mask_ & ~bit);
    if (!save_broadcast_(mask, pick) && must_save) return SlotSave::WRITE_FAILED;
    broadcast_pick_ = pick;
    broadcast_mask_ = mask;
    edits_++;   // an open page's tick follows a change the verb or another tab made
    ESP_LOGI(TAG, "Host slot %u %s advertise%s", slot, on ? "will" : "will not", (pick & bit) ? "" : " (as the YAML says)");
    if (was == on) return SlotSave::OK;   // only whose choice it is changed

    // Only the active slot's radio state is live; any other slot takes effect
    // when it is switched to.
    if (slot != active_slot_) return SlotSave::OK;
    pending_lcd_publish_.store(true);   // @state changes with it
    if (on) {
        // Same path switch_host() takes when it is not connected.
        esp_ble_gap_stop_advertising();
        do_start_advertising();
    } else if (is_connected_) {
        // Dropping the link is the point: otherwise HID keeps reaching the host
        // that is still connected while this slot claims to have no radio. The
        // disconnect handler's restart is gated by the same flag.
        esp_ble_gatts_close(s_gatts_if, conn_id_);
    } else {
        esp_ble_gap_stop_advertising();
#ifdef USE_BLE_KB_WAKE
        // That was a wake packet's advert, whose time isn't up.
        if (wake_now_.load() != 0) do_start_advertising();
#endif
    }
    return SlotSave::OK;
}

void EspidfBleKeyboard::load_remote_style_() {
    nvs_handle_t handle;
    if (nvs_open("espidf_ble_kb", NVS_READONLY, &handle) != ESP_OK) return;

    for (uint8_t slot = 0; slot < MAX_HOST_SLOTS; slot++) {
        char key[12];
        snprintf(key, sizeof(key), "rst%u", slot);
        // A stored value too long for this buffer comes back as an error and is
        // skipped, which is the right answer: the page could not have written it.
        char buf[MAX_STYLE_LEN + 1];
        size_t len = sizeof(buf);
        if (nvs_get_str(handle, key, buf, &len) != ESP_OK) continue;
        std::string id(buf);
        if (valid_style_id(id)) {
            remote_style_[slot] = id;
            ESP_LOGI(TAG, "Host %u uses remote style \"%s\"", (unsigned) slot, id.c_str());
        }
    }
    nvs_close(handle);
}

const std::string &EspidfBleKeyboard::get_on_connect(uint8_t slot) const {
    static const std::string none;
    return slot < MAX_HOST_SLOTS ? on_connect_[slot] : none;
}

// Same rules as an override's action — a line break would end the stored value
// early — and written before it is kept, so a failed write is reported rather
// than lost at the next reboot.
bool EspidfBleKeyboard::set_on_connect(uint8_t slot, const std::string &action) {
    if (slot >= MAX_HOST_SLOTS || action.size() > MAX_ACTION_LEN ||
        action.find_first_of("\r\n") != std::string::npos)
        return false;
    nvs_handle_t handle;
    if (nvs_open("espidf_ble_kb", NVS_READWRITE, &handle) != ESP_OK) return false;
    char key[12];
    snprintf(key, sizeof(key), "onc%u", slot);
    esp_err_t err = action.empty() ? nvs_erase_key(handle, key) : nvs_set_str(handle, key, action.c_str());
    if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;   // clearing one that was never set
    if (err == ESP_OK) err = nvs_commit(handle);
    nvs_close(handle);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "On-connect action for host %u not saved: %s", (unsigned) slot, esp_err_to_name(err));
        return false;
    }
    {
        LockGuard guard(shared_lock_);
        on_connect_[slot] = action;
    }
    edits_++;
    ESP_LOGI(TAG, "On-connect action for host %u: %s", (unsigned) slot,
             action.empty() ? "(none)" : action.c_str());
    return true;
}

void EspidfBleKeyboard::load_on_connect_() {
    nvs_handle_t handle;
    if (nvs_open("espidf_ble_kb", NVS_READONLY, &handle) != ESP_OK) return;
    for (uint8_t slot = 0; slot < MAX_HOST_SLOTS; slot++) {
        char key[12];
        snprintf(key, sizeof(key), "onc%u", slot);
        char buf[MAX_ACTION_LEN + 1];
        size_t len = sizeof(buf);
        if (nvs_get_str(handle, key, buf, &len) == ESP_OK) on_connect_[slot] = buf;
    }
    nvs_close(handle);
}

const char *EspidfBleKeyboard::unicode_input_name(uint8_t method) {
    switch (method) {
        case UNICODE_FOLD: return "fold";
        case UNICODE_WINDOWS: return "windows";
        case UNICODE_LINUX: return "linux";
        default: return "";
    }
}

uint8_t EspidfBleKeyboard::unicode_input_from(const std::string &name) {
    for (uint8_t m = UNICODE_FOLD; m <= UNICODE_LINUX; m++)
        if (name == unicode_input_name(m)) return m;
    return UNICODE_UNSET;
}

EspidfBleKeyboard::TypingCfg EspidfBleKeyboard::get_slot_typing_default(uint8_t slot) const {
    TypingCfg cfg{(uint16_t) key_delay_ms_, unicode_input_};
    if (slot < MAX_HOST_SLOTS) {
        const HostSlotConfig &h = host_slot_configs_[slot];
        if (h.key_delay_ms != 0) cfg.delay = h.key_delay_ms;
        if (h.unicode_input != UNICODE_UNSET) cfg.method = h.unicode_input;
    }
    return cfg;
}

// The active host's typing: what Host Actions saved for it, and the YAML under that.
void EspidfBleKeyboard::apply_typing_(uint8_t slot) {
    TypingCfg cfg = get_slot_typing_default(slot);
    if (slot < MAX_HOST_SLOTS) {
        if (typing_[slot].delay != 0) cfg.delay = typing_[slot].delay;
        if (typing_[slot].method != UNICODE_UNSET) cfg.method = typing_[slot].method;
    }
    cur_key_delay_.store(cfg.delay);
    cur_unicode_.store(cfg.method);
}

// One u32 a slot: the delay in the low 16 bits and the method + 1 above them, 0
// for either one not set here. Written before it is kept, as set_on_connect is.
bool EspidfBleKeyboard::set_slot_typing(uint8_t slot, uint16_t delay_ms, uint8_t method) {
    if (slot >= MAX_HOST_SLOTS || (delay_ms != 0 && (delay_ms < 2 || delay_ms > 10000)) ||
        (method != UNICODE_UNSET && method > UNICODE_LINUX))
        return false;
    const uint32_t packed = delay_ms | (method == UNICODE_UNSET ? 0u : (uint32_t) (method + 1) << 16);
    nvs_handle_t handle;
    if (nvs_open("espidf_ble_kb", NVS_READWRITE, &handle) != ESP_OK) return false;
    char key[12];
    snprintf(key, sizeof(key), "typ%u", slot);
    esp_err_t err = packed == 0 ? nvs_erase_key(handle, key) : nvs_set_u32(handle, key, packed);
    if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;   // clearing one that was never set
    if (err == ESP_OK) err = nvs_commit(handle);
    nvs_close(handle);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Typing settings for host %u not saved: %s", (unsigned) slot, esp_err_to_name(err));
        return false;
    }
    typing_[slot] = {delay_ms, method};
    if (slot == active_slot_) apply_typing_(slot);
    edits_++;
    const TypingCfg def = get_slot_typing_default(slot);
    ESP_LOGI(TAG, "Typing on host %u: %u ms/char%s, missing chars by %s%s", (unsigned) slot,
             (unsigned) (delay_ms != 0 ? delay_ms : def.delay), delay_ms != 0 ? "" : " (default)",
             unicode_input_name(method != UNICODE_UNSET ? method : def.method),
             method != UNICODE_UNSET ? "" : " (default)");
    return true;
}

void EspidfBleKeyboard::load_typing_() {
    nvs_handle_t handle;
    if (nvs_open("espidf_ble_kb", NVS_READONLY, &handle) != ESP_OK) return;
    for (uint8_t slot = 0; slot < MAX_HOST_SLOTS; slot++) {
        char key[12];
        snprintf(key, sizeof(key), "typ%u", slot);
        uint32_t packed = 0;
        if (nvs_get_u32(handle, key, &packed) != ESP_OK) continue;
        const uint16_t delay = packed & 0xFFFF;
        const uint8_t method = (packed >> 16) & 0xFF;
        typing_[slot].delay = delay >= 2 && delay <= 10000 ? delay : 0;
        typing_[slot].method =
            method >= 1 && method <= UNICODE_LINUX + 1 ? (uint8_t) (method - 1) : (uint8_t) UNICODE_UNSET;
    }
    nvs_close(handle);
}

// ── Custom remote styles (NVS-persisted, sizes only in RAM) ────────
//
// Blobs under "cst<index>", for the reason icons are: NVS caps a string at 4000
// bytes, terminator included, and a long one needs a whole free page to itself,
// while a blob may span pages. Older firmware saved strings under
// "ctpl<index>". Those are read as they are, and become blobs the next time
// they are saved.

uint16_t EspidfBleKeyboard::get_custom_template_size(uint8_t index) const {
    return index < MAX_CUSTOM_TEMPLATES ? custom_template_sizes_[index] : 0;
}

bool EspidfBleKeyboard::read_custom_template(uint8_t index, std::string &out) const {
    // Whatever `out` held goes back first. A string made to outgrow its block asks
    // for twice as much, with the old one still held: reading one long style after
    // another took up to 3x the largest, not the one block checked for beforehand
    // (style_send_need).
    out.clear();
    out.shrink_to_fit();
    if (index >= MAX_CUSTOM_TEMPLATES || custom_template_sizes_[index] == 0) return false;
    nvs_handle_t handle;
    if (nvs_open("espidf_ble_kb", NVS_READONLY, &handle) != ESP_OK) return false;
    char key[12];
    snprintf(key, sizeof(key), "cst%u", (unsigned) index);
    size_t len = 0;
    bool ok = false;
    if (nvs_get_blob(handle, key, nullptr, &len) == ESP_OK && len > 0 && len <= MAX_TEMPLATE_LEN) {
        out.resize(len);
        ok = nvs_get_blob(handle, key, &out[0], &len) == ESP_OK;
    } else {
        snprintf(key, sizeof(key), "ctpl%u", (unsigned) index);
        // The length nvs_get_str reports counts the terminator it writes.
        if (nvs_get_str(handle, key, nullptr, &len) == ESP_OK && len > 1 && len <= MAX_TEMPLATE_LEN + 1u) {
            out.resize(len);
            ok = nvs_get_str(handle, key, &out[0], &len) == ESP_OK;
            if (ok) out.resize(len - 1);
        }
    }
    nvs_close(handle);
    if (!ok) out.clear();
    return ok;
}

bool EspidfBleKeyboard::stage_chunk_(uint16_t seq, const std::string &data, uint16_t cap,
                                     uint8_t kind) {
    // seq 0 restarts, so an upload that died halfway needs no timeout to clean
    // up after it — the next one simply overwrites what it left behind.
    if (seq == 0) {
        tpl_staging_.clear();
        tpl_next_seq_ = 0;
        staging_kind_ = kind;
    }
    if (kind != staging_kind_ || seq != tpl_next_seq_) return false;
    const size_t want = tpl_staging_.size() + data.size();
    if (want > cap) return false;
    // Control characters would break the JSON this is handed back inside, and
    // the page only ever sends compacted JSON, which contains none.
    for (char c : data) {
        if ((unsigned char) c < 0x20) return false;
    }
    if (want > tpl_staging_.capacity()) {
        // Doubled as it fills, but never past the cap, where appending would go on
        // to a block of nearly twice that. In a new string, since reserve() on one
        // that has grown doubles as well.
        std::string grown;
        grown.reserve(std::min<size_t>(cap, std::max(want, 2 * tpl_staging_.capacity())));
        grown += tpl_staging_;
        tpl_staging_.swap(grown);
    }
    tpl_staging_ += data;
    tpl_next_seq_++;
    return true;
}

void EspidfBleKeyboard::clear_staging_() {
    tpl_staging_.clear();
    tpl_staging_.shrink_to_fit();  // the staging copy is dead weight until the next upload
    tpl_next_seq_ = 0;
    staging_kind_ = STAGED_NONE;
}

bool EspidfBleKeyboard::stage_template_chunk(uint16_t seq, const std::string &data) {
    return stage_chunk_(seq, data, MAX_TEMPLATE_LEN, STAGED_STYLE);
}

EspidfBleKeyboard::TplSave EspidfBleKeyboard::commit_template(uint8_t index) {
    if (index >= MAX_CUSTOM_TEMPLATES || staging_kind_ != STAGED_STYLE || tpl_staging_.empty())
        return TplSave::NOTHING_STAGED;
    const size_t size = tpl_staging_.size();
    nvs_handle_t handle;
    bool ok = nvs_open("espidf_ble_kb", NVS_READWRITE, &handle) == ESP_OK;
    if (ok) {
        char key[12];
        snprintf(key, sizeof(key), "cst%u", (unsigned) index);
        ok = nvs_set_blob(handle, key, tpl_staging_.data(), size) == ESP_OK;
        // The string older firmware kept goes only once the blob is written: a
        // failed write leaves whatever was there before, readable as it was.
        if (ok) {
            snprintf(key, sizeof(key), "ctpl%u", (unsigned) index);
            nvs_erase_key(handle, key);
            ok = nvs_commit(handle) == ESP_OK;
        }
        nvs_close(handle);
    }
    clear_staging_();
    if (!ok) {
        ESP_LOGW(TAG, "Style %u not saved: NVS write failed", (unsigned) index);
        return TplSave::WRITE_FAILED;
    }
    custom_template_sizes_[index] = (uint16_t) size;
    ESP_LOGI(TAG, "Saved custom remote style %u (%u bytes)", (unsigned) index, (unsigned) size);
    return TplSave::OK;
}

bool EspidfBleKeyboard::delete_template(uint8_t index) {
    if (index >= MAX_CUSTOM_TEMPLATES) return false;
    nvs_handle_t handle;
    if (nvs_open("espidf_ble_kb", NVS_READWRITE, &handle) == ESP_OK) {
        char key[12];
        snprintf(key, sizeof(key), "cst%u", (unsigned) index);
        nvs_erase_key(handle, key);
        snprintf(key, sizeof(key), "ctpl%u", (unsigned) index);
        nvs_erase_key(handle, key);
        nvs_commit(handle);
        nvs_close(handle);
    }
    custom_template_sizes_[index] = 0;
    return true;
}

void EspidfBleKeyboard::load_templates_() {
    nvs_handle_t handle;
    if (nvs_open("espidf_ble_kb", NVS_READONLY, &handle) != ESP_OK) return;
    unsigned found = 0;
    for (uint8_t i = 0; i < MAX_CUSTOM_TEMPLATES; i++) {
        char key[12];
        // A null buffer asks for the length alone, so no body is read here.
        snprintf(key, sizeof(key), "cst%u", (unsigned) i);
        size_t len = 0;
        if (nvs_get_blob(handle, key, nullptr, &len) != ESP_OK) {
            snprintf(key, sizeof(key), "ctpl%u", (unsigned) i);
            size_t with_nul = 0;
            len = nvs_get_str(handle, key, nullptr, &with_nul) == ESP_OK && with_nul > 1 ? with_nul - 1 : 0;
        }
        if (len == 0) continue;
        if (len > MAX_TEMPLATE_LEN) {
            ESP_LOGW(TAG, "Style %u too big (%u B), ignored",
                     (unsigned) i, (unsigned) len);
            continue;
        }
        custom_template_sizes_[i] = (uint16_t) len;
        found++;
    }
    nvs_close(handle);
    if (found) ESP_LOGI(TAG, "Found %u custom remote style(s)", found);
}

// ── Imported icons (NVS-persisted, names only in RAM) ──────────────
//
// Bodies are blobs, not strings: NVS caps a string at 4000 bytes including its
// terminator, which is under MAX_ICON_LEN, while a blob may span pages.

const std::string &EspidfBleKeyboard::get_icon_name(uint8_t index) const {
    static const std::string none;
    return index < MAX_ICONS ? icon_names_[index] : none;
}

uint16_t EspidfBleKeyboard::get_icon_size(uint8_t index) const {
    return index < MAX_ICONS ? icon_sizes_[index] : 0;
}

int EspidfBleKeyboard::find_icon_(const std::string &name) const {
    if (name.empty()) return -1;
    for (uint8_t i = 0; i < MAX_ICONS; i++) {
        if (icon_names_[i] == name) return i;
    }
    return -1;
}

bool EspidfBleKeyboard::read_icon(const std::string &name, std::string &out) const {
    int index = find_icon_(name);
    if (index < 0) return false;
    nvs_handle_t handle;
    if (nvs_open("espidf_ble_kb", NVS_READONLY, &handle) != ESP_OK) return false;
    char key[12];
    snprintf(key, sizeof(key), "icn%d", index);
    size_t len = 0;
    bool ok = false;
    if (nvs_get_blob(handle, key, nullptr, &len) == ESP_OK && len > 0 && len <= MAX_ICON_LEN) {
        out.resize(len);
        ok = nvs_get_blob(handle, key, &out[0], &len) == ESP_OK;
        if (!ok) out.clear();
    }
    nvs_close(handle);
    return ok;
}

bool EspidfBleKeyboard::stage_icon_chunk(uint16_t seq, const std::string &data) {
    return stage_chunk_(seq, data, MAX_ICON_LEN, STAGED_ICON);
}

EspidfBleKeyboard::IconSave EspidfBleKeyboard::commit_icon(const std::string &name) {
    // Same rule as a style id, so a name can ride in a style's option string
    // and in a URL without either needing escaping.
    if (!valid_style_id(name)) return IconSave::BAD_NAME;
    if (staging_kind_ != STAGED_ICON || tpl_staging_.empty()) return IconSave::NOTHING_STAGED;
    int index = find_icon_(name);
    for (uint8_t i = 0; index < 0 && i < MAX_ICONS; i++) {
        if (icon_names_[i].empty()) index = i;
    }
    if (index < 0) return IconSave::FULL;

    nvs_handle_t handle;
    if (nvs_open("espidf_ble_kb", NVS_READWRITE, &handle) != ESP_OK) return IconSave::WRITE_FAILED;
    char bkey[12], nkey[12];
    snprintf(bkey, sizeof(bkey), "icn%d", index);
    snprintf(nkey, sizeof(nkey), "icnm%d", index);
    // Body before name. The name is what makes a slot count as taken at boot, so
    // a write that dies between the two leaves a free slot rather than a name
    // pointing at nothing.
    bool ok = nvs_set_blob(handle, bkey, tpl_staging_.data(), tpl_staging_.size()) == ESP_OK &&
              nvs_set_str(handle, nkey, name.c_str()) == ESP_OK && nvs_commit(handle) == ESP_OK;
    nvs_close(handle);
    if (!ok) {
        clear_staging_();
        ESP_LOGW(TAG, "Could not save icon \"%s\" — NVS write failed", name.c_str());
        return IconSave::WRITE_FAILED;
    }
    icon_names_[index] = name;
    icon_sizes_[index] = (uint16_t) tpl_staging_.size();
    clear_staging_();
    ESP_LOGI(TAG, "Saved icon \"%s\" in slot %d (%u bytes)", name.c_str(), index,
             (unsigned) icon_sizes_[index]);
    return IconSave::OK;
}

bool EspidfBleKeyboard::delete_icon(const std::string &name) {
    int index = find_icon_(name);
    if (index < 0) return false;
    nvs_handle_t handle;
    if (nvs_open("espidf_ble_kb", NVS_READWRITE, &handle) != ESP_OK) return false;
    char bkey[12], nkey[12];
    snprintf(bkey, sizeof(bkey), "icn%d", index);
    snprintf(nkey, sizeof(nkey), "icnm%d", index);
    // Name first, for the same reason commit_icon writes it last.
    nvs_erase_key(handle, nkey);
    nvs_erase_key(handle, bkey);
    nvs_commit(handle);
    nvs_close(handle);
    icon_names_[index].clear();
    icon_names_[index].shrink_to_fit();
    icon_sizes_[index] = 0;
    return true;
}

void EspidfBleKeyboard::load_icon_names_() {
    nvs_handle_t handle;
    if (nvs_open("espidf_ble_kb", NVS_READONLY, &handle) != ESP_OK) return;
    unsigned loaded = 0;
    for (uint8_t i = 0; i < MAX_ICONS; i++) {
        char bkey[12], nkey[12];
        snprintf(bkey, sizeof(bkey), "icn%u", i);
        snprintf(nkey, sizeof(nkey), "icnm%u", i);
        char name[MAX_STYLE_LEN + 1];
        size_t nlen = sizeof(name);
        if (nvs_get_str(handle, nkey, name, &nlen) != ESP_OK || !valid_style_id(name)) continue;
        // A null buffer asks for the length alone, so the body is never read.
        size_t blen = 0;
        if (nvs_get_blob(handle, bkey, nullptr, &blen) != ESP_OK || blen == 0 || blen > MAX_ICON_LEN)
            continue;
        icon_names_[i] = name;
        icon_sizes_[i] = (uint16_t) blen;
        loaded++;
    }
    nvs_close(handle);
    if (loaded) ESP_LOGI(TAG, "Found %u imported icon(s)", loaded);
}

// ── Per-host press-and-hold (NVS-persisted) ───────────────────────
//
// Same shape as the hidden list above (one comma-separated NVS entry per slot,
// key "hld<slot>"), but this one changes what a press *does*: a button named
// here is held down on the host for as long as it is held on the remote,
// instead of being tapped. Stored per host because push-to-talk belongs to the
// machine running the voice app, not to the phone holding the remote.

std::string EspidfBleKeyboard::hold_repeat_conflict(uint8_t slot,
                                                    const std::vector<std::string> &names,
                                                    bool checking_hold) const {
    if (slot >= MAX_HOST_SLOTS) return "";
    // A button can only own one meaning of "held": repeating a tap, or staying
    // down. Whichever list is *not* being written is the one to check against.
    const std::vector<std::string> &other = checking_hold ? repeat_[slot].names : hold_[slot];
    if (checking_hold && !repeat_[slot].set) return "";
    for (const auto &n : names)
        if (std::find(other.begin(), other.end(), n) != other.end()) return n;
    return "";
}

std::string EspidfBleKeyboard::hold_csv(uint8_t slot) const {
    if (slot >= MAX_HOST_SLOTS) return "";
    std::string csv;
    {
        LockGuard guard(shared_lock_);
        for (size_t i = 0; i < hold_[slot].size(); i++) {
            if (i > 0) csv += ",";
            csv += hold_[slot][i];
        }
    }
    // The keys with a long-press action ride along as <key>@long, after the
    // holds so the sensor's 255-character cut takes them first. A card from
    // before long presses matches no key to them and ignores them.
    for (const auto &k : long_keys(slot)) {
        if (!csv.empty()) csv += ",";
        csv += k + "@long";
    }
    return csv;
}

std::vector<std::string> EspidfBleKeyboard::long_keys(uint8_t slot) const {
    std::vector<std::string> out;
    if (slot >= MAX_HOST_SLOTS) return out;
    auto add = [&out](const std::string &name) {
        if (!is_long_name(name)) return;
        std::string key = name.substr(0, name.size() - 5);
        if (std::find(out.begin(), out.end(), key) == out.end()) out.push_back(key);
    };
    LockGuard guard(shared_lock_);
    for (const auto &o : nvs_overrides_[slot]) add(o.name);
    for (const auto &o : yaml_overrides_[slot]) add(o.name);
    return out;
}

// Home Assistant rejects state strings over 255 chars. Truncating on a name
// boundary keeps every name the card does receive usable — a half name would
// just be a button that mysteriously doesn't hold.
static std::string clamp_csv_for_sensor(const char *what, unsigned slot, std::string csv) {
    if (csv.size() <= 255) return csv;
    size_t cut = csv.rfind(',', 255);
    csv = (cut == std::string::npos) ? "" : csv.substr(0, cut);
    ESP_LOGW(TAG, "%s for host %u over 255 chars, truncated", what, slot);
    return csv;
}

void EspidfBleKeyboard::publish_hold_() {
    if (hold_sensor_ == nullptr) return;
    hold_sensor_->publish_state(
        clamp_csv_for_sensor("Hold list", style_slot(), hold_csv(style_slot())));
}

#ifdef USE_BLE_KB_KEY_NAMES
// The drawn host's spare-key names, {"spare20":"Monitor on"}, for the remote
// card's bare spare keys: it can't read the page's /override_labels over https.
// Whole names past the 255 characters a state holds are left out, and said so.
void EspidfBleKeyboard::publish_key_names_() {
    if (key_names_sensor_ == nullptr) return;
    size_t dropped = 0;
    const std::string json = labels_json(override_labels(style_slot()), true, 255, &dropped);
    if (dropped > 0)
        ESP_LOGW(TAG, "Key names for host %u over 255 chars; %u left out", (unsigned) style_slot(),
                 (unsigned) dropped);
    key_names_sensor_->publish_state(json);
}
#endif

void EspidfBleKeyboard::publish_repeat_() {
    if (repeat_sensor_ == nullptr) return;
    // Empty = never configured, which is the card's cue to keep its own
    // defaults — distinct from a configured-but-empty list ("<delay>,<rate>"
    // with no names), which means nothing repeats on this host.
    std::string csv;
    {
        LockGuard guard(shared_lock_);
        const RepeatCfg &r = repeat_[style_slot()];
        if (r.set) {
            csv = std::to_string(r.delay) + "," + std::to_string(r.rate);
            for (const auto &n : r.names) csv += "," + n;
        }
    }
    repeat_sensor_->publish_state(clamp_csv_for_sensor("Repeat list", style_slot(), csv));
}

EspidfBleKeyboard::SlotSave EspidfBleKeyboard::set_hold(uint8_t slot, const std::vector<std::string> &names) {
    if (slot >= MAX_HOST_SLOTS || names.size() > MAX_HOLD) return SlotSave::BAD;
    for (const auto &n : names) {
        if (!valid_override_name(n) || n.find(',') != std::string::npos) return SlotSave::BAD;
    }
    if (!hold_repeat_conflict(slot, names, true).empty()) return SlotSave::BAD;
    if (!save_slot_text("hld", slot, "Press-and-hold buttons", join_names(names))) return SlotSave::WRITE_FAILED;
    {
        LockGuard guard(shared_lock_);
        hold_[slot] = names;
    }
    if (slot == style_slot()) request_publish_(PUB_HOLD);
    ESP_LOGI(TAG, "Hold-to-send for host %u: %u button(s)",
             (unsigned) slot, (unsigned) names.size());
    return SlotSave::OK;
}

void EspidfBleKeyboard::load_hold_() {
    nvs_handle_t handle;
    if (nvs_open("espidf_ble_kb", NVS_READONLY, &handle) != ESP_OK) return;

    for (uint8_t slot = 0; slot < MAX_HOST_SLOTS; slot++) {
        char key[12];
        snprintf(key, sizeof(key), "hld%u", slot);

        size_t len = 0;
        if (nvs_get_str(handle, key, nullptr, &len) != ESP_OK || len == 0) continue;
        if (len > MAX_HOLD * 33 + 1) {
            ESP_LOGW(TAG, "Slot %u hold list too big (%u B), ignored",
                     (unsigned) slot, (unsigned) len);
            continue;
        }

        std::vector<char> buf(len);
        if (nvs_get_str(handle, key, buf.data(), &len) != ESP_OK) continue;

        std::string blob(buf.data());
        size_t start = 0;
        while (start < blob.size() && hold_[slot].size() < MAX_HOLD) {
            size_t end = blob.find(',', start);
            if (end == std::string::npos) end = blob.size();
            std::string name = blob.substr(start, end - start);
            start = end + 1;
            if (valid_override_name(name)) hold_[slot].push_back(name);
        }
        if (!hold_[slot].empty())
            ESP_LOGI(TAG, "Loaded %u press-and-hold button(s) for host %u",
                     (unsigned) hold_[slot].size(), (unsigned) slot);
    }
    nvs_close(handle);
}

// ── Per-host hold-to-repeat (NVS-persisted) ───────────────────────
//
// One NVS entry per slot (key "rpt<slot>"), value "<delay>,<rate>" followed by
// the action names that repeat. The first two comma fields are always numeric,
// so the same comma walk that reads the hidden list parses this unambiguously.
//
// Presentation only, like the hidden list: the browser holds the timer and
// re-sends an ordinary press, so nothing here runs an action. The device stores
// it so the setting follows the host rather than the phone that set it.
//
// Storing an empty name list is meaningful — it means "nothing repeats on this
// host" — so unlike the hidden buttons, an empty list still writes the key. Erasing
// it (clear_repeat) is what returns the slot to the page's own defaults.

EspidfBleKeyboard::SlotSave EspidfBleKeyboard::set_repeat(uint8_t slot, uint16_t delay, uint16_t rate,
                                                          const std::vector<std::string> &names) {
    if (slot >= MAX_HOST_SLOTS || names.size() > MAX_REPEAT_BUTTONS) return SlotSave::BAD;
    for (const auto &n : names) {
        // valid_override_name() already rejects '=', '|' and whitespace; the
        // comma is this list's own separator.
        if (!valid_override_name(n) || n.find(',') != std::string::npos) return SlotSave::BAD;
    }
    // The other half of the guard in set_hold(): a button that stays down while
    // held can't also re-fire while held.
    if (!hold_repeat_conflict(slot, names, false).empty()) return SlotSave::BAD;
    // Clamped rather than rejected: the bounds exist to keep the repeat usable
    // (see REPEAT_RATE_MIN and the dedup guards), not to police the caller.
    if (delay < REPEAT_DELAY_MIN) delay = REPEAT_DELAY_MIN;
    if (delay > REPEAT_DELAY_MAX) delay = REPEAT_DELAY_MAX;
    if (rate < REPEAT_RATE_MIN) rate = REPEAT_RATE_MIN;
    if (rate > REPEAT_RATE_MAX) rate = REPEAT_RATE_MAX;

    // "<delay>,<rate>,name,name". No names is still a text: nothing repeats here.
    std::string text = std::to_string(delay) + "," + std::to_string(rate);
    if (!names.empty()) text += "," + join_names(names);
    if (!save_slot_text("rpt", slot, "Repeat", text)) return SlotSave::WRITE_FAILED;
    {
        LockGuard guard(shared_lock_);
        repeat_[slot].set = true;
        repeat_[slot].delay = delay;
        repeat_[slot].rate = rate;
        repeat_[slot].names = names;
    }
    if (slot == style_slot()) request_publish_(PUB_REPEAT);
    ESP_LOGI(TAG, "Repeat for host %u: %u button(s), %ums then every %ums",
             (unsigned) slot, (unsigned) names.size(), (unsigned) delay, (unsigned) rate);
    return SlotSave::OK;
}

EspidfBleKeyboard::SlotSave EspidfBleKeyboard::clear_repeat(uint8_t slot) {
    if (slot >= MAX_HOST_SLOTS) return SlotSave::BAD;
    if (!save_slot_text("rpt", slot, "Repeat", "")) return SlotSave::WRITE_FAILED;   // no text, no key
    {
        LockGuard guard(shared_lock_);
        repeat_[slot] = RepeatCfg{};
    }
    if (slot == style_slot()) request_publish_(PUB_REPEAT);
    ESP_LOGI(TAG, "Repeat for host %u reset to defaults", (unsigned) slot);
    return SlotSave::OK;
}

void EspidfBleKeyboard::load_repeat_() {
    nvs_handle_t handle;
    if (nvs_open("espidf_ble_kb", NVS_READONLY, &handle) != ESP_OK) return;

    for (uint8_t slot = 0; slot < MAX_HOST_SLOTS; slot++) {
        char key[12];
        snprintf(key, sizeof(key), "rpt%u", slot);

        size_t len = 0;
        if (nvs_get_str(handle, key, nullptr, &len) != ESP_OK || len == 0) continue;
        if (len > MAX_REPEAT_BUTTONS * 33 + 16) {
            ESP_LOGW(TAG, "Slot %u repeat list too big (%u B), ignored",
                     (unsigned) slot, (unsigned) len);
            continue;
        }

        std::vector<char> buf(len);
        if (nvs_get_str(handle, key, buf.data(), &len) != ESP_OK) continue;

        std::string blob(buf.data());
        RepeatCfg cfg;
        size_t start = 0;
        for (int field = 0; start <= blob.size(); field++) {
            size_t end = blob.find(',', start);
            if (end == std::string::npos) end = blob.size();
            std::string tok = blob.substr(start, end - start);
            if (field == 0) {
                cfg.delay = (uint16_t) atoi(tok.c_str());
            } else if (field == 1) {
                cfg.rate = (uint16_t) atoi(tok.c_str());
            } else if (valid_override_name(tok) && cfg.names.size() < MAX_REPEAT_BUTTONS) {
                cfg.names.push_back(tok);
            }
            if (end == blob.size()) break;
            start = end + 1;
        }
        // A blob written by an older or corrupt build could carry out-of-range
        // timings; clamp on the way in so the page never gets a useless rate.
        if (cfg.delay < REPEAT_DELAY_MIN) cfg.delay = REPEAT_DELAY_MIN;
        if (cfg.delay > REPEAT_DELAY_MAX) cfg.delay = REPEAT_DELAY_MAX;
        if (cfg.rate < REPEAT_RATE_MIN) cfg.rate = REPEAT_RATE_MIN;
        if (cfg.rate > REPEAT_RATE_MAX) cfg.rate = REPEAT_RATE_MAX;
        cfg.set = true;
        repeat_[slot] = cfg;
        ESP_LOGI(TAG, "Loaded repeat for host %u: %u button(s), %ums/%ums",
                 (unsigned) slot, (unsigned) cfg.names.size(),
                 (unsigned) cfg.delay, (unsigned) cfg.rate);
    }
    nvs_close(handle);
}

// ── User-editable macros (NVS-persisted) ──────────────────────────
//
// Each has a place in storage, macro<N>_name and macro<N>_act, which macro_at_
// keeps. A new one goes behind the last, so the places are in the list's order, and
// deleting one leaves its place open: load_macros_() has passed over a place without
// both texts in every release. So a save writes that macro alone, and a delete only
// erases, which needs no room. Moving the rest up at every delete, as this once did,
// needs room for each of them, and a full storage that refused some of it left names
// with another macro's action.

void EspidfBleKeyboard::load_macros_() {
    nvs_handle_t handle;
    if (nvs_open("espidf_ble_kb", NVS_READONLY, &handle) != ESP_OK) return;

    uint8_t count = 0;
    if (nvs_get_u8(handle, "macro_cnt", &count) == ESP_OK) {
        for (uint8_t i = 0; i < count && i < MAX_MACROS; i++) {
            char key[16];
            char buf[256];
            size_t len;
            std::string name, action;

            snprintf(key, sizeof(key), "macro%u_name", i);
            len = sizeof(buf);
            if (nvs_get_str(handle, key, buf, &len) == ESP_OK)
                name = buf;

            snprintf(key, sizeof(key), "macro%u_act", i);
            // Read at its own length, up to MAX_MACRO_LEN: past 255 since v1.24.0,
            // too long for a buffer here. The length counts the terminator.
            len = 0;
            if (nvs_get_str(handle, key, nullptr, &len) == ESP_OK && len > 1) {
                if (len > MAX_MACRO_LEN + 1u) {
                    ESP_LOGW(TAG, "Macro %u: over %u chars, not loaded", i, (unsigned) MAX_MACRO_LEN);
                } else {
                    action.resize(len);
                    if (nvs_get_str(handle, key, &action[0], &len) == ESP_OK)
                        action.resize(len - 1);
                    else
                        action.clear();
                }
            }

            if (!name.empty() && !action.empty()) {
                macro_at_[macros_.size()] = i;
                macros_.push_back({name, action});
                ESP_LOGI(TAG, "Loaded macro %u: %s -> %s", i, name.c_str(), action.c_str());
            }
        }
    }
    nvs_close(handle);
}

// Its action first, being the one storage is likelier to refuse: nothing has changed
// yet when it does.
static esp_err_t write_macro(nvs_handle_t handle, uint8_t at, const std::string &name, const std::string &action) {
    char key[16];
    snprintf(key, sizeof(key), "macro%u_act", at);
    const esp_err_t err = nvs_set_str(handle, key, action.c_str());
    if (err != ESP_OK) return err;
    snprintf(key, sizeof(key), "macro%u_name", at);
    return nvs_set_str(handle, key, name.c_str());
}

// Its name first: the place is open from then on.
static esp_err_t erase_macro(nvs_handle_t handle, uint8_t at) {
    char key[16];
    snprintf(key, sizeof(key), "macro%u_name", at);
    const esp_err_t err = nvs_erase_key(handle, key);
    snprintf(key, sizeof(key), "macro%u_act", at);
    nvs_erase_key(handle, key);
    return err == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : err;
}

// For a new macro when the last place is taken: every one behind an open place moves
// up. It leaves its old place only once it is in the new, so one that storage refuses
// is still where it was.
esp_err_t EspidfBleKeyboard::close_macro_places_(uint32_t handle) {
    for (uint8_t i = 0; i < macros_.size(); i++) {
        if (macro_at_[i] == i) continue;
        const esp_err_t err = write_macro(handle, i, macros_[i].name, macros_[i].action);
        if (err != ESP_OK) {
            erase_macro(handle, i);
            return err;
        }
        erase_macro(handle, macro_at_[i]);
        macro_at_[i] = i;
    }
    return ESP_OK;
}

// Names are referenced by `macro:<name>`, so they have to be unambiguous and
// survive the action parser. A '|' would split the reference into steps (or
// into alternate: branches); a duplicate would make it ambiguous which macro
// is meant. ':' needs no restriction — everything after the first one is the
// name, so "macro:My:Thing" still resolves.
bool EspidfBleKeyboard::macro_name_available(const std::string &name, int skip_index) const {
    if (name.find('|') != std::string::npos) return false;
    for (size_t i = 0; i < macros_.size(); i++) {
        if ((int) i == skip_index) continue;
        if (macros_[i].name == name) return false;
    }
    return true;
}

size_t EspidfBleKeyboard::macro_text() const {
    size_t n = 0;
    for (const auto &m : macros_) n += m.name.size() + m.action.size();
    return n;
}

// As set_override counts its text: replacing a macro counts only what it adds,
// so an edit that shortens one is never refused, however full the rest are.
bool EspidfBleKeyboard::macro_text_fits(int skip_index, size_t name_len, size_t action_len) const {
    size_t was = 0;
    if (skip_index >= 0 && (size_t) skip_index < macros_.size())
        was = macros_[skip_index].name.size() + macros_[skip_index].action.size();
    const size_t now = name_len + action_len;
    return now <= was || macro_text() - was + now <= MAX_MACRO_TEXT;
}

bool EspidfBleKeyboard::add_macro(const std::string &name, const std::string &action) {
    if (macros_.size() >= MAX_MACROS) return false;
    if (!macro_name_available(name, -1)) return false;
    if (action.size() > MAX_MACRO_LEN || !macro_text_fits(-1, name.size(), action.size())) return false;
    // Into storage first, here and below: the list never has what storage refused.
    uint8_t at = macros_.empty() ? 0 : macro_at_[macros_.size() - 1] + 1;
    nvs_handle_t handle;
    esp_err_t err = nvs_open("espidf_ble_kb", NVS_READWRITE, &handle);
    if (err == ESP_OK) {
        if (at >= MAX_MACROS) {
            err = close_macro_places_(handle);
            at = (uint8_t) macros_.size();
        }
        // How far load_macros_() looks, so before the macro: raised for nothing, it finds an open place.
        if (err == ESP_OK) err = nvs_set_u8(handle, "macro_cnt", at + 1);
        if (err == ESP_OK) {
            err = write_macro(handle, at, name, action);
            if (err != ESP_OK) erase_macro(handle, at);
        }
        err = close_storage(handle, err);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Macro %s not saved: %s", name.c_str(), esp_err_to_name(err));
        return false;
    }
    macro_at_[macros_.size()] = at;
    {
        LockGuard guard(shared_lock_);
        macros_.push_back({name, action});
    }
    edits_++;
    ESP_LOGI(TAG, "Added macro: %s -> %s", name.c_str(), action.c_str());
    return true;
}

bool EspidfBleKeyboard::update_macro(uint8_t index, const std::string &name, const std::string &action) {
    if (index >= macros_.size()) return false;
    // skip_index so renaming a macro to the name it already has still saves.
    if (!macro_name_available(name, (int) index)) return false;
    if (action.size() > MAX_MACRO_LEN || !macro_text_fits((int) index, name.size(), action.size())) return false;
    nvs_handle_t handle;
    esp_err_t err = nvs_open("espidf_ble_kb", NVS_READWRITE, &handle);
    if (err == ESP_OK) {
        err = write_macro(handle, macro_at_[index], name, action);
        // With the name refused the action goes back, for which taking it out made room.
        if (err != ESP_OK) write_macro(handle, macro_at_[index], macros_[index].name, macros_[index].action);
        err = close_storage(handle, err);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Macro %s not saved: %s", name.c_str(), esp_err_to_name(err));
        return false;
    }
    {
        LockGuard guard(shared_lock_);
        macros_[index].name = name;
        macros_[index].action = action;
    }
    edits_++;
    ESP_LOGI(TAG, "Updated macro %u: %s -> %s", index, name.c_str(), action.c_str());
    return true;
}

bool EspidfBleKeyboard::delete_macro(uint8_t index) {
    if (index >= macros_.size()) return false;
    nvs_handle_t handle;
    esp_err_t err = nvs_open("espidf_ble_kb", NVS_READWRITE, &handle);
    if (err == ESP_OK) err = close_storage(handle, erase_macro(handle, macro_at_[index]));
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Macro %s not deleted: %s", macros_[index].name.c_str(), esp_err_to_name(err));
        return false;
    }
    ESP_LOGI(TAG, "Deleted macro %u: %s", index, macros_[index].name.c_str());
    {
        LockGuard guard(shared_lock_);
        macros_.erase(macros_.begin() + index);
    }
    memmove(macro_at_ + index, macro_at_ + index + 1, macros_.size() - index);
    edits_++;
    // Erasing from the middle renumbers everything after it, so any automation
    // holding one of those indices now points at a different macro. Say so here
    // — it's the moment the drift happens, and nothing else would show it.
    if (index < macros_.size())
        ESP_LOGW(TAG, "Macros %u+ shifted down; index callers now run other macros", index);
    return true;
}

// The slot a host had before it paired on another one. Its name stays with the slot, as
// in a move (assign_host_slot_).
void EspidfBleKeyboard::clear_moved_host_(uint8_t slot, uint8_t to) {
    ESP_LOGW(TAG, "Host slot %u is empty now: its host paired on slot %u", slot, to);
    hosts_[slot].occupied = false;
    hosts_[slot].has_identity = false;
    memset(hosts_[slot].addr, 0, sizeof(esp_bd_addr_t));
    memset(hosts_[slot].identity, 0, sizeof(esp_bd_addr_t));
}

void EspidfBleKeyboard::assign_host_slot_(uint8_t slot, const esp_bd_addr_t addr, esp_ble_addr_type_t addr_type) {
    if (slot >= MAX_HOST_SLOTS) return;
    // Check if this address is already in another slot
    for (uint8_t i = 0; i < MAX_HOST_SLOTS; i++) {
        if (hosts_[i].occupied && memcmp(hosts_[i].addr, addr, sizeof(esp_bd_addr_t)) == 0) {
            if (i == slot) return;  // Already in the right slot
            // Move from old slot to new slot, identity included — it describes
            // the host, not the seat it sits in.
            hosts_[slot].has_identity = hosts_[i].has_identity;
            memcpy(hosts_[slot].identity, hosts_[i].identity, sizeof(esp_bd_addr_t));
            hosts_[i].occupied = false;
            hosts_[i].has_identity = false;
            memset(hosts_[i].identity, 0, sizeof(esp_bd_addr_t));
            memcpy(hosts_[slot].addr, addr, sizeof(esp_bd_addr_t));
            hosts_[slot].addr_type = addr_type;
            hosts_[slot].occupied = true;
            ESP_LOGI(TAG, "Host slot %u assigned: %02X:%02X:%02X:%02X:%02X:%02X", slot,
                     addr[0], addr[1], addr[2], addr[3], addr[4], addr[5]);
            return;
        }
    }
    // A different host taking this slot: drop the previous occupant's identity,
    // or the slot would report a machine that no longer owns it.
    hosts_[slot].has_identity = false;
    memset(hosts_[slot].identity, 0, sizeof(esp_bd_addr_t));
    memcpy(hosts_[slot].addr, addr, sizeof(esp_bd_addr_t));
    hosts_[slot].addr_type = addr_type;
    hosts_[slot].occupied = true;
    ESP_LOGI(TAG, "Host slot %u assigned: %02X:%02X:%02X:%02X:%02X:%02X", slot,
             addr[0], addr[1], addr[2], addr[3], addr[4], addr[5]);
}

// Everything a host slot lends the remote: which buttons it hides, which it
// holds, which it repeats, and the style it is drawn in. All four read
// style_slot(), so they move together or not at all.
void EspidfBleKeyboard::publish_remote_lists_() {
    publish_hidden_();
    publish_hold_();
    publish_repeat_();
    publish_remote_style_();
}

// The end of an action string that switched host: the remote catches up with
// wherever the action left the keyboard. A visit that came home has nothing to
// publish, which is the whole point of holding it. A visit to the slot it was
// already on is over too: the next back goes to the earlier slot again.
void EspidfBleKeyboard::release_style_hold_() {
    back_stays_ = false;
    const int8_t held = style_hold_.exchange(-1);
    if (held >= 0 && (uint8_t) held != active_slot_) request_publish_(PUB_LISTS);
}

bool EspidfBleKeyboard::is_advertising() const { return s_adv_running.load(); }

// One host switch at a time. A switch drops one link and builds the next, and two
// that overlap went wrong twice on 2026-12-17, both from taps on the page's host
// bar. A tap 90 ms after the last host connected ran the heap out (an abort in the
// panel rebuild, the first small allocation to find nothing left). A tap while the
// last host was still connecting left that host's link open: it finished
// connecting after the keyboard had moved on, so two hosts were up, the keyboard
// kept the newer, and the older thought itself connected and ignored every
// invitation until a restart. So a switch waits while the last one is still in
// play, until its host is connected and ready, the slot has no radio, or
// SWITCH_SETTLE_MS has passed. It also waits while free memory is under
// SWITCH_FLOOR, as a switch takes several KB for about a second. SWITCH_WAIT_MS
// bounds the wait, so a build that idles below the floor still switches, later.
// Free memory here is MALLOC_CAP_8BIT, what allocations come from: the page's
// memory readout and the debug sensor count about 29 KB of IRAM besides.
static const uint32_t SWITCH_SETTLE_MS = 3000;
static const size_t SWITCH_FLOOR = 10 * 1024;
static const uint32_t SWITCH_WAIT_MS = 15000;

bool EspidfBleKeyboard::switch_settled_() const {
    const uint32_t at = switch_started_ms_.load();
    return at == 0 || host_ready_() || !slot_broadcasts(active_slot_) || millis() - at >= SWITCH_SETTLE_MS;
}

bool EspidfBleKeyboard::switch_room_() const {
    return switch_settled_() && heap_caps_get_free_size(MALLOC_CAP_8BIT) >= SWITCH_FLOOR;
}

// Bluedroid's own note of which of this keyboard's addresses a link was made to. It writes
// nothing when it has no such link. Weak, as it isn't part of ESP-IDF's public API.
extern "C" __attribute__((weak)) void BTM_ReadConnectionAddr(uint8_t *remote_bda, uint8_t *local_addr, uint8_t *addr_type);

// Whether a host that connects now can only mean the active slot. Just after a switch it may
// have answered the slot before: a connection is announced a little after it is made.
bool EspidfBleKeyboard::slot_certain_() const {
    return previous_slot_ < 0 || millis() - switch_started_ms_.load() >= SWITCH_SETTLE_MS;
}

// The slot whose address this host connected to. Each slot has an address of its own, so
// that is the one it belongs on.
uint8_t EspidfBleKeyboard::slot_called_(const esp_bd_addr_t peer) const {
    if (slot_certain_() || BTM_ReadConnectionAddr == nullptr) return active_slot_;
    esp_bd_addr_t remote, local = {};
    uint8_t type = 0;
    memcpy(remote, peer, sizeof(esp_bd_addr_t));
    BTM_ReadConnectionAddr(remote, local, &type);
    for (uint8_t i = 0; i < host_slots_; i++)
        if (memcmp(slot_addrs_[i], local, sizeof(esp_bd_addr_t)) == 0) return i;
    return active_slot_;
}

// The slot of the host that is connected, or about to be announced.
uint8_t EspidfBleKeyboard::slot_linked_(const esp_bd_addr_t peer) const {
    const int8_t slot = link_slot_.load();
    return slot >= 0 ? (uint8_t) slot : slot_called_(peer);
}

// Whether a device that asks to pair may. It has one pairing with this keyboard, whichever
// slot that was made on: another one replaces it, and from then on the device is cut off
// each time it connects to its first slot. So one that is paired on another slot is turned
// away and keeps that pairing, unless it can't be reached on that slot any more. And unless
// the ESP-IDF underneath has dropped the pairing by the time it asks: refused, the device
// would be left with none, so there it pairs, and moves to this slot.
bool EspidfBleKeyboard::may_pair_(const esp_bd_addr_t peer) {
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 1, 1) || \
    (ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 5, 6) && ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(6, 0, 0)) || \
    (ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 4, 5) && ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(5, 5, 0))
    const int8_t slot = find_slot_for_peer(peer);
    if (slot < 0 || slot >= (int8_t) host_slots_ || slot == (int8_t) slot_linked_(peer) ||
        !slot_broadcasts((uint8_t) slot) || !peer_is_bonded(peer))
        return true;
    queue_host_reject(peer, (uint8_t) slot, true);
    return false;
#else
    return true;
#endif
}

// Whether switch_host() goes ahead now. If so, a switch left waiting from before
// is overtaken by this one. If not, a chain pauses at this step on whichever
// task runs it, since the steps after it (wait:connected, keys meant for the new
// host) count on the switch having happened. Anything else (the web page, Home
// Assistant, a button) leaves the slot for loop() to switch to once there is
// room and returns at once; an ask made meanwhile replaces it, so a run of taps
// ends on the last host tapped instead of visiting each one.
bool EspidfBleKeyboard::switch_has_room_(uint8_t slot, bool from_action) {
    const TaskHandle_t self = xTaskGetCurrentTaskHandle();
    // An action's switch to the host already connected keeps its link (see
    // switch_host): nothing is dropped or built, so there is nothing to wait for,
    // and a switch someone else left waiting still stands.
    if (from_action && slot == active_slot_ && is_connected_ && link_slot_.load() == (int8_t) slot) return true;
    if ((self == loop_task_ && switch_now_) || switch_room_()) {
        pending_switch_.store(-1);
        switch_started_ms_.store(millis() | 1);
        return true;
    }
    if (switch_settled_())
        ESP_LOGW(TAG, "Switch to slot %u waits for memory: %u B free", (unsigned) slot,
                 (unsigned) heap_caps_get_free_size(MALLOC_CAP_8BIT));
    else
        ESP_LOGI(TAG, "Switch to slot %u waits for the last switch to finish", (unsigned) slot);
    const bool on_loop = self == loop_task_;
    if (from_action && (on_loop || (action_task_ != nullptr && self == action_task_))) {
        const uint32_t start = millis();
        while (!switch_room_() && millis() - start < SWITCH_WAIT_MS) {
            vTaskDelay(pdMS_TO_TICKS(50));
            if (on_loop) App.feed_wdt();
            if (stopping_()) return false;   // stop: reached the chain waiting here
        }
        pending_switch_.store(-1);
        switch_started_ms_.store(millis() | 1);
        return true;
    }
    if (pending_switch_.load() < 0) pending_switch_ms_.store(millis());
    pending_switch_.store((int8_t) slot);
    return false;
}

void EspidfBleKeyboard::switch_host(uint8_t slot, bool from_action) {
    if (slot >= host_slots_) {
        ESP_LOGW(TAG, "Invalid host slot %u (max %u)", slot, host_slots_ - 1);
        return;
    }
    if (!switch_has_room_(slot, from_action)) return;
    // A timer on its slot's page is on a visit from here (timer_page_ctx_).
    if (from_action && timer_page_ctx_ >= 0 && timer_left_ctx_ < 0) timer_left_ctx_ = (int8_t) active_slot_;
    // And a Host Action run from another slot's page (page_slot_ctx_).
    if (from_action && page_slot_ctx_ >= 0 && page_left_ctx_ < 0) page_left_ctx_ = (int8_t) active_slot_;

    // An action switching to the host it is already connected to — a macro that
    // visits host 5, run on host 5 — keeps that link. Dropping it would only make
    // wait:connected sit through a reconnect, and a reconnect is a chance for the
    // host to lose its bond (see ESP_GATTS_CONNECT_EVT). Everything else a switch
    // applies is this slot's already. The web page's host bar and Home
    // Assistant's service still reconnect a host tapped while it is active.
    const bool same_slot = (slot == active_slot_);
    const bool keep_link = from_action && same_slot && is_connected_ && link_slot_.load() == (int8_t) slot;

    // Let go of anything held before the link to the old host drops, or it is
    // left holding the key until it notices the disconnect.
    if (!keep_link) release_held();
    // Text still waiting to be typed was meant for the host being left. Kept, it
    // would go to whichever host connects next.
    if (!same_slot) {
        drop_typing_("switched host");
        drop_mouse_motion_();
        // A screen keyboard is its host's, and so is where its highlight was.
        skb_disarm_("switched host");
    }

    // A switch made inside an action string leaves the remote drawn for the slot
    // it was showing until that whole action has run (release_style_hold_), so a
    // macro that visits another host and comes back never re-skins it on the way
    // through. Any other switch — the web page's host bar, Home Assistant's
    // service — re-skins now, and clears a hold as it goes, which is also what
    // recovers one whose action never unwound.
    if (!from_action)
        style_hold_.store(-1);
    else if (style_hold_.load() < 0)
        style_hold_.store((int8_t) active_slot_);

    // Remembered whichever way the switch was asked for — a verb, a button, the
    // web page or Home Assistant — so switch_host:back always means "where it
    // was before this". A switch to the slot already active keeps the earlier
    // one, so a host bar tapped twice still toggles. Inside an action it is a
    // visit that is already there, and that action's back stays put rather than
    // leaving for the earlier slot (back_stays_, cleared when the action ends).
    if (!same_slot) {
        previous_slot_ = (int8_t) active_slot_;
        back_stays_ = false;
    } else if (from_action) {
        back_stays_ = true;
    }
    if (keep_link) {
        ESP_LOGI(TAG, "Host slot %u is already connected; keeping its link", (unsigned) slot);
        return;
    }
    active_slot_ = slot;
    save_host_slots_();
    // Published by loop(): this runs on the web task and the action task too.
    request_publish_(PUB_ACTIVE_HOST);
    // The new host may hide, hold and repeat a different set of buttons, and
    // may draw its remote in a different style — unless the remote is being
    // held on the slot it started this action on.
    if (style_hold_.load() < 0) request_publish_(PUB_LISTS);
    // @host, @slot and @mac all just changed. A rebuild, not a publish: the panel
    // string is only rebuilt when this is set, and a switch made with no host
    // connected has no disconnect to set it.
    pending_lcd_publish_.store(true);

    // Re-apply security params for the new slot's passkey config
    bool slot_has_pk; uint32_t slot_pk; bool slot_sc;
    get_active_slot_passkey(slot_has_pk, slot_pk, slot_sc);
    apply_security_params(slot_has_pk);

    // Its keyboard layout: its own, else its default — never the last host's.
    apply_layout_(slot);
    // ... and its typing pace and way with characters its layout lacks.
    apply_typing_(slot);

    // Apply this host's saved goto calibration (if any).
    load_goto_scale_for_host(slot);

    // A resolvable private address — bits [7:6] of its first byte are 01 — is a
    // phone's, and has rotated since it was stored, so directed advertising at
    // it would never be answered. Everything else can be invited directly.
    // An invitation still waiting from an earlier switch — one overtaken before
    // its link dropped — was for that slot's host, not this one's.
    s_directed_adv_pending = false;
    const bool rpa = hosts_[slot].occupied && (hosts_[slot].addr[0] >> 6) == 0x01;
    if (hosts_[slot].occupied && slot_broadcasts(slot) && !rpa) {
        s_directed_adv_pending = true;
        memcpy(s_directed_addr, hosts_[slot].addr, sizeof(esp_bd_addr_t));
        s_directed_addr_type = hosts_[slot].addr_type;
    }
    // else: empty slot, or a phone — undirected advertising, and the host comes
    // back in its own time.

    // One line saying what this slot is and what is about to be done about it:
    // when a host does not come back, whether it was ever invited and whether
    // this keyboard still holds its pairing key is the whole question.
    ESP_LOGI(TAG, "Switching to slot %u (%s, bond %s), %s advertising", slot,
             !hosts_[slot].occupied ? "empty" : rpa ? "rotating address" : "fixed address",
             host_slot_bonded(slot) ? "yes" : "no",
             !slot_broadcasts(slot) ? "no" : s_directed_adv_pending ? "directed" : "undirected");

#ifdef USE_BLE_KB_USB
    // Leaving the USB port: its releases above are already queued, and the PC
    // collects them as the radio starts calling the next host. Picking the USB
    // slot again while on it links the port again on the next loop pass.
    if (usb_linked_.load()) {
        usb_unlink_(false);
        do_start_advertising();
        return;
    }
#endif
    if (is_connected_) {
        // Disconnect current host; DISCONNECT_EVT will trigger advertising
        esp_ble_gatts_close(s_gatts_if, conn_id_);
    } else if (same_slot && !s_directed_adv_pending && s_adv_running.load()) {
        // Already advertising for this very slot, and an undirected cycle has
        // nothing to re-aim. Switching to the host that is already selected —
        // a card tapped twice, an automation firing again — would otherwise
        // stop and restart the advertising that host may be part-way through
        // answering.
        ESP_LOGD(TAG, "ADV: already advertising for slot %u", slot);
    } else {
        // Not connected — stop current advertising and restart
        esp_ble_gap_stop_advertising();
        do_start_advertising();
    }
}

// Every bond the slot's host is filed under. The stack takes a bond out of flash
// only by the exact address it was filed under, and a phone's is often not the
// one it last connected from: the pairing stayed, and a forgotten phone was back
// after a restart. keep_shared leaves a bond that another slot's host matches as
// well. `addr` is what to ask for when no bond matches, or none can be read.
void EspidfBleKeyboard::remove_host_bonds_(uint8_t slot, const esp_bd_addr_t addr, bool keep_shared) {
    // Read before the walk: this takes the bond list's lock itself.
    esp_bd_addr_t id;
    const bool has_id = peer_identity_addr(addr, id);
    esp_bd_addr_t filed_at[4];
    uint8_t n = 0;
    bool matched = false;
    with_bond_list([&](const esp_ble_bond_dev_t *list, int count) {
        for (int b = 0; b < count && n < 4; b++) {
            const auto &dev = list[b];
            const bool dev_has_id = (dev.bond_key.key_mask & ESP_BLE_ID_KEY_MASK) != 0;
            // Either way round, as presence_refresh_() matches.
            auto filed = [&](const esp_bd_addr_t a) {
                return memcmp(dev.bd_addr, a, sizeof(esp_bd_addr_t)) == 0 ||
                       (dev_has_id && memcmp(dev.bond_key.pid_key.static_addr, a, sizeof(esp_bd_addr_t)) == 0);
            };
            auto is_host = [&](const HostSlot &h) {
                return h.occupied && (filed(h.addr) || (h.has_identity && filed(h.identity)));
            };
            if (!filed(addr) && !(has_id && filed(id)) && !is_host(hosts_[slot])) continue;
            matched = true;
            bool shared = false;
            for (uint8_t i = 0; keep_shared && i < host_slots_ && !shared; i++) shared = i != slot && is_host(hosts_[i]);
            if (!shared) memcpy(filed_at[n++], dev.bd_addr, sizeof(esp_bd_addr_t));
        }
    });
    for (uint8_t i = 0; i < n; i++) esp_ble_remove_bond_device(filed_at[i]);
    if (!matched) esp_ble_remove_bond_device(const_cast<uint8_t *>(addr));
    else if (n == 0) ESP_LOGI(TAG, "Bond kept: another slot holds the same host");
}

#ifdef USE_BLE_KB_REMOTE_CODES
// A TV files what it knows of a device under its address, and forgetting the TV here changes
// nothing there. One that had the slot as its remote leaves it out of its Bluetooth menu for
// good, and one that read what this keyboard sends before there were codes may not read it
// again. Under a new address it meets a device it has never seen. Other slots keep theirs.
void EspidfBleKeyboard::new_slot_addr_(uint8_t slot) {
    char key[16] = "";
    if (remote_codes_of(slot) != nullptr) snprintf(key, sizeof(key), "slot%u_laddr", slot);
#ifdef USE_BLE_KB_REMOTE_IDENTITY
    if (remote_identity_of(slot) != nullptr) snprintf(key, sizeof(key), "slot%u_raddr", slot);
#endif
    if (key[0] == 0) return;

    esp_bd_addr_t addr;
    esp_fill_random(addr, sizeof(addr));
    addr[0] |= 0xC0;  // random static, as in generate_slot_addrs_()
    nvs_handle_t handle;
    esp_err_t err = nvs_open("espidf_ble_kb", NVS_READWRITE, &handle);
    if (err == ESP_OK) {
        err = nvs_set_blob(handle, key, addr, sizeof(addr));
        if (err == ESP_OK) err = nvs_commit(handle);
        nvs_close(handle);
    }
    if (err != ESP_OK) {  // it would be gone with the next restart, and the pairing with it
        ESP_LOGW(TAG, "Slot %u keeps its address, as a new one can't be stored: %s", slot, esp_err_to_name(err));
        return;
    }
    memcpy(slot_addrs_[slot], addr, sizeof(addr));
    char text[18];
    format_bd_addr(addr, text);
    ESP_LOGI(TAG, "Slot %u has a new address, %s: its TV takes it for a new device", slot, text);
#ifdef USE_BLE_KB_WAKE
    if (wake_now_.load() != 0) adv_again();  // a packet may be going out from the old one
#endif
    if (slot != active_slot_) return;
    // Called from it at once, or as soon as the host that is connected is gone. One the slot
    // doesn't know yet, as it is still pairing, is hung up on here, the slot's own below.
    if (!is_connected_) {
        esp_ble_gap_stop_advertising();
        do_start_advertising();
    } else if (!hosts_[slot].occupied) {
        esp_ble_gatts_close(s_gatts_if, conn_id_);
    }
}

#endif
void EspidfBleKeyboard::forget_host(uint8_t slot) {
#ifdef USE_BLE_KB_REMOTE_CODES
    new_slot_addr_(slot);  // of an empty slot too, as its TV may still know it
#endif
    if (slot >= MAX_HOST_SLOTS || !hosts_[slot].occupied) return;

    ESP_LOGI(TAG, "Forgetting host slot %u", slot);

    // Remove the BLE bond
    remove_host_bonds_(slot, hosts_[slot].addr, true);
    bond_log_record(BOND_LOSS_FORGET, 0, slot, hosts_[slot].addr);

    // Clear the slot
    hosts_[slot].occupied = false;
    memset(hosts_[slot].addr, 0, sizeof(esp_bd_addr_t));
    hosts_[slot].has_identity = false;
    memset(hosts_[slot].identity, 0, sizeof(esp_bd_addr_t));
    hosts_[slot].name.clear();

    save_host_slots_();

    // If this was the active slot and we're connected, disconnect
    if (slot == active_slot_ && is_connected_) {
        esp_ble_gatts_close(s_gatts_if, conn_id_);
    }
}

bool EspidfBleKeyboard::get_active_slot_passkey(bool &has_passkey, uint32_t &passkey, bool &secure_connections) const {
    const auto &cfg = host_slot_configs_[active_slot_];
    if (cfg.has_passkey) {
        has_passkey = true;
        passkey = cfg.passkey;
        secure_connections = cfg.secure_connections;
        return true;
    }
#ifdef USE_BLE_KB_REMOTE_IDENTITY
    // A TV asks for no passkey as it pairs with its remote.
    if (remote_identity_of(active_slot_) != nullptr) {
        has_passkey = secure_connections = false;
        passkey = 0;
        return false;
    }
#endif
    // Fall back to global config
    has_passkey = has_passkey_;
    passkey = passkey_;
    secure_connections = passkey_secure_connections_;
    return has_passkey_;
}

void EspidfBleKeyboard::update_rssi(int8_t rssi) {
    // Kept as well as published: the @rssi panel value needs a number even when
    // no rssi sensor is declared, and there is nowhere else it survives.
    last_rssi_ = rssi;
    has_rssi_ = true;
    pending_lcd_publish_.store(true);
    if (rssi_sensor_ != nullptr) {
        rssi_sensor_->publish_state(static_cast<float>(rssi));
    }
    for (auto &cb : rssi_above_callbacks_) cb(rssi);
    for (auto &cb : rssi_below_callbacks_) cb(rssi);
}

// ── Component Setup ──────────────────────────────────────────────────────────
#if defined(USE_API) && defined(USE_API_CUSTOM_SERVICES)
void EspidfBleKeyboard::register_api_services_() {
    register_service(&EspidfBleKeyboard::on_api_run_action_, "run_action", {"action"});
    register_service(&EspidfBleKeyboard::on_api_run_macro_, "run_macro", {"index"});
    register_service(&EspidfBleKeyboard::on_api_run_macro_name_, "run_macro_name", {"name"});
    register_service(&EspidfBleKeyboard::on_api_send_string_, "send_string", {"keys"});
    register_service(&EspidfBleKeyboard::on_api_send_key_, "send_key", {"modifier", "keycode"});
    register_service(&EspidfBleKeyboard::on_api_send_consumer_, "send_consumer", {"code"});
    register_service(&EspidfBleKeyboard::on_api_mouse_move_, "mouse_move", {"x", "y"});
    register_service(&EspidfBleKeyboard::on_api_mouse_scroll_, "mouse_scroll", {"amount"});
    register_service(&EspidfBleKeyboard::on_api_mouse_click_, "mouse_click", {"btn"});
    register_service(&EspidfBleKeyboard::on_api_mouse_hold_, "mouse_hold", {"btn"});
    register_service(&EspidfBleKeyboard::on_api_mouse_release_, "mouse_release");
    register_service(&EspidfBleKeyboard::on_api_mouse_abs_, "mouse_abs", {"x", "y"});
    register_service(&EspidfBleKeyboard::on_api_set_battery_level_, "set_battery_level", {"level"});
    register_service(&EspidfBleKeyboard::on_api_switch_host_, "switch_host", {"slot"});
    register_service(&EspidfBleKeyboard::on_api_forget_host_, "forget_host", {"slot"});
    ESP_LOGI(TAG, "Registered HA services (esphome.<node>_run_action, ...)");
}
#endif

void EspidfBleKeyboard::setup() {
    s_instance = this;
    // ESPHome runs setup() and every loop() on the same task.
    loop_task_ = xTaskGetCurrentTaskHandle();
    // Start-up reconnects the active host as a switch would, and a tap meanwhile
    // waits for that the same way (switch_has_room_).
    switch_started_ms_.store(millis() | 1);
    // Static storage, so it cannot fail; before Bluedroid can call back.
    s_bond_list_lock = xSemaphoreCreateMutexStatic(&s_bond_list_lock_buf);
    type_mutex_ = xSemaphoreCreateMutex();
    timer_mutex_ = xSemaphoreCreateMutex();
    stop_mutex_ = xSemaphoreCreateMutex();
    skb_mutex_ = xSemaphoreCreateMutex();
#ifdef USE_BLE_KB_PRESENCE
    s_scan_lock = xSemaphoreCreateMutex();  // before anything can advertise
#endif
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }

    // This component drives Bluedroid directly rather than going through ESPHome's
    // esp32_ble, so it needs the stack to itself. Anything else that brings it up —
    // esp32_ble, esp32_ble_tracker, bluetooth_proxy — sets up at priority BLUETOOTH,
    // well ahead of this component's -200, and gets there first.
    //
    // Caught here because the failure downstream is silent, which is worse than
    // loud. The four calls below each return a status that used to be discarded, so
    // they would all fail unnoticed; then the GAP callback registered further down
    // would succeed and *replace* the other component's, Bluedroid having room for
    // one. The result was a device that compiled, booted, logged nothing wrong, ran
    // the keyboard, and quietly starved the other component of every BLE event it
    // was waiting on. Refuse the configuration instead, and name the way out.
    if (esp_bt_controller_get_status() != ESP_BT_CONTROLLER_STATUS_IDLE ||
        esp_bluedroid_get_status() != ESP_BLUEDROID_STATUS_UNINITIALIZED) {
        ESP_LOGE(TAG, "Bluetooth already started by another component (esp32_ble, esp32_ble_tracker or bluetooth_proxy)");
        ESP_LOGE(TAG, "This component can't share the BLE stack: move that one to another ESP32");
        mark_failed();
        return;
    }

#ifdef USE_BLE_KB_RELEASE_CLASSIC_BT
#ifdef CONFIG_IDF_TARGET_ESP32
    // The original ESP32's controller keeps internal memory for Classic Bluetooth
    // (15,448 bytes in an LE-only build), which this keyboard never uses. ESP-IDF
    // hands it to the heap only before the controller starts. It is the kind of
    // memory the keyboard runs out of: idle it has 18-25 KB, and a host switch
    // takes about 15 for a second (2026-12-17). release_classic_bt_memory: false
    // keeps it.
    {
        const size_t before = heap_caps_get_free_size(MALLOC_CAP_8BIT);
        const esp_err_t rel = esp_bt_controller_mem_release(ESP_BT_MODE_CLASSIC_BT);
        classic_bt_freed_ =
            rel == ESP_OK ? (int32_t) heap_caps_get_free_size(MALLOC_CAP_8BIT) - (int32_t) before : -1;
        if (rel == ESP_OK)
            ESP_LOGI(TAG, "Classic Bluetooth memory given to the heap: %ld B", (long) classic_bt_freed_);
        else
            ESP_LOGW(TAG, "Classic Bluetooth memory kept: %s", esp_err_to_name(rel));
    }
#endif
#endif
#ifdef USE_BLE_KB_WAKE
    wake_setup_();
#endif
    esp_bt_controller_config_t bt_cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    esp_err_t bt_ret = esp_bt_controller_init(&bt_cfg);
    if (bt_ret == ESP_OK) bt_ret = esp_bt_controller_enable(ESP_BT_MODE_BLE);
    if (bt_ret == ESP_OK) bt_ret = esp_bluedroid_init();
    if (bt_ret == ESP_OK) bt_ret = esp_bluedroid_enable();
    if (bt_ret != ESP_OK) {
        ESP_LOGE(TAG, "BLE stack failed to start: %s", esp_err_to_name(bt_ret));
        mark_failed();
        return;
    }

    // Before anything that can remove a bond, so the wipe below can be recorded.
    bond_log_init_();
    maybe_reset_bonds_after_security_config_change();
    load_host_slots_();
    bond_census_();  // needs the slots loaded to know what should be bonded
    yaml_goto_scale_x_ = goto_scale_x_;  // snapshot YAML defaults (for Reset) before NVS override
    yaml_goto_scale_y_ = goto_scale_y_;
    load_goto_scale_for_host(active_slot_);  // per-host calibration override (if saved)
    load_macros_();
    load_overrides_();  // all slots, so the web UI can edit an inactive slot
    load_hidden_();
    load_repeat_();
    load_hold_();
    load_broadcast_();
    for (uint8_t s = 0; s < MAX_HOST_SLOTS; s++) {
        if (host_slot_configs_[s].appearance != APPEARANCE_KEYBOARD)
            ESP_LOGI(TAG, "Slot %u appearance 0x%04X, not a keyboard", s,
                     host_slot_configs_[s].appearance);
    }
#ifdef USE_BLE_KB_PRESENCE
    load_presence_by_();
#endif
    load_remote_style_();
    load_on_connect_();
    load_typing_();
    apply_typing_(active_slot_);
    load_templates_();
    load_icon_names_();
#ifdef USE_BLE_KB_IR
    load_ir_names_();
#endif
    // Publish after loading, not just when the sensors are attached: the
    // set_*_sensor() calls run at registration, which is before this setup()
    // reads NVS, so their initial publish always described an empty list. Until
    // the first host switch the cards were told this host hides/holds/repeats
    // nothing, whatever Host Actions actually said.
    publish_hidden_();
    publish_repeat_();
    publish_hold_();
    publish_remote_style_();
    // Each host's layout, and the one the boot host gets.
    load_layout_();
    apply_layout_(active_slot_);
    generate_slot_addrs_();
#ifdef USE_BLE_KB_HOST_EVENTS
    reported_slot_ = active_slot_;   // the boot host is no switch
#endif
    if (active_host_sensor_ != nullptr)
        active_host_sensor_->publish_state(active_slot_);
    publish_hidden_();
    publish_remote_style_();
#ifdef USE_BLE_KB_KEY_NAMES
    publish_key_names_();
#endif

    // If active slot has a bonded host, use directed advertising on startup
    // Skip directed for RPA addresses (Android rotates these)
    if (hosts_[active_slot_].occupied && slot_broadcasts(active_slot_)) {
        uint8_t addr_top = hosts_[active_slot_].addr[0] >> 6;
        if (addr_top == 0x01) {
            ESP_LOGI(TAG, "Startup: slot %u (RPA), undirected advertising", active_slot_);
        } else {
            s_directed_adv_pending = true;
            memcpy(s_directed_addr, hosts_[active_slot_].addr, sizeof(esp_bd_addr_t));
            s_directed_addr_type = hosts_[active_slot_].addr_type;
            ESP_LOGI(TAG, "Startup: will direct-advertise to host slot %u", active_slot_);
        }
    }

    bool startup_has_pk; uint32_t startup_pk; bool startup_sc;
    get_active_slot_passkey(startup_has_pk, startup_pk, startup_sc);
    apply_security_params(startup_has_pk);

    esp_ble_gap_register_callback(gap_event_handler);
    esp_ble_gatts_register_callback(gatts_event_handler);
    esp_ble_gatts_app_register(GATTS_APP_ID);

    set_connected(false, 0);
    set_paired(false);

#if defined(USE_API) && defined(USE_API_CUSTOM_SERVICES)
    if (api_services_enabled_) register_api_services_();
#else
    if (api_services_enabled_)
        ESP_LOGW(TAG, "api_services: true needs api:; no HA services registered");
#endif

#ifdef USE_BLE_KEYBOARD_WEB_CONTROL
    if (web_control_enabled_ && web_server_base_ != nullptr) {
      web_control_ = new BleKeyboardWebControl(web_server_base_, this);
      web_control_->setup();
    }
#endif
#ifdef USE_BLE_KB_PC_HELPER
    pc_helper_setup_();
#endif
#ifdef USE_BLE_KB_USB
    usb_setup_();
#endif

    // The task that runs action strings handed over by the web server. Created
    // last so nothing it might touch is still uninitialised.
    action_queue_ = xQueueCreate(ACTION_QUEUE_DEPTH, sizeof(std::string *));
    if (action_queue_ == nullptr ||
        xTaskCreate(&EspidfBleKeyboard::action_task_entry_, "ble_kb_act", ACTION_TASK_STACK,
                    this, 2, &action_task_) != pdPASS) {
        // Not fatal: queue_action() falls back to running inline, which is what
        // it did before this task existed.
        ESP_LOGW(TAG, "No action task; web actions run on the web task");
        if (action_queue_ != nullptr) { vQueueDelete(action_queue_); action_queue_ = nullptr; }
    }
}

void EspidfBleKeyboard::update_led_state_(uint8_t led_byte) {
    if (num_lock_binary_sensor_ != nullptr)
        num_lock_binary_sensor_->publish_state(led_byte & 0x01);
    if (caps_lock_binary_sensor_ != nullptr)
        caps_lock_binary_sensor_->publish_state(led_byte & 0x02);
    if (scroll_lock_binary_sensor_ != nullptr)
        scroll_lock_binary_sensor_->publish_state(led_byte & 0x04);
}

// ── Battery Service ─────────────────────────────────────────────────────────
// The attribute is the value a host reads; the notification is what makes a
// host that subscribed update without re-reading. Both are kept in step here so
// no caller has to remember the pair.

uint8_t EspidfBleKeyboard::battery_level() const { return battery_level_val; }

void EspidfBleKeyboard::set_battery_level(uint8_t percent) {
    if (percent > 100) percent = 100;
    // A battery sensor publishes on its own interval whether or not the reading
    // moved, and every notification is a BLE transmission — so only a genuine
    // change is worth one.
    if (percent == battery_level_val) return;
    battery_level_val = percent;
    ESP_LOGD(TAG, "Battery level %u%%", (unsigned) battery_level_val);
    if (bas_handle_table[BAS_IDX_BAT_VAL] != 0)
        esp_ble_gatts_set_attr_value(bas_handle_table[BAS_IDX_BAT_VAL], 1, &battery_level_val);
    send_battery_notify_();
}

// Parameter deliberately not named `sensor`: that would shadow the namespace
// this class already uses for its own sensor members.
void EspidfBleKeyboard::set_battery_sensor(sensor::Sensor *battery) {
    if (battery == nullptr) return;
    battery->add_on_state_callback([this](float value) {
        // NAN means the sensor has no reading — reporting that as 0% would tell
        // the host the battery is flat.
        if (std::isnan(value)) return;
        if (value < 0.0f) value = 0.0f;
        if (value > 100.0f) value = 100.0f;
        this->set_battery_level(static_cast<uint8_t>(std::lroundf(value)));
    });
    // A sensor with a value already (a restored state, or one that published
    // during setup) would otherwise not reach us until its next update.
    if (battery->has_state() && !std::isnan(battery->state)) {
        float v = battery->state;
        if (v < 0.0f) v = 0.0f;
        if (v > 100.0f) v = 100.0f;
        set_battery_level(static_cast<uint8_t>(std::lroundf(v)));
    }
}

// Notify only an actual subscriber. An unsubscribed host reads the attribute
// instead, which set_battery_level has already updated.
void EspidfBleKeyboard::send_battery_notify_() {
    if (!is_connected_ || (battery_ccc_val & 0x0001) == 0) return;
    if (bas_handle_table[BAS_IDX_BAT_VAL] == 0) return;
    esp_ble_gatts_send_indicate(s_gatts_if, conn_id_, bas_handle_table[BAS_IDX_BAT_VAL],
                                1, &battery_level_val, false);
}

#ifdef USE_BLE_KB_PRESENCE
// The presence test's half of loop(): match what the last scan heard to slots,
// then end the scan that is running or start the next one. How this keeps out of
// the advertising code's way is with the statics at the top of this file.
void EspidfBleKeyboard::presence_loop_() {
    if (s_scan_lock == nullptr || s_services_started < 3) return;
    const uint32_t now = millis();

    // Gone, for the binary sensors: unheard for longer than each one allows.
    for (auto &b : presence_binaries_)
        if (b.sensor->state && now - presence_last_ms_[b.slot] >= b.timeout_ms) b.sensor->publish_state(false);
    // A signal strength goes unknown once the host has been gone a minute, the
    // same as the connected host's RSSI sensor does when its link drops — a
    // reading that old says nothing about where the phone is now.
    for (auto &r : presence_rssis_)
        if (r.second->has_state() && !std::isnan(r.second->state) &&
            now - presence_last_ms_[r.first] >= PRESENCE_GONE_MS)
            r.second->publish_state(NAN);

    uint8_t tail = s_seen_tail.load(std::memory_order_relaxed);
    const uint8_t head = s_seen_head.load(std::memory_order_acquire);
    while (tail != head) {
        presence_heard_(s_seen_ring[tail].bda, s_seen_ring[tail].rssi, now);
        tail = (uint8_t) ((tail + 1) % SEEN_RING);
    }
    s_seen_tail.store(tail, std::memory_order_release);
#ifdef USE_BLE_KB_WAKE
    if (wake_now_.load() != 0) return;  // a wake packet or the listener has the radio
#endif

    // Tries, never waits, on the lock throughout: this runs on every loop pass,
    // and whoever holds it is the advertising code, which stops any scan itself.
    if (s_scan_start_failed.load()) {
        if (xSemaphoreTake(s_scan_lock, 0) != pdTRUE) return;
        s_scan_start_failed = false;
        // The stack may still count a scan as running, which would refuse every
        // start after this one; a stop puts it back to idle.
        s_scan_on = false;
        esp_ble_gap_stop_scanning();
        xSemaphoreGive(s_scan_lock);
        s_scan_stopped_ms = now;
        presence_pause_ms_ = SCAN_RETRY_MS;
        ESP_LOGW(TAG, "Presence: a scan failed to start — next try in %us", (unsigned) (SCAN_RETRY_MS / 1000));
        return;
    }

    if (s_scan_on.load()) {
        if (now - s_scan_started_ms < SCAN_ON_MS) return;
        if (xSemaphoreTake(s_scan_lock, 0) != pdTRUE) return;
        if (s_scan_on.exchange(false)) esp_ble_gap_stop_scanning();
        xSemaphoreGive(s_scan_lock);
        s_scan_stopped_ms = now;
        presence_pause_ms_ = SCAN_OFF_MS;
        if (const uint32_t dropped = s_seen_dropped.exchange(0))
            ESP_LOGW(TAG, "Presence: %u scan report(s) dropped, queue full",
                     (unsigned) dropped);
        // Gone is only worth saying once a host has stayed unheard a while.
        for (uint8_t i = 0; i < host_slots_; i++) {
            if (presence_last_ms_[i] == 0 || ((presence_gone_logged_ >> i) & 1)) continue;
            if (now - presence_last_ms_[i] < PRESENCE_GONE_MS) continue;
            presence_gone_logged_ |= (uint16_t) (1u << i);
            ESP_LOGI(TAG, "Presence: %s (slot %u) not heard for %us", host_label(i).c_str(), i,
                     (unsigned) (PRESENCE_GONE_MS / 1000));
        }
        return;
    }

    if (now - s_scan_stopped_ms < presence_pause_ms_) return;
    if (s_directed_adv_active.load() || now - s_adv_attempt_ms.load() < SCAN_ADV_QUIET_MS) return;
    presence_refresh_();  // outside the lock: it reads the whole bond list
    if (xSemaphoreTake(s_scan_lock, 0) != pdTRUE) return;
    // Asked again under the lock. An advertising cycle that began since the test
    // above has already stopped any scan and queued its address change — a start
    // queued now would land after that, which is safe, but the cycle's host is
    // the one that should have the radio's attention.
    if (!s_directed_adv_active.load() && millis() - s_adv_attempt_ms.load() >= SCAN_ADV_QUIET_MS) {
        esp_ble_scan_params_t params = {};
        params.scan_type = BLE_SCAN_TYPE_PASSIVE;
        // The stack keeps one own-address type for everything, and pairing reads
        // it to choose which address to give a host as this keyboard's — so it
        // has to stay what the advertising uses. Until advertising has set a
        // random address there is none to name, and nothing can be pairing.
        params.own_addr_type = s_rand_addr_set.load() ? BLE_ADDR_TYPE_RANDOM : BLE_ADDR_TYPE_PUBLIC;
        params.scan_filter_policy = BLE_SCAN_FILTER_ALLOW_ALL;
        params.scan_interval = SCAN_INTERVAL;
        params.scan_window = SCAN_WINDOW;
        params.scan_duplicate = BLE_SCAN_DUPLICATE_ENABLE;
        // Every time rather than once: other paths through the stack reset its
        // copy to an active scan, which would transmit.
        esp_ble_gap_set_scan_params(&params);
        esp_ble_gap_start_scanning(0);  // 0 = until stopped; loop() stops it
        s_scan_on = true;
        s_scan_started_ms = now;
    }
    xSemaphoreGive(s_scan_lock);
}

// Which address each slot's bond is filed under, and which bonds hold an IRK —
// read once per scan, so a host paired or forgotten since the last one is
// matched, or not, from this one on. The IRK itself is never copied out.
void EspidfBleKeyboard::presence_refresh_() {
    uint16_t bond_mask = 0, irk_mask = 0;
    with_bond_list([&](const esp_ble_bond_dev_t *list, int count) {
        for (int b = 0; b < count; b++) {
            const auto &dev = list[b];
            const bool has_id = (dev.bond_key.key_mask & ESP_BLE_ID_KEY_MASK) != 0;
            // Either way round, as peer_id_keys_() matches.
            auto filed = [&](const esp_bd_addr_t a) {
                return memcmp(dev.bd_addr, a, sizeof(esp_bd_addr_t)) == 0 ||
                       (has_id && memcmp(dev.bond_key.pid_key.static_addr, a, sizeof(esp_bd_addr_t)) == 0);
            };
            bool irk = false;
            for (int k = 0; has_id && k < 16 && !irk; k++) irk = dev.bond_key.pid_key.irk[k] != 0;
            for (uint8_t i = 0; i < host_slots_; i++) {
                const HostSlot &h = hosts_[i];
                if (!h.occupied || !(filed(h.addr) || (h.has_identity && filed(h.identity)))) continue;
                memcpy(presence_bond_addr_[i], dev.bd_addr, sizeof(esp_bd_addr_t));
                bond_mask |= (uint16_t) (1u << i);
                if (irk) irk_mask |= (uint16_t) (1u << i);
            }
        }
    });
    // Which hosts a scan can recognise, and how, said at the start and whenever
    // the hosts or the IRK / MAC setting change. A host whose bond holds an IRK
    // can only be recognised by it; one without, only by its MAC.
    const uint8_t by = presence_by_.load();
    const bool changed = !presence_listed_ || bond_mask != presence_bond_mask_ ||
                         irk_mask != presence_irk_mask_ || by != presence_by_logged_;
    presence_bond_mask_ = bond_mask;
    presence_irk_mask_ = irk_mask;
    if (changed) {
        presence_listed_ = true;
        presence_by_logged_ = by;
        uint16_t occupied = 0;
        for (uint8_t i = 0; i < host_slots_; i++)
            if (hosts_[i].occupied) occupied |= (uint16_t) (1u << i);
        const uint16_t by_irk = (by & PRESENCE_BY_IRK) ? (uint16_t) (occupied & irk_mask) : 0;
        const uint16_t by_mac = (by & PRESENCE_BY_MAC) ? (uint16_t) (occupied & ~irk_mask) : 0;
        const uint16_t unheard = (uint16_t) (occupied & ~by_irk & ~by_mac);
        auto list = [this](uint16_t m, char *out, size_t size) {
            size_t len = 0;
            out[0] = '\0';
            for (uint8_t i = 0; i < host_slots_ && len < size; i++)
                if ((m >> i) & 1) len += snprintf(out + len, size - len, "%s%u", len ? "," : "", i);
            if (len == 0) snprintf(out, size, "none");
        };
        char irk_s[3 * MAX_HOST_SLOTS + 5], mac_s[3 * MAX_HOST_SLOTS + 5], deaf_s[3 * MAX_HOST_SLOTS + 5];
        list(by_irk, irk_s, sizeof(irk_s));
        list(by_mac, mac_s, sizeof(mac_s));
        list(unheard, deaf_s, sizeof(deaf_s));
        ESP_LOGI(TAG, "Presence: by IRK slot(s) %s, by MAC slot(s) %s%s%s", irk_s, mac_s,
                 unheard ? "; can't recognise slot(s) " : "", unheard ? deaf_s : "");
    }
}

// Which host a heard address belongs to, and how it was told:
//  - by IRK: the host's bond holds one, and the report carries the address the
//    stack substitutes once that IRK has resolved a rotating address to the bond;
//  - by MAC: the host's bond holds none, and the report carries its fixed address
//    — the one on its button, or the one its bond is filed under.
// A host with an IRK is never matched by MAC: the stack files its fixed-address
// adverts under the same bond address as its resolved ones, so the two look the
// same, and that address counts as IRK. The page's IRK and MAC tick boxes choose
// which of the two count; an address matched the other way is still this host's,
// so no other slot is tried.
void EspidfBleKeyboard::presence_heard_(const uint8_t *bda, int8_t rssi, uint32_t now) {
    const uint8_t by = presence_by_.load();
    for (uint8_t i = 0; i < host_slots_; i++) {
        const HostSlot &h = hosts_[i];
        if (!h.occupied) continue;
        const bool bonded = (presence_bond_mask_ >> i) & 1;
        const bool has_irk = bonded && ((presence_irk_mask_ >> i) & 1);
        const bool at_bond = bonded && memcmp(presence_bond_addr_[i], bda, sizeof(esp_bd_addr_t)) == 0;
        const bool via_irk = has_irk && at_bond;
        const bool via_mac = !has_irk && (at_bond || memcmp(h.addr, bda, sizeof(esp_bd_addr_t)) == 0 ||
                                          (h.has_identity && memcmp(h.identity, bda, sizeof(esp_bd_addr_t)) == 0));
        if (!via_irk && !via_mac) continue;
        if (!(via_irk ? (by & PRESENCE_BY_IRK) : (by & PRESENCE_BY_MAC))) return;
        const char *how = via_irk ? "IRK" : "MAC";
        const uint32_t n = presence_seen_[i].fetch_add(1, std::memory_order_relaxed) + 1;
        // Arriving is worth a line; every later scan only at debug, so a phone on
        // the desk adds one line in twelve seconds rather than filling the log.
        // Braced: below DEBUG, ESP_LOGD is nothing and the else would be empty.
        if (presence_last_ms_[i] == 0 || ((presence_gone_logged_ >> i) & 1)) {
            ESP_LOGI(TAG, "Presence: heard %s (slot %u) by its %s, %d dBm", host_label(i).c_str(), i, how, rssi);
        } else {
            ESP_LOGD(TAG, "Presence: %s (slot %u) again by %s, #%u, %d dBm", host_label(i).c_str(), i,
                     how, (unsigned) n, rssi);
        }
        presence_last_ms_[i] = now;
        presence_gone_logged_ &= (uint16_t) ~(1u << i);
        for (auto &c : presence_counts_)
            if (c.first == i) c.second->publish_state((float) n);
        for (auto &r : presence_rssis_)
            if (r.first == i) r.second->publish_state((float) rssi);
        for (auto &b : presence_binaries_)
            if (b.slot == i && !b.sensor->state) b.sensor->publish_state(true);
        return;  // one slot per address
    }
}

void EspidfBleKeyboard::load_presence_by_() {
    nvs_handle_t handle;
    if (nvs_open("espidf_ble_kb", NVS_READONLY, &handle) != ESP_OK) return;
    uint8_t by = 0;
    if (nvs_get_u8(handle, "pres_by", &by) == ESP_OK) presence_by_ = by & (PRESENCE_BY_IRK | PRESENCE_BY_MAC);
    nvs_close(handle);
}

bool EspidfBleKeyboard::set_presence_by(uint8_t by) {
    by &= PRESENCE_BY_IRK | PRESENCE_BY_MAC;
    if (presence_by_.load() == by) return true;
    nvs_handle_t handle;
    esp_err_t err = nvs_open("espidf_ble_kb", NVS_READWRITE, &handle);
    if (err == ESP_OK) err = close_storage(handle, nvs_set_u8(handle, "pres_by", by));
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Presence: what recognises a host was not saved: %s", esp_err_to_name(err));
        return false;
    }
    presence_by_.store(by);
    static const char *const names[] = {"nothing", "IRK", "MAC", "IRK and MAC"};
    ESP_LOGI(TAG, "Presence: recognising hosts by %s", names[by]);
    return true;
}

void EspidfBleKeyboard::add_presence_binary_sensor(uint8_t slot, binary_sensor::BinarySensor *s, uint32_t timeout_ms) {
    if (s == nullptr || slot >= MAX_HOST_SLOTS) return;
    presence_binaries_.push_back({slot, s, timeout_ms});
    // Off rather than unknown: an if: on a source with no state does nothing at
    // all, and "not heard since boot" is a real answer.
    s->publish_state(false);
}

void EspidfBleKeyboard::add_presence_count_sensor(uint8_t slot, sensor::Sensor *s) {
    if (s == nullptr || slot >= MAX_HOST_SLOTS) return;
    presence_counts_.emplace_back(slot, s);
    s->publish_state(0);
}

// Left without a state until the first sighting: there is no reading to give.
void EspidfBleKeyboard::add_presence_rssi_sensor(uint8_t slot, sensor::Sensor *s) {
    if (s == nullptr || slot >= MAX_HOST_SLOTS) return;
    presence_rssis_.emplace_back(slot, s);
}
#endif

#ifdef USE_BLE_KB_WAKE
// Wake packets and the listener (wake_packets.cpp), the parts that need the
// advertising state at the top of this file.
void EspidfBleKeyboard::wake_poll_() {
    // Asked for before Bluetooth is up: sent once it is.
    if (s_services_started < 3) return;
    // Set up again once whatever got in the way is over (AdvSetup).
    uint32_t again = s_adv_again_ms.load();
    if (again != 0 && (int32_t) (millis() - again) > 50 && s_adv_again_ms.compare_exchange_strong(again, 0)) {
        ESP_LOGD(TAG, "ADV: set-ups got in each other's way; doing it again");
        // A call to one host that this cuts short is made again as well.
        if (s_directed_adv_active && !is_connected_) s_directed_adv_pending = true;
        wake_apply_();
    }
    // Quiet on purpose while it listens, so not for loop() to restart.
    if (wake_loop_()) s_adv_attempt_ms = millis();
    // As loop() does next, for a chain that holds the loop up while it waits for the
    // host: a call to that host alone is soon over, and nobody is called after it.
    if (!is_connected_ && s_directed_adv_active && millis() - s_directed_adv_start_ms > 2000) {
        s_directed_adv_active = false;
        ESP_LOGW(TAG, "ADV: Directed timed out; going undirected");
        esp_ble_gap_stop_advertising();
        do_start_advertising();
    }
}

// Whether the active slot's host is connected. One that gets in at the very moment of a
// switch to another slot keeps the link, and that slot's own is still to be called.
bool EspidfBleKeyboard::wake_host_in_() const {
    if (!is_connected_) return false;
    const int8_t slot = find_slot_for_peer(peer_addr_);
    return slot < 0 || slot == (int8_t) active_slot_;
}

// Has the radio follow a change of wake_now_.
void EspidfBleKeyboard::wake_apply_() {
    s_wake_changes.fetch_add(1);
#ifdef USE_BLE_KB_PRESENCE
    s_scan_stopped_ms = millis();
#endif
    esp_ble_gap_stop_advertising();
    if (!wake_host_in_() || wake_now_.load() != 0) {
        do_start_advertising();
        return;
    }
    // Over with its host connected, so there is no advertising to go back to, which is
    // what gives the stack its address again. A host that pairs is told that address,
    // and its type, as this keyboard's. Setting the scan parameters sets the type and
    // sends nothing.
    wake_address(slot_addrs_[active_slot_]);
    esp_ble_scan_params_t params = {};
    params.scan_type = BLE_SCAN_TYPE_PASSIVE;
    params.own_addr_type = BLE_ADDR_TYPE_RANDOM;
    params.scan_filter_policy = BLE_SCAN_FILTER_ALLOW_ALL;
    params.scan_interval = 0xA0;
    params.scan_window = 0x50;
    params.scan_duplicate = BLE_SCAN_DUPLICATE_ENABLE;
    esp_ble_gap_set_scan_params(&params);
}

#endif
#ifdef USE_BLE_KB_REMOTE_LEARN
// Nobody can type a passkey into a remote. So it is paired with as a host with none is,
// and the active slot's passkey comes back afterwards.
void EspidfBleKeyboard::learn_security_(bool learning) {
    bool has_passkey, secure_connections;
    uint32_t passkey;
    get_active_slot_passkey(has_passkey, passkey, secure_connections);
    if (has_passkey) apply_security_params(!learning);
}

#endif
void EspidfBleKeyboard::loop() {
    if (pending_paired_update_.exchange(false)) {
        set_paired(pending_paired_state_.load());
    }
    if (pending_led_update_.exchange(false)) {
        update_led_state_(pending_led_value_.load());
    }
    if (pending_battery_notify_.exchange(false)) {
        send_battery_notify_();
    }
    // A host switch left waiting (switch_has_room_): made once the last one has
    // finished and there is memory for it, or once it has waited SWITCH_WAIT_MS.
    if (pending_switch_.load() >= 0 && (switch_room_() || millis() - pending_switch_ms_.load() >= SWITCH_WAIT_MS)) {
        const int8_t want = pending_switch_.exchange(-1);
        if (want >= 0) {
            ESP_LOGI(TAG, "Switching to slot %d after waiting %u ms (%u B free)", (int) want,
                     (unsigned) (millis() - pending_switch_ms_.load()),
                     (unsigned) heap_caps_get_free_size(MALLOC_CAP_8BIT));
            switch_now_ = true;
            switch_host((uint8_t) want);
            switch_now_ = false;
        }
    }
    // Asked for from the web task and the action task; see request_publish_().
    if (const uint8_t pub = pending_publish_.exchange(0)) {
        if ((pub & PUB_ACTIVE_HOST) && active_host_sensor_ != nullptr)
            active_host_sensor_->publish_state(active_slot_);
#ifdef USE_BLE_KB_HOST_EVENTS
        if (pub & PUB_ACTIVE_HOST) host_events_loop_(true);
#endif
        if (pub & PUB_HIDDEN) publish_hidden_();
        if (pub & PUB_HOLD) publish_hold_();
        if (pub & PUB_REPEAT) publish_repeat_();
        if (pub & PUB_STYLE) publish_remote_style_();
#ifdef USE_BLE_KB_KEY_NAMES
        if (pub & (PUB_STYLE | PUB_KEY_NAMES)) publish_key_names_();
#endif
    }
    // LCD values, coalesced. Several sources can move within the same second and
    // each publish is an API state update; nothing here is urgent — the web
    // page's own poll is 3 s — so once a second is as often as it can matter.
    if (pending_lcd_publish_.load()) {
        uint32_t now = millis();
        if (now - lcd_last_publish_ms_ >= 1000) {
            lcd_last_publish_ms_ = now;
            pending_lcd_publish_.store(false);
            rebuild_lcd_status_();
            publish_lcd_();   // no-ops without the sensor
            // What that pass actually cost this task. The main task gets 3584
            // bytes — less than the web task — and a stack overflow here is what
            // sent the device into a boot loop, so the figure is worth having
            // rather than guessing at. Logged once per boot at its lowest, and
            // loudly if it is getting close.
            {
                UBaseType_t left = uxTaskGetStackHighWaterMark(nullptr);
                if (left < lcd_stack_low_ || lcd_stack_low_ == 0) {
                    lcd_stack_low_ = left;
                    // Only when it is getting close. A healthy device says
                    // nothing; measured here it sits around 5.6 KB free.
                    if (left < 768)
                        ESP_LOGW(TAG, "Main stack %u B left after LCD rebuild; raise CONFIG_ESP_MAIN_TASK_STACK_SIZE", (unsigned) left);
                }
            }
        }
    }
    if (pending_rssi_nan_.exchange(false)) {
        if (rssi_sensor_ != nullptr) rssi_sensor_->publish_state(NAN);
    }
    if (pending_rssi_update_.exchange(false)) {
        update_rssi(pending_rssi_value_.load());
    }
    // Must run before the publish below — it withdraws the queued update so a
    // refused device is never announced as the connected host.
    if (pending_host_reject_.exchange(false)) {
        reject_host_();
    }
    if (pending_host_mac_update_.exchange(false)) {
        // Record before publishing, and outside publish_host_mac_ itself, so the
        // slot still learns its host's identity on a device with no MAC sensor.
        remember_host_identity_();
        publish_host_mac_();
    }
    // Bond-loss records handed over by the BLE callbacks; each one commits to NVS,
    // which is why it happens here rather than on Bluedroid's task.
    if (pending_bond_log_count_.load() > 0) {
        uint8_t n = pending_bond_log_count_.exchange(0);
        if (n > PENDING_BOND_LOG) n = PENDING_BOND_LOG;
        for (uint8_t i = 0; i < n; i++)
            bond_log_record(pending_bond_log_[i].cause, pending_bond_log_[i].reason,
                            pending_bond_log_[i].slot, pending_bond_log_[i].addr);
    }
#ifdef USE_BLE_KB_HOST_EVENTS
    // Ahead of the check below, so a disconnect is announced before the next connect.
    host_events_loop_(false);
#endif
    check_on_connect_();
#ifdef USE_BLE_KB_IR
    ir_loop_();  // a learn nothing answered in time
#endif
#ifdef USE_BLE_KB_PC_HELPER
    pc_helper_poll_();
#ifdef USE_BLE_KB_PC_SENSORS
    pc_helper_sensors_();
#endif
#endif
#ifdef USE_BLE_KB_USB
    usb_loop_();  // the PC on the USB port: plugged in, asleep, or gone
#endif
#ifdef USE_BLE_KB_WAKE
    wake_poll_();
#endif

    if (is_connected_) {
        s_directed_adv_active = false;
    } else if (s_directed_adv_active) {
        if (millis() - s_directed_adv_start_ms > 2000) {
            s_directed_adv_active = false;
            ESP_LOGW(TAG, "ADV: Directed timed out; going undirected");
            esp_ble_gap_stop_advertising();
            do_start_advertising();
        }
    } else if (s_services_started >= 3 && !s_adv_running.load() && slot_broadcasts(active_slot_) &&
               millis() - s_adv_attempt_ms.load() > ADV_RETRY_MS) {
        // Meant to be connectable and not advertising: the start failed, or the
        // completion event that would have started it never arrived. Nothing
        // else tries again, and a silent keyboard looks exactly like a host that
        // has not come back — so it is said out loud and tried again.
        ESP_LOGW(TAG, "ADV: idle %ums after last attempt; restarting",
                 (unsigned) (millis() - s_adv_attempt_ms.load()));
        esp_ble_gap_stop_advertising();
        do_start_advertising();
    }

    // Stuck-key guard: a hold whose release never arrived (browser closed
    // mid-press, a lost on_release) would otherwise stay down indefinitely.
    // Off by default — a push-to-talk key has no natural maximum.
    if (max_key_hold_ms_ > 0 && has_held() && millis() - hold_start_ms_ > max_key_hold_ms_) {
        ESP_LOGW(TAG, "Key held past max_key_hold_ms (%ums); released",
                 (unsigned) max_key_hold_ms_);
        release_held();
    }

#ifdef USE_BLE_KB_PRESENCE
    presence_loop_();
#endif

    // Before the return below: a timer fires whether or not a host is connected.
    timers_loop_();
    // A screen keyboard whose host has gone, or that nobody has used for a while.
    if (skb_slot_.load() >= 0) skb_live_();

    if (!is_connected_) return;

    // RSSI polling: read signal strength of connected host on configured interval.
    const uint32_t now = millis();
#ifdef USE_BLE_KB_USB
    if (!usb_linked_.load())  // a cable has no signal strength
#endif
    if (rssi_sensor_ != nullptr && !rssi_pending_) {
        if (now - rssi_last_poll_ms_ >= rssi_update_interval_ms_) {
            rssi_last_poll_ms_ = now;
            rssi_pending_ = true;
            esp_ble_gap_read_rssi(peer_addr_);
        }
    }

    // Motion merged while the link was behind goes out once it has room.
    if (pend_dx_.load() != 0 || pend_dy_.load() != 0 || pend_wheel_.load() != 0) flush_mouse_();

    // Non-blocking string typing: one keystroke step per loop() call, paced by timer.
    type_step_();
}

// One step of the typing queue: the current keystroke's key down, or its key up.
// Everything happens under the lock, sends included, so dropping the queue from
// another task (drop_typing_) always finds a key either down or not — never one
// on its way down, whose key up nothing would then send.
void EspidfBleKeyboard::type_step_() {
    if (type_mutex_ == nullptr) return;
    const uint32_t now = millis();
    // A try, not a wait: this runs on every loop pass.
    if (xSemaphoreTake(type_mutex_, 0) != pdTRUE) return;
    // The active host's pace, which a host switch can change between two steps.
    const uint32_t key_delay = cur_key_delay_.load();
    // How far ahead the next step is scheduled. Never more than half a key delay
    // or the 30 ms after a lift, so anything larger is a time already past — a
    // comparison that keeps working when millis() wraps, which `now < next` did
    // not: a step booked just before the wrap stalled typing for 49 days.
    const uint32_t ahead = type_next_ms_ - now;
    const bool due = ahead == 0 || ahead > key_delay / 2 + 30;
    if (due && !type_queue_.empty()) {
        const uint32_t half_delay = key_delay / 2;
        // Paced from when the step was due rather than from this pass, which is up
        // to a loop interval late: the speed set is then kept on average, where it
        // used to round up to whole loop passes. A step that fell well behind — it
        // waited for the link — starts the pace afresh rather than catching up.
        const uint32_t next = now - type_next_ms_ > half_delay ? now + half_delay : type_next_ms_ + half_delay;
        const TypedStroke &stroke = type_queue_.front();
        if (type_key_up_pending_) {
            // Send key-up. Anything being held stays down (send_kb_report_), so
            // typing while push-to-talk is held doesn't cut the held key, and an
            // Alt code's digits leave Alt down between them.
            // Retried next loop() if the BLE stack queue is full.
            const uint8_t keep = (stroke.flags & STROKE_KEEP_MOD) ? stroke.modifier : 0;
            if (send_kb_report_(keep, 0) == ESP_OK) {
                type_mod_held_ = keep;
                type_key_up_pending_ = false;
                // Each block goes back to the heap as soon as it has been typed.
                type_queue_.pop_front();
                type_next_ms_ = next;
                // Sent once more when the text is done — see below.
                release_after_ = true;
                release_at_ms_ = now + 100;
            }
        } else if (!tx_clear_(now)) {
            // The link is still sending what went before: tried again next pass.
        } else if (stroke.flags & (STROKE_NUM_ON | STROKE_NUM_BACK)) {
            num_lock_step_(now, next);
        } else {
            // Send key-down for the current keystroke. Layout resolution happened
            // at enqueue time (see send_string), so unmapped chars never reach here.
            // Caps Lock is read now rather than then: it is whatever the host says
            // at the moment the key goes out.
            if (send_kb_report_(caps_corrected_(stroke.modifier, stroke.flags & STROKE_LETTER), stroke.keycode) ==
                ESP_OK) {
                type_key_up_pending_ = true;
                type_next_ms_ = next;
            }
        }
    } else if (release_after_ && type_queue_.empty() && (int32_t) (now - release_at_ms_) >= 0) {
        // The last key-up once more, when the text is typed. A report the stack
        // accepted can still be lost before it reaches the air, and a lost key-up
        // with nothing typed after it leaves the host holding that key, repeating
        // it. A second one changes nothing on a host that had the first.
        if (send_kb_report_(type_mod_held_, 0) == ESP_OK) release_after_ = false;
    }
    if (type_queue_.empty()) {
        type_busy_.store(false);
        num_wait_ms_ = 0;
    }
    xSemaphoreGive(type_mutex_);
}

// A key goes down only when its key-up can follow it straight out: everything
// sent before it has left, bar one. The stack takes a report the moment it is
// sent and refuses one only once its own last queue is full, but every report
// waiting before that holds a 530-byte message on the heap whatever its 8 bytes.
// Typed faster than a host's Bluetooth takes them — a phone's, measured — they
// piled up until the heap ran out (free 1336 B, largest block 384); the stack then
// lost reports, a lost key-up left the host repeating that key, and only a
// restart brought the keyboard back. The stack counts what it is holding for this
// link; the most room it has reported is that room empty. A count slow to come
// back gets one report waiting at a time after half a second, one that never does
// gets a key every three seconds, and a stack that never counts is not waited on.
bool EspidfBleKeyboard::tx_clear_(uint32_t now) {
    const uint16_t room = tx_room_();
    const uint32_t waited = tx_wait_ms_ == 0 ? 0 : now - tx_wait_ms_;
    if (tx_room_max_ == 0 || (room >= 2 && room + 1 >= tx_room_max_) || (room >= 1 && waited > 500) ||
        waited > 3000) {
        if (tx_wait_logged_)
            ESP_LOGI(TAG, "Typing resumed after %u ms", (unsigned) waited);
        tx_wait_ms_ = 0;
        tx_wait_logged_ = false;
        return true;
    }
    if (tx_wait_ms_ == 0) tx_wait_ms_ = now;
    else if (waited > 2000 && !tx_wait_logged_) {
        ESP_LOGW(TAG, "Typing paused: host has room for %u of %u reports", (unsigned) room,
                 (unsigned) tx_room_max_);
        tx_wait_logged_ = true;
    }
    return false;
}

uint16_t EspidfBleKeyboard::tx_room_() {
#ifdef USE_BLE_KB_USB
    if (usb_linked_.load()) {
        const uint16_t usb_room = usb_room_();
        if (usb_room > tx_room_max_) tx_room_max_ = usb_room;
        return usb_room;
    }
#endif
    const uint16_t room = esp_ble_get_cur_sendable_packets_num(conn_id_);
    if (room > tx_room_max_) tx_room_max_ = room;
    return room;
}

// Num Lock around an Alt code, under type_mutex_. The code's digits are keypad
// keys, and with Num Lock off those are arrows and Home/End — Alt+Left is a
// browser's Back. So it is turned on for them when the host has it off, and off
// again once the text is typed. What this keyboard did is believed over the
// host's LED report, which only catches up a moment after each tap.
void EspidfBleKeyboard::num_lock_step_(uint32_t now, uint32_t next) {
    const bool on_step = type_queue_.front().flags & STROKE_NUM_ON;
    const int leds = host_leds_.load();
    bool tap = false;
    if (!on_step) {
        tap = num_tapped_;
    } else if (num_tapped_ || (leds >= 0 && (leds & 0x01))) {
        num_wait_ms_ = 0;
    } else if (leds >= 0) {
        num_wait_ms_ = 0;
        tap = true;
    } else {
        // Not reported on this link yet, which a host does as it connects. Give
        // it a second, then leave this character out rather than guess: a wrong
        // guess sends Alt and arrow keys.
        if (num_wait_ms_ == 0) num_wait_ms_ = now;
        if (now - num_wait_ms_ < 1000) return;
        ESP_LOGW(TAG, "Alt code left out: host hasn't reported Num Lock");
        type_queue_.pop_front();
        while (!type_queue_.empty()) {
            const bool last = !(type_queue_.front().flags & STROKE_KEEP_MOD);
            type_queue_.pop_front();
            if (last) break;
        }
        return;   // num_wait_ms_ stays old, so the next one goes without waiting
    }
    if (!tap) {
        type_queue_.pop_front();   // nothing to send: on to the next stroke
        return;
    }
    if (send_kb_report_(0, 0x53) == ESP_OK) {   // Keypad Num Lock
        num_tapped_ = on_step;
        type_key_up_pending_ = true;
        type_next_ms_ = next;
    }
}

size_t EspidfBleKeyboard::typing_left() {
    if (type_mutex_ == nullptr) return 0;
    xSemaphoreTake(type_mutex_, portMAX_DELAY);
    const size_t left = type_queue_.size();
    xSemaphoreGive(type_mutex_);
    return left;
}

void EspidfBleKeyboard::drop_typing_(const char *why) {
    if (type_mutex_ == nullptr) return;
    xSemaphoreTake(type_mutex_, portMAX_DELAY);
    size_t left = type_queue_.size();
    if (type_key_up_pending_ || type_mod_held_ != 0) {
        // The key that is down comes up first, or the host keeps repeating it
        // for as long as its link takes to close — and so does an Alt held
        // between the digits of a code.
        if (is_connected_) send_kb_report_(0, 0);
        if (type_key_up_pending_ && left > 0) left--;   // that one was typed
        type_key_up_pending_ = false;
        type_mod_held_ = 0;
    }
    type_queue_.clear();
    // Whatever Num Lock was left at belongs to the host being left.
    num_tapped_ = false;
    num_wait_ms_ = 0;
    release_after_ = false;
    tx_wait_ms_ = 0;
    tx_wait_logged_ = false;
    type_busy_.store(false);
    xSemaphoreGive(type_mutex_);
    if (left > 0) ESP_LOGI(TAG, "Dropped %u keystroke(s) not yet typed: %s", (unsigned) left, why);
}

// Typed text goes out from loop(), a key every key_delay_ms, so the step after
// a string: used to run while the text was still going — a Tab or an Enter
// landed in the middle of it, and a host switch took the rest to the next host.
// Called between the steps of a chain. On the action task loop() types while
// this sleeps; on the main loop nothing else would, so it types here — the loop
// stalls for that long, as it already does for a delay: there. Any other task
// (the web task, when the action task could not be started) leaves the old
// behaviour alone. Gives up when the link drops: nothing more can go out.
void EspidfBleKeyboard::wait_typed_() {
    const TaskHandle_t self = xTaskGetCurrentTaskHandle();
    const bool on_loop = self == loop_task_;
    if (!on_loop && (action_task_ == nullptr || self != action_task_)) return;
    size_t left = typing_left();
    if (left == 0) return;
    // Two steps a key, each paced by half a delay and landing on a loop pass,
    // plus slack. Only a host that stops taking reports ever reaches it.
    const uint32_t limit = (uint32_t) left * (cur_key_delay_.load() + 40) + 2000;
    const uint32_t start = millis();
    while (left > 0 && is_connected_) {
        if (millis() - start > limit) {
            ESP_LOGW(TAG, "Typing did not finish in %u ms; the macro carries on", (unsigned) limit);
            return;
        }
        if (on_loop) {
            type_step_();
            App.feed_wdt();
            vTaskDelay(pdMS_TO_TICKS(5));
        } else {
            vTaskDelay(pdMS_TO_TICKS(20));
        }
        if (stopping_()) return;   // stop: reached this chain, and dropped the rest
        left = typing_left();
    }
}

static uint16_t get_keyboard_input_handle() {
    const bool report_notify_enabled = (report_ccc_val & 0x0001) != 0;
    const bool boot_notify_enabled = (boot_kb_in_ccc_val & 0x0001) != 0;

    if (proto_mode_val == 0x00) {
        if (boot_notify_enabled && s_boot_kb_input_handle != 0) {
            return s_boot_kb_input_handle;
        }
        if (report_notify_enabled && s_hid_report_handle != 0) {
            return s_hid_report_handle;
        }
    } else {
        if (report_notify_enabled && s_hid_report_handle != 0) {
            return s_hid_report_handle;
        }
        if (boot_notify_enabled && s_boot_kb_input_handle != 0) {
            return s_boot_kb_input_handle;
        }
    }

    if (s_hid_report_handle != 0) {
        return s_hid_report_handle;
    }
    return s_boot_kb_input_handle;
}

static esp_err_t send_keyboard_input_report(uint16_t conn_id, const uint8_t *report, uint16_t len) {
    const uint16_t primary_handle = get_keyboard_input_handle();
    if (primary_handle == 0) {
        ESP_LOGW(TAG, "No keyboard input handle available");
        return ESP_FAIL;
    }

    ESP_LOGD(TAG, "BLE report -> handle=0x%04X mod=0x%02X key=0x%02X",
             primary_handle, report[0], report[2]);
    esp_err_t ret = esp_ble_gatts_send_indicate(s_gatts_if, conn_id, primary_handle, len, const_cast<uint8_t *>(report), false);
    if (ret != ESP_OK) {
        // At most a line a second: a caller retries on its next pass, and a link
        // that stays full would otherwise put a line in the log for every try.
        static uint32_t last_ms = 0, missed = 0;
        missed++;
        const uint32_t now = millis();
        if (last_ms == 0 || now - last_ms >= 1000) {
            ESP_LOGW(TAG, "Report send failed, handle 0x%04X (%d), will retry; %u in last second",
                     primary_handle, ret, (unsigned) missed);
            last_ms = now;
            missed = 0;
        }
        return ret;
    }
    // Keep the readable characteristic value in sync for hosts that READ the
    // input report (e.g. on reconnect) instead of relying on notifications.
    // Only for a report that went: each set is a message to the stack's task.
    esp_ble_gatts_set_attr_value(primary_handle, len, report);
    return ret;
}

// Decode one UTF-8 codepoint starting at `bytes[i]`. Returns codepoint and
// advances `i` past consumed bytes. Returns 0xFFFD on malformed input (and
// advances by 1 byte to recover).
static uint32_t decode_utf8_(const std::string &bytes, size_t &i) {
    uint8_t b0 = static_cast<uint8_t>(bytes[i]);
    if (b0 < 0x80) { i++; return b0; }
    auto cont = [&](size_t off) -> int {
        if (i + off >= bytes.size()) return -1;
        uint8_t b = static_cast<uint8_t>(bytes[i + off]);
        return ((b & 0xC0) == 0x80) ? (b & 0x3F) : -1;
    };
    if ((b0 & 0xE0) == 0xC0) {
        int c1 = cont(1);
        if (c1 < 0) { i++; return 0xFFFD; }
        uint32_t cp = ((b0 & 0x1F) << 6) | c1;
        i += 2;
        return cp;
    }
    if ((b0 & 0xF0) == 0xE0) {
        int c1 = cont(1), c2 = cont(2);
        if (c1 < 0 || c2 < 0) { i++; return 0xFFFD; }
        uint32_t cp = ((b0 & 0x0F) << 12) | (c1 << 6) | c2;
        i += 3;
        return cp;
    }
    if ((b0 & 0xF8) == 0xF0) {
        int c1 = cont(1), c2 = cont(2), c3 = cont(3);
        if (c1 < 0 || c2 < 0 || c3 < 0) { i++; return 0xFFFD; }
        uint32_t cp = ((b0 & 0x07) << 18) | (c1 << 12) | (c2 << 6) | c3;
        i += 4;
        return cp;
    }
    i++;
    return 0xFFFD;
}

// Resolve a Unicode codepoint to a (modifier, keycode) pair using the active
// layout. Returns {0,0} if unmapped.
static HidKeyMapping resolve_codepoint_(const KeyboardLayout *layout, uint32_t cp) {
    if (layout == nullptr) return {0, 0, 0, 0};
    if (cp < 128) {
        return layout->ascii_map[cp];
    }
    for (size_t i = 0; i < layout->unicode_map_len; i++) {
        if (layout->unicode_map[i].codepoint == cp) {
            return {layout->unicode_map[i].modifier, layout->unicode_map[i].keycode,
                    layout->unicode_map[i].followup_keycode,
                    layout->unicode_map[i].followup_modifier};
        }
    }
    return {0, 0, 0, 0};
}

// The other case of a letter, for the scripts the layouts cover (ASCII and
// Latin-1); 0 when it has none a layout could type (ß, µ, ÿ).
static uint32_t case_partner_(uint32_t cp) {
    if (cp >= 'a' && cp <= 'z') return cp - 0x20;
    if (cp >= 'A' && cp <= 'Z') return cp + 0x20;
    if (cp >= 0xE0 && cp <= 0xFE && cp != 0xF7) return cp - 0x20;
    if (cp >= 0xC0 && cp <= 0xDE && cp != 0xD7) return cp + 0x20;
    return 0;
}

// Whether Caps Lock changes what `cp`'s key types on this layout: it has a case
// partner, and the partner is the same key with only Shift different. That is a
// property of the key rather than of the character — German ä's key gives Ä
// with Shift, so Caps Lock reaches it, while Belgian é's gives 2 and it doesn't.
// For a dead-key compose the question is about the letter that follows the
// accent, so the whole stroke pair has to match apart from that letter's Shift.
static bool caps_affects_(const KeyboardLayout *layout, uint32_t cp, const HidKeyMapping &m) {
    const uint32_t other = case_partner_(cp);
    if (other == 0) return false;
    const HidKeyMapping o = resolve_codepoint_(layout, other);
    if (m.followup_keycode != 0x00)
        return o.modifier == m.modifier && o.keycode == m.keycode && o.followup_keycode == m.followup_keycode &&
               (o.followup_modifier ^ m.followup_modifier) == 0x02;
    return o.followup_keycode == 0x00 && o.keycode == m.keycode && (o.modifier ^ m.modifier) == 0x02;
}

// A letter typed while the host has Caps Lock on comes out in the other case on
// Windows, Android, Linux and ChromeOS, where Caps Lock inverts what Shift does
// to a letter key, so the opposite Shift gives the character that was asked
// for. macOS and iPadOS ignore Shift under Caps Lock and type capitals either
// way; there caps_lock:off before the text is the answer.
uint8_t EspidfBleKeyboard::caps_corrected_(uint8_t modifier, bool letter) const {
    return (letter && host_caps() == 1) ? (uint8_t) (modifier ^ 0x02) : modifier;
}

void EspidfBleKeyboard::send_string(const std::string &str) {
    // Dedup: ESPHome API can deliver the same service call twice within ~5ms
    uint32_t now = millis();
    const size_t hash = std::hash<std::string>{}(str);
    if (hash == last_send_string_hash_ && (now - last_send_string_ms_) < 30) {
        ESP_LOGD(TAG, "send_string dedup: \"%s\" after %ums", str.c_str(), (unsigned) (now - last_send_string_ms_));
        return;
    }
    last_send_string_hash_ = hash;
    last_send_string_ms_ = now;

    // A host whose app has a screen keyboard in use gets the text spelled on it
    // with the arrows. That is seconds of presses: done here only where the
    // caller is already a chain holding its task, otherwise handed to the action
    // task, as a fired timer is.
    if (!str.empty() && skb_slot_.load() >= 0 && skb_live_()) {
        const TaskHandle_t me = xTaskGetCurrentTaskHandle();
        if (me == action_task_ || action_queue_ == nullptr || (me == loop_task_ && action_depth_ > 0))
            skb_spell_(str);
        else
            skb_queue_(str);
        return;
    }

    if (type_mutex_ == nullptr || str.empty()) return;
    if (active_layout_ == nullptr) active_layout_ = default_layout();

    // One character that is already held down types nothing at all: the report
    // builder drops a keycode it is already holding, so a key whose release went
    // missing swallows every later tap of itself while every other key works.
    // Lifting it first is the only way that press can be seen. Scoped to a
    // single character — the on-screen keyboard's taps — so that pasted text,
    // which can legitimately contain the letter a push-to-talk key is holding,
    // is left alone.
    bool lift = false;
    {
        size_t i = 0;
        const uint32_t cp = decode_utf8_(str, i);
        const HidKeyMapping m = resolve_codepoint_(active_layout_, cp);
        if (i == str.size() && m.keycode != 0x00 && m.followup_keycode == 0x00 && is_key_held(m.keycode)) {
            ESP_LOGD(TAG, "send_string: releasing held 0x%02X first", m.keycode);
            release_held();
            lift = true;
        }
    }

    // Pre-resolve keystrokes now so a mid-type layout switch can't garble what
    // was already queued. A character nothing can type is left out rather than
    // queued as zeros.
    // Straight into the queue, under the lock: a copy built first was a second
    // block the size of the whole text.
    const uint8_t method = cur_unicode_.load();
    bool num = false;
    unsigned skipped = 0;
    uint32_t first_skipped = 0;
    xSemaphoreTake(type_mutex_, portMAX_DELAY);
    // The gap key_repress explains, without blocking: the queue is drained by
    // loop(), so pushing its next step out is enough to keep the lift from being
    // batched away with the keystroke that follows.
    if (lift) type_next_ms_ = millis() + 30;
    const size_t before = type_queue_.size();
    size_t i = 0;
    while (i < str.size()) {
        const uint32_t cp = decode_utf8_(str, i);
        if (!queue_codepoint_(cp, method, num) && skipped++ == 0) first_skipped = cp;
    }
    // Num Lock back as it was, once the last Alt code is typed.
    if (num) type_queue_.push_back({0, 0, STROKE_NUM_BACK});
    const size_t queued = type_queue_.size();
    if (queued > before) type_busy_.store(true);
    xSemaphoreGive(type_mutex_);

    // Once per string rather than per character, and at INFO: text that arrives
    // with pieces missing is otherwise a mystery.
    if (skipped > 0)
        ESP_LOGI(TAG, "send_string: left out %u untypeable char(s), first U+%04X",
                 skipped, (unsigned) first_skipped);
    ESP_LOGD(TAG, "send_string: \"%s\" (len=%u, strokes=%u, queue=%u, layout=%s)",
             str.c_str(), str.size(), (unsigned) (queued - before), (unsigned) queued,
             active_layout_->id);
}

bool EspidfBleKeyboard::queue_layout_char_(uint32_t cp, bool caps_aware) {
    const HidKeyMapping m = resolve_codepoint_(active_layout_, cp);
    if (m.keycode == 0x00) return false;
    const bool compose = m.followup_keycode != 0x00;
    const uint8_t letter = caps_aware && caps_affects_(active_layout_, cp, m) ? STROKE_LETTER : 0;
    type_queue_.push_back({m.modifier, m.keycode, compose ? (uint8_t) 0 : letter});
    // Dead-key compose: emit the followup stroke after the dead key.
    // Used either to emit a bare literal accent (followup = space) or
    // to compose an accented letter (followup = a/e/i/o/u with optional
    // Shift for uppercase variants like Â Ê). The letter is the stroke
    // Caps Lock acts on, not the accent.
    if (compose) type_queue_.push_back({m.followup_modifier, m.followup_keycode, letter});
    return true;
}

// A character the layout has no key for goes the way this host was set to get
// one — an Alt code on Windows, Ctrl+Shift+U on Linux — and otherwise as its
// plain equivalent, so pasted text keeps its apostrophes as ' rather than
// losing them. Under type_mutex_.
bool EspidfBleKeyboard::queue_codepoint_(uint32_t cp, uint8_t method, bool &num) {
    if (queue_layout_char_(cp)) return true;
    // Only once the host has said where its Num Lock is, which a host does as it
    // connects: the digits need it on, and a guess sends Alt and arrow keys.
    if (method == UNICODE_WINDOWS && host_leds_.load() >= 0) {
        const uint8_t code = cp1252_byte(cp);
        if (code != 0) {
            // Left Alt held through a leading 0 and the code's three digits, all
            // on the keypad: 0 is 0x62, 1..9 are 0x59..0x61.
            const uint8_t digits[4] = {0, (uint8_t) (code / 100), (uint8_t) (code / 10 % 10), (uint8_t) (code % 10)};
            type_queue_.push_back({0, 0, STROKE_NUM_ON});
            for (uint8_t d = 0; d < 4; d++)
                type_queue_.push_back({0x04, (uint8_t) (digits[d] == 0 ? 0x62 : 0x58 + digits[d]),
                                       (uint8_t) (d < 3 ? STROKE_KEEP_MOD : 0)});
            num = true;
            return true;
        }
    }
    if (method == UNICODE_LINUX && cp >= 0x20) {
        // Ctrl+Shift+U opens IBus's code entry, the hex digits fill it and a space
        // ends it. Each goes through the layout, where the digits may need Shift.
        const HidKeyMapping u = resolve_codepoint_(active_layout_, 'u');
        if (u.keycode != 0x00) {
            type_queue_.push_back({(uint8_t) (u.modifier | 0x01 | 0x02), u.keycode, 0});
            char hex[9];
            snprintf(hex, sizeof(hex), "%x", (unsigned) cp);
            for (const char *p = hex; *p != '\0'; p++) queue_layout_char_((uint8_t) *p, false);
            queue_layout_char_(' ', false);
            return true;
        }
    }
    char plain[4];
    if (!fold_codepoint(cp, plain)) return false;
    for (const char *p = plain; *p != '\0'; p++) queue_layout_char_((uint8_t) *p);
    return true;   // an empty one is an invisible character, taken as it is
}

// ── Keyboard layout: setters + NVS persistence ──────────────────────────────

void EspidfBleKeyboard::set_keyboard_layout(const std::string &id) {
    yaml_layout_id_ = id;
    const KeyboardLayout *lay = get_layout_by_id(id.c_str());
    active_layout_ = lay != nullptr ? lay : default_layout();
    ESP_LOGI(TAG, "Keyboard layout (YAML default): %s", active_layout_->id);
}

// What a host gets without a layout of its own: its hosts: entry's, then the
// keyboard-wide pick older firmware saved, then keyboard_layout.
const KeyboardLayout *EspidfBleKeyboard::get_slot_layout_default(uint8_t slot) const {
    if (slot < MAX_HOST_SLOTS && !slot_layout_id_[slot].empty()) {
        const KeyboardLayout *lay = get_layout_by_id(slot_layout_id_[slot].c_str());
        if (lay != nullptr) return lay;
    }
    if (legacy_layout_ != nullptr) return legacy_layout_;
    const KeyboardLayout *lay = get_layout_by_id(yaml_layout_id_.c_str());
    return lay != nullptr ? lay : default_layout();
}

void EspidfBleKeyboard::apply_layout_(uint8_t slot) {
    const KeyboardLayout *lay = get_slot_layout(slot);
    if (lay == nullptr) lay = get_slot_layout_default(slot);
    if (lay == active_layout_) return;
    active_layout_ = lay;
    pending_lcd_publish_.store(true);   // @layout
    ESP_LOGI(TAG, "Keyboard layout on host %u: %s", (unsigned) slot, lay->id);
}

// Written before it is kept, as set_slot_typing is.
bool EspidfBleKeyboard::set_slot_layout(uint8_t slot, const std::string &id) {
    const KeyboardLayout *lay = id.empty() ? nullptr : get_layout_by_id(id.c_str());
    if (slot >= MAX_HOST_SLOTS || (!id.empty() && lay == nullptr)) return false;
    nvs_handle_t handle;
    if (nvs_open("espidf_ble_kb", NVS_READWRITE, &handle) != ESP_OK) return false;
    char key[12];
    snprintf(key, sizeof(key), "lay%u", slot);
    esp_err_t err = lay == nullptr ? nvs_erase_key(handle, key) : nvs_set_str(handle, key, lay->id);
    if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;   // clearing one that was never set
    if (err == ESP_OK) err = nvs_commit(handle);
    nvs_close(handle);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Keyboard layout for host %u not saved: %s", (unsigned) slot, esp_err_to_name(err));
        return false;
    }
    slot_layout_pick_[slot] = lay;
    if (slot == active_slot_) apply_layout_(slot);
    edits_++;
    ESP_LOGI(TAG, "Keyboard layout for host %u: %s%s", (unsigned) slot,
             (lay != nullptr ? lay : get_slot_layout_default(slot))->id, lay != nullptr ? "" : " (default)");
    return true;
}

void EspidfBleKeyboard::load_layout_() {
    nvs_handle_t handle;
    if (nvs_open("espidf_ble_kb", NVS_READWRITE, &handle) != ESP_OK) return;

    // 1) Did the YAML keyboard_layout change since last boot?
    //    "yaml_layout" snapshots the last YAML default we saw. Same idiom as
    //    maybe_reset_bonds_after_security_config_change() does for passkey.
    char saved_yaml[16] = {0};
    size_t yaml_len = sizeof(saved_yaml);
    esp_err_t yaml_get = nvs_get_str(handle, "yaml_layout", saved_yaml, &yaml_len);
    const bool yaml_changed = (yaml_get != ESP_OK) || (yaml_layout_id_ != saved_yaml);

    if (yaml_changed) {
        // Persist the new YAML default and discard any stale keyboard-wide pick
        // so the user's flash actually takes effect without a factory reset.
        nvs_set_str(handle, "yaml_layout", yaml_layout_id_.c_str());
        nvs_erase_key(handle, "layout");
        nvs_commit(handle);
        ESP_LOGI(TAG, "YAML keyboard_layout %s -> %s; NVS override cleared",
                 (yaml_get == ESP_OK) ? saved_yaml : "<none>", yaml_layout_id_.c_str());
    } else {
        // 2) YAML unchanged — a keyboard-wide pick older firmware saved is the
        //    default for a host with no layout of its own and none in its hosts:
        //    entry. Nothing writes it now.
        char buf[16];
        size_t len = sizeof(buf);
        if (nvs_get_str(handle, "layout", buf, &len) == ESP_OK) {
            legacy_layout_ = get_layout_by_id(buf);
            if (legacy_layout_ == nullptr) {
                ESP_LOGW(TAG, "NVS layout '%s' unknown; ignoring it", buf);
            }
        }
    }

    // 3) Each host's own.
    for (uint8_t slot = 0; slot < MAX_HOST_SLOTS; slot++) {
        char key[12], buf[16];
        snprintf(key, sizeof(key), "lay%u", slot);
        size_t len = sizeof(buf);
        if (nvs_get_str(handle, key, buf, &len) == ESP_OK) slot_layout_pick_[slot] = get_layout_by_id(buf);
    }
    nvs_close(handle);
}

// Both axes or neither: the first goes back to what it was when the second is refused,
// for which writing it left room.
static bool write_goto_scale(uint8_t slot, float x, float y) {
    char kx[12], ky[12];
    snprintf(kx, sizeof(kx), "gsx%u", slot);
    snprintf(ky, sizeof(ky), "gsy%u", slot);
    uint32_t bx, by, was = 0;
    memcpy(&bx, &x, sizeof(bx));  // store the float bit pattern as u32
    memcpy(&by, &y, sizeof(by));
    nvs_handle_t handle;
    esp_err_t err = nvs_open("espidf_ble_kb", NVS_READWRITE, &handle);
    if (err == ESP_OK) {
        const bool had = nvs_get_u32(handle, kx, &was) == ESP_OK;
        err = nvs_set_u32(handle, kx, bx);
        if (err == ESP_OK) {
            err = nvs_set_u32(handle, ky, by);
            if (err != ESP_OK) {
                if (had) nvs_set_u32(handle, kx, was);
                else nvs_erase_key(handle, kx);
            }
        }
        err = close_storage(handle, err);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Goto scale for host %u not saved: %s", (unsigned) slot, esp_err_to_name(err));
        return false;
    }
    ESP_LOGI(TAG, "Saved goto scale for host %u: x=%.4f y=%.4f", (unsigned) slot, x, y);
    return true;
}

bool EspidfBleKeyboard::save_goto_scale_for_host() {
    return write_goto_scale(active_slot_, goto_scale_x_, goto_scale_y_);
}

bool EspidfBleKeyboard::get_saved_goto_scale(uint8_t slot, float &x, float &y) const {
    if (slot >= MAX_HOST_SLOTS) return false;
    nvs_handle_t handle;
    if (nvs_open("espidf_ble_kb", NVS_READONLY, &handle) != ESP_OK) return false;
    char kx[12], ky[12];
    snprintf(kx, sizeof(kx), "gsx%u", slot);
    snprintf(ky, sizeof(ky), "gsy%u", slot);
    // Both axes must be present and in range — a half-read would otherwise put a
    // zero into a backup, which restore would then reject.
    bool got_x = false, got_y = false;
    uint32_t b;
    if (nvs_get_u32(handle, kx, &b) == ESP_OK) {
        float f; memcpy(&f, &b, sizeof(f));
        if (f >= 0.05f && f <= 20.0f) { x = f; got_x = true; }
    }
    if (nvs_get_u32(handle, ky, &b) == ESP_OK) {
        float f; memcpy(&f, &b, sizeof(f));
        if (f >= 0.05f && f <= 20.0f) { y = f; got_y = true; }
    }
    nvs_close(handle);
    return got_x && got_y;
}

bool EspidfBleKeyboard::set_saved_goto_scale(uint8_t slot, float x, float y) {
    if (slot >= MAX_HOST_SLOTS) return false;
    if (x < 0.05f || x > 20.0f || y < 0.05f || y > 20.0f) return false;
    if (!write_goto_scale(slot, x, y)) return false;
    // Apply immediately if this is the slot in use, so a restore doesn't need a
    // host switch to take effect.
    if (slot == active_slot_) { goto_scale_x_ = x; goto_scale_y_ = y; }
    return true;
}

void EspidfBleKeyboard::load_goto_scale_for_host(uint8_t slot) {
    // A host with none saved uses the YAML's, not the last host's.
    goto_scale_x_ = yaml_goto_scale_x_;
    goto_scale_y_ = yaml_goto_scale_y_;
    nvs_handle_t handle;
    if (nvs_open("espidf_ble_kb", NVS_READONLY, &handle) != ESP_OK) return;
    char kx[12], ky[12];
    snprintf(kx, sizeof(kx), "gsx%u", slot);
    snprintf(ky, sizeof(ky), "gsy%u", slot);
    uint32_t b;
    if (nvs_get_u32(handle, kx, &b) == ESP_OK) {
        float f; memcpy(&f, &b, sizeof(f));
        if (f >= 0.05f && f <= 20.0f) goto_scale_x_ = f;
    }
    if (nvs_get_u32(handle, ky, &b) == ESP_OK) {
        float f; memcpy(&f, &b, sizeof(f));
        if (f >= 0.05f && f <= 20.0f) goto_scale_y_ = f;
    }
    nvs_close(handle);
    ESP_LOGI(TAG, "Goto scale for host %u: x=%.4f y=%.4f", slot, goto_scale_x_, goto_scale_y_);
}

// Every keyboard report goes through here so held keys survive whatever else is
// being typed. `extra_*` is the transient key of a tap; (0, 0) is its key-up,
// which now means "everything still held, nothing else" rather than "all up".
esp_err_t EspidfBleKeyboard::send_kb_report_(uint8_t extra_mod, uint8_t extra_key) {
    uint8_t report[8] = {0};
    report[0] = held_modifiers_ | extra_mod;
    uint8_t slot = 2;
    for (uint8_t k : held_keys_) {
        if (k == 0 || slot >= 8) continue;
        report[slot++] = k;
    }
    // Skipped when already held: a repeat of the same usage in the array reads
    // as two keys down, and hosts differ on what that means.
    if (extra_key != 0 && slot < 8) {
        bool dup = false;
        for (uint8_t k : held_keys_) if (k == extra_key) dup = true;
        if (!dup) report[slot++] = extra_key;
    }
#ifdef USE_BLE_KB_USB
    if (usb_linked_.load()) return usb_send_(USB_KEYS, 0, report, 8);
#endif
    return send_keyboard_input_report(conn_id_, report, 8);
}

void EspidfBleKeyboard::send_key_combo(uint8_t modifiers, uint8_t keycode) {
    // Dedup: ESPHome API can deliver the same service call twice within ~5ms
    uint32_t now = millis();
    uint16_t key_id = ((uint16_t) modifiers << 8) | keycode;
    if (key_id == last_send_key_id_ && (now - last_send_key_ms_) < 30) {
        ESP_LOGD(TAG, "send_key_combo dedup: mod=0x%02X key=0x%02X after %ums",
                 modifiers, keycode, (unsigned) (now - last_send_key_ms_));
        return;
    }
    last_send_key_id_ = key_id;
    last_send_key_ms_ = now;

    ESP_LOGD(TAG, "send_key_combo: mod=0x%02X key=0x%02X", modifiers, keycode);
    if (!is_connected_) return;
    // Same reason as in send_string: this exact key still being held means its
    // release was lost, and the report builder would drop it, so the press would
    // do nothing at all. The gap is so the lift is not batched away with the
    // press below — see key_repress.
    if (is_key_held(keycode)) {
        release_held();
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    send_kb_report_(modifiers, keycode);
    // Caps Lock stays down longer: macOS ignores a press of it as short as 30 ms,
    // its guard against brushing the key. Every other host toggles once either way.
    vTaskDelay(pdMS_TO_TICKS(keycode == 0x39 ? 150 : 30));
    send_kb_report_(0, 0);
}

void EspidfBleKeyboard::send_ctrl_alt_del() {
    if (!is_connected_) return;
    send_kb_report_(0x05, 0x4C);
    vTaskDelay(pdMS_TO_TICKS(50));
    send_kb_report_(0, 0);
}

// One tap on the System Control report (ID 3): a Generic Desktop usage, then
// the release.
void EspidfBleKeyboard::send_system_(uint8_t usage) {
#ifdef USE_BLE_KB_USB
    if (usb_linked_.load()) {
        const uint8_t press[1] = {usage}, lift[1] = {0};
        usb_send_(USB_EXTRA, 3, press, 1);
        vTaskDelay(pdMS_TO_TICKS(50));
        usb_send_(USB_EXTRA, 3, lift, 1);
        return;
    }
#endif
    uint8_t report[1] = {usage};
    esp_ble_gatts_send_indicate(s_gatts_if, conn_id_, s_system_report_handle, 1, report, false);
    esp_ble_gatts_set_attr_value(s_system_report_handle, 1, report);
    vTaskDelay(pdMS_TO_TICKS(50));
    uint8_t release[1] = {0};
    esp_ble_gatts_send_indicate(s_gatts_if, conn_id_, s_system_report_handle, 1, release, false);
    esp_ble_gatts_set_attr_value(s_system_report_handle, 1, release);
}

void EspidfBleKeyboard::send_sleep() {
    if (!is_connected_) return;
    send_system_(0x82);  // System Sleep
    ESP_LOGI(TAG, "System Sleep sent");
}

// System Do Not Disturb (HUTRR94). The System Control report already spans
// every Generic Desktop usage up to 0xFF, so this needs no new report map and
// no host has to re-pair. Android 16 reads it as its Do Not Disturb key and
// toggles DND; a host that doesn't know the usage ignores it.
void EspidfBleKeyboard::send_do_not_disturb() {
    if (!is_connected_) return;
    send_system_(0x9B);
    ESP_LOGI(TAG, "System Do Not Disturb sent");
}

void EspidfBleKeyboard::send_shutdown() {
    if (!is_connected_) return;
    send_power();
}

void EspidfBleKeyboard::send_consumer(uint16_t usage) {
    if (!is_connected_) return;
    uint32_t now = millis();
    if (usage == last_consumer_usage_ && (now - last_consumer_ms_) < 30) {
        ESP_LOGD(TAG, "send_consumer dedup: 0x%04X after %ums", usage, (unsigned) (now - last_consumer_ms_));
        return;
    }
    last_consumer_usage_ = usage;
    last_consumer_ms_ = now;
    uint8_t report[2] = {(uint8_t)(usage & 0xFF), (uint8_t)(usage >> 8)};
#ifdef USE_BLE_KB_USB
    if (usb_linked_.load()) {
        usb_send_(USB_EXTRA, 2, report, 2);
        vTaskDelay(pdMS_TO_TICKS(50));
        const uint8_t held[2] = {(uint8_t)(held_consumer_ & 0xFF), (uint8_t)(held_consumer_ >> 8)};
        usb_send_(USB_EXTRA, 2, held, 2);  // what is held goes back down, as below
        ESP_LOGI(TAG, "Consumer report sent: 0x%04X", usage);
        return;
    }
#endif
    esp_ble_gatts_send_indicate(s_gatts_if, conn_id_, s_consumer_report_handle, 2, report, false);
    esp_ble_gatts_set_attr_value(s_consumer_report_handle, 2, report);
    vTaskDelay(pdMS_TO_TICKS(50));
    // The consumer report has a single usage field, so a held usage cannot stay
    // down *during* another one — it is put back afterwards instead of the zero
    // release. Unlike the keyboard's 6-key array, this is the best the report
    // map allows; the host sees a brief interruption of the held usage.
    uint8_t release[2] = {(uint8_t)(held_consumer_ & 0xFF), (uint8_t)(held_consumer_ >> 8)};
    esp_ble_gatts_send_indicate(s_gatts_if, conn_id_, s_consumer_report_handle, 2, release, false);
    esp_ble_gatts_set_attr_value(s_consumer_report_handle, 2, release);
    ESP_LOGI(TAG, "Consumer report sent: 0x%04X", usage);
}

// ── Press and hold (push-to-talk) ─────────────────────────────────
//
// The keyboard/consumer counterpart of send_mouse_click_start(): the report goes
// down and stays down until release_held(). Everything else in this file taps —
// key down, short delay, key up — which is why a physical button held for five
// seconds still reached the host as a brief press before this existed.

void EspidfBleKeyboard::key_hold(uint8_t modifiers, uint8_t keycode) {
    if (!is_connected_) return;
    if (!has_held()) hold_start_ms_ = millis();
    held_modifiers_ |= modifiers;
    // Idempotent: holding an already-held key is a no-op, so a repeated press
    // event (or the API's double-fire) can't fill the 6-key array with copies.
    if (keycode != 0) {
        bool present = false;
        for (uint8_t k : held_keys_) if (k == keycode) present = true;
        if (!present) {
            bool placed = false;
            for (uint8_t &k : held_keys_) {
                if (k != 0) continue;
                k = keycode;
                placed = true;
                break;
            }
            if (!placed) {
                ESP_LOGW(TAG, "key_hold: already holding %u keys — 0x%02X ignored",
                         (unsigned) held_key_count_(), keycode);
            }
        }
    }
    send_kb_report_(0, 0);
    ESP_LOGI(TAG, "Key hold: mod=0x%02X key=0x%02X (%u held)", modifiers, keycode,
             (unsigned) held_key_count_());
}

bool EspidfBleKeyboard::hold_char(const std::string &utf8) {
    // The web keyboard's character keys carry the character, not a keycode —
    // which key produces it depends on the layout, and that table lives here.
    // So the same resolution send_string does is done once, and the key is left
    // down instead of tapped: the host then repeats it at whatever rate its own
    // keyboard settings say, which is what makes holding a key on that page feel
    // like holding one on a real keyboard.
    if (utf8.empty()) return false;
    size_t i = 0;
    uint32_t cp = decode_utf8_(utf8, i);
    // One character, or nothing. decode_utf8_ leaves i past the first codepoint,
    // so anything left over means a body like "hello" — which has no single key
    // to leave down, and would otherwise have quietly held its first letter and
    // dropped the rest. Refused, so the caller types the whole thing instead.
    if (i != utf8.size()) return false;
    HidKeyMapping m = resolve_codepoint_(active_layout_, cp);
    if (m.keycode == 0x00) return false;   // nothing on this layout types it
    // A dead-key compose is two strokes — the accent, then the letter or a space
    // — so there is no single key to leave down. Refused rather than half-held,
    // and the caller types it once instead.
    if (m.followup_keycode != 0x00) return false;
    key_repress(caps_corrected_(m.modifier, caps_affects_(active_layout_, cp, m)), m.keycode);
    return true;
}

void EspidfBleKeyboard::key_repress(uint8_t modifiers, uint8_t keycode) {
    // Anything still down means a release that never arrived — a browser closed
    // mid-press, a second key pressed before the first came up, a request that
    // died on the way back. This is the on-screen keyboard's press, and that is
    // driven by one pointer, so exactly one of its keys is ever meant to be down:
    // whatever is left over is stale and goes.
    //
    // Not just this same keycode, which is what it used to check. A left-over
    // *different* key is worse, not better: the report carries both, so the host
    // has the old key down as well as the new one and goes on repeating it. Hold
    // an arrow to move the cursor, then press Space, and the space arrives with
    // the arrow still down underneath it.
    if (held_key_count_() > 0 || held_modifiers_ != 0) {
        // The lift needs to land as a report of its own. Sent back to back the
        // two arrive in the same batch on a host that groups input per frame,
        // the key never looks like it came up, and the press that follows does
        // nothing — which is how recovering a stuck key came to work in one
        // notes app and not another on the same phone. The same 30ms
        // send_key_combo already puts between its own down and up.
        release_held();
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    key_hold(modifiers, keycode);
}

void EspidfBleKeyboard::consumer_hold(uint16_t usage) {
    if (!is_connected_ || usage == 0) return;
    if (!has_held()) hold_start_ms_ = millis();
    held_consumer_ = usage;
    uint8_t report[2] = {(uint8_t)(usage & 0xFF), (uint8_t)(usage >> 8)};
#ifdef USE_BLE_KB_USB
    if (usb_linked_.load()) {
        usb_send_(USB_EXTRA, 2, report, 2);
        ESP_LOGI(TAG, "Consumer hold: 0x%04X", usage);
        return;
    }
#endif
    esp_ble_gatts_send_indicate(s_gatts_if, conn_id_, s_consumer_report_handle, 2, report, false);
    esp_ble_gatts_set_attr_value(s_consumer_report_handle, 2, report);
    ESP_LOGI(TAG, "Consumer hold: 0x%04X", usage);
}

void EspidfBleKeyboard::release_held() {
    bool had_keys = held_modifiers_ != 0 || held_key_count_() > 0;
    bool had_consumer = held_consumer_ != 0;
    held_modifiers_ = 0;
    memset(held_keys_, 0, sizeof(held_keys_));
    held_consumer_ = 0;
    if (!is_connected_) {
        held_mouse_buttons_ = 0;
        return;
    }
    if (had_keys) send_kb_report_(0, 0);
#ifdef USE_BLE_KB_USB
    const bool usb_consumer = had_consumer && usb_linked_.load();
    if (usb_consumer) {
        const uint8_t release[2] = {0, 0};
        usb_send_(USB_EXTRA, 2, release, 2);
    }
    if (!usb_consumer)  // the Bluetooth release below is for a Bluetooth host only
#endif
    if (had_consumer) {
        uint8_t release[2] = {0, 0};
        esp_ble_gatts_send_indicate(s_gatts_if, conn_id_, s_consumer_report_handle, 2, release, false);
        esp_ble_gatts_set_attr_value(s_consumer_report_handle, 2, release);
    }
    // Mouse buttons too: "release" means everything this device is holding, and
    // a hold list can name left_click as readily as a key.
    if (held_mouse_buttons_ != 0) send_mouse_click_release();
    if (had_keys || had_consumer) ESP_LOGI(TAG, "Released all held keys");
}

void EspidfBleKeyboard::send_power() {
    if (!is_connected_) return;
    send_system_(0x81);  // System Power Down
    ESP_LOGI(TAG, "System Power Down sent");
}

void EspidfBleKeyboard::send_media_play_pause() { send_consumer(0x00CD); }
void EspidfBleKeyboard::send_media_next()        { send_consumer(0x00B5); }
void EspidfBleKeyboard::send_media_prev()        { send_consumer(0x00B6); }
void EspidfBleKeyboard::send_media_stop()        { send_consumer(0x00B7); }
void EspidfBleKeyboard::send_media_record()      { send_consumer(0x00B2); }

// ── Remote button actions ─────────────────────────────────────────
//
// The remote's buttons used to be hardcoded "consumer:0x...." / "combo:.:.."
// strings in the UIs. They are named here instead so each one can be remapped
// per host slot (parametric forms are dispatched before the override lookup and
// stay literal by design). The codes are exactly what those buttons sent
// before, so the default behaviour is unchanged.
//
// Note "remote_power" is not "power": the latter is a System Power Down report,
// a different thing from the remote's HID consumer Power usage.

struct NamedConsumer {
    const char *name;
    uint16_t usage;
};
static const NamedConsumer NAMED_CONSUMERS[] = {
    {"remote_power", 0x0030}, {"search", 0x0221}, {"info", 0x0209},
    {"home", 0x0223},         {"back", 0x0224},
    {"up", 0x0042},           {"down", 0x0043},   {"left", 0x0044},
    {"right", 0x0045},
    {"rewind", 0x00B4},       {"fast_forward", 0x00B3},
    // One-way, unlike play_pause, so a macro can pause without risking a resume.
    {"play", 0x00B0},         {"pause", 0x00B1},
    // Screens the host drives itself (phones, tablets, laptops); an external
    // monitor ignores it.
    {"brightness_up", 0x006F}, {"brightness_down", 0x0070},
    {"app_explorer", 0x0194}, {"app_browser", 0x0223},
    {"app_email", 0x018A},    {"app_calc", 0x0192},
    // Keys a TV remote has and a keyboard doesn't. Every one is a standard
    // Consumer Page usage, but that page is widely under-implemented — a host
    // that ignores one leaves the button dead, which is what per-host overrides
    // are for (same reasoning as "ok" below, which sends Enter for exactly this
    // reason). Prefer a spare over a guessed code: "input", "settings" and
    // "replay" have no standard usage and are deliberately absent.
    {"menu", 0x0040},         // Menu
    {"exit", 0x0046},         // Menu Escape
    {"captions", 0x0061},     // Closed Caption
    {"tv", 0x0089},           // Media Select TV
    {"guide", 0x008D},        // Media Select Program Guide
    {"voice", 0x00CF},        // Voice Command — the mic key
};

struct NamedCombo {
    const char *name;
    uint8_t modifier;
    uint8_t keycode;
};
static const NamedCombo NAMED_COMBOS[] = {
    // OK sends keyboard Enter, not Consumer Menu Pick (0x0041). Far more hosts
    // accept Enter: TVs and smart monitors commonly implement the Menu
    // Up/Down/Left/Right usages but ignore Menu Pick, leaving OK dead while the
    // D-pad works (seen on a Samsung smart monitor). A host that does want Menu
    // Pick gets it back with a per-host override: ok -> consumer:0x0041.
    {"ok", 0, 0x28},            // Enter
    {"channel_up", 0, 0x4B},    // Page Up
    {"channel_down", 0, 0x4E},  // Page Down
    {"color_red", 0, 0x3A},     // F1
    {"color_green", 0, 0x3B},   // F2
    {"color_yellow", 0, 0x3C},  // F3
    {"color_blue", 0, 0x3D},    // F4
    // The keypad, as plain keyboard digits — what a TV wants for direct channel
    // entry and what a PC reads as typing a number. There is no consumer usage
    // for these; the keyboard row is the whole mechanism, so a host that takes
    // digits at all takes these.
    {"num1", 0, 0x1E}, {"num2", 0, 0x1F}, {"num3", 0, 0x20},
    {"num4", 0, 0x21}, {"num5", 0, 0x22}, {"num6", 0, 0x23},
    {"num7", 0, 0x24}, {"num8", 0, 0x25}, {"num9", 0, 0x26},
    {"num0", 0, 0x27},
    {"backspace", 0, 0x2A},     // fixing a digit or a TV search box
    {"caps_lock", 0, 0x39},     // a tap toggles it; caps_lock:on / :off look at the host first
};

bool EspidfBleKeyboard::execute_remote_action_(const std::string &action) {
    for (const auto &e : NAMED_CONSUMERS) {
        if (action == e.name) { send_consumer(e.usage); return true; }
    }
    for (const auto &e : NAMED_COMBOS) {
        if (action == e.name) { send_key_combo(e.modifier, e.keycode); return true; }
    }
    // Spare buttons: a name to hang a per-host override on, and nothing else.
    // They exist because a remote layout often needs a key this device has no
    // business guessing a HID code for — an app launcher, a set-top box's
    // "input", a vendor's own menu. Overrides resolve before this function, so
    // reaching here means the button is genuinely unmapped on this host. That
    // is a normal state, not a fault, hence the hint rather than a warning.
    if (is_spare_action(action)) {
        ESP_LOGI(TAG, "%s has no Host Action on host %u",
                 action.c_str(), (unsigned) active_slot_);
        return true;  // handled: swallow it, so it can't fall through to "unknown action"
    }
    return false;
}

// Cycles exactly as the Lovelace cards do: plain wrap-around over every
// configured slot, empty ones included (landing on an empty slot advertises for
// new pairing, same as switch_host:N). The >1 test guards the modulo and stops a
// one-slot config from "switching" to the slot it is already on — with no host
// connected, switch_host() would restart its advertising for nothing.
void EspidfBleKeyboard::cycle_host_(int delta) {
    if (host_slots_ > 1)
        switch_host((uint8_t) ((active_slot_ + host_slots_ + delta) % host_slots_), true);
}

// Where the keyboard was before the last switch. Pressed again it goes back
// again, so two hosts can be toggled.
void EspidfBleKeyboard::return_to_last_host_() {
    if (back_stays_) {
        back_stays_ = false;
        ESP_LOGD(TAG, "Back: slot %u was already active",
                 (unsigned) active_slot_);
    } else if (previous_slot_ >= 0 && previous_slot_ < host_slots_ && previous_slot_ != (int8_t) active_slot_) {
        switch_host((uint8_t) previous_slot_, true);
    } else {
        ESP_LOGW(TAG, "No earlier host to return to");
    }
    if (timer_left_ctx_ == (int8_t) active_slot_) timer_left_ctx_ = -1;   // a timer's visit is over
    if (page_left_ctx_ == (int8_t) active_slot_) page_left_ctx_ = -1;     // and a page's
}

// "spare" followed by 1..MAX_SPARES. A rule rather than a table so the count is
// one constant to change — and it parses the number rather than testing a single
// digit, which stopped working the moment MAX_SPARES went past nine.
bool EspidfBleKeyboard::is_spare_action(const std::string &action) {
    if (action.size() < 6 || action.size() > 7) return false;
    if (action.compare(0, 5, "spare") != 0) return false;
    int n = 0;
    for (size_t i = 5; i < action.size(); i++) {
        if (action[i] < '0' || action[i] > '9') return false;
        n = n * 10 + (action[i] - '0');
    }
    return n >= 1 && n <= MAX_SPARES;
}

// Splits "host_action:<slot>:<name>". False for anything malformed — a slot that
// isn't all digits (so "abc" is refused rather than read as slot 0) or no name —
// which the callers report rather than guess at. The range check against the
// configured slots is theirs, since this has no instance to ask.
static bool split_host_action(const std::string &action, int &slot, std::string &name) {
    size_t sep = action.find(':', 12);
    if (sep == std::string::npos || sep == 12 || sep - 12 > 2 || sep + 1 >= action.size()) return false;
    slot = 0;
    for (size_t i = 12; i < sep; i++) {
        if (action[i] < '0' || action[i] > '9') return false;
        slot = slot * 10 + (action[i] - '0');
    }
    name = action.substr(sep + 1);
    return true;
}

// Splits "<key>=<number>": a key named as a Host Action is (a-z, 0-9 and _ —
// a Host Action's name can never hold '=', so there is no mistaking one), and a
// plain number: an optional minus, up to nine digits, up to six after a point.
// Nothing else gets through, so a value can never carry a second step or slip
// another field into a Home Assistant call.
static bool split_valued(const std::string &action, std::string &name, std::string &value) {
    const size_t eq = action.find('=');
    if (eq == std::string::npos || eq == 0 || eq > 31 || eq + 1 >= action.size()) return false;
    for (size_t i = 0; i < eq; i++) {
        const char c = action[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return false;
    }
    size_t i = eq + 1, digits = 0, frac = 0;
    if (action[i] == '-') i++;
    for (; i < action.size() && action[i] >= '0' && action[i] <= '9'; i++) digits++;
    if (i < action.size() && action[i] == '.') {
        for (i++; i < action.size() && action[i] >= '0' && action[i] <= '9'; i++) frac++;
        if (frac == 0) return false;
    }
    if (i != action.size() || digits == 0 || digits > 9 || frac > 6) return false;
    name = action.substr(0, eq);
    value = action.substr(eq + 1);
    return true;
}

// A key pressed with a value is still that key, for the panels that name the
// last one. Out of line so its strings stay off execute_action's own frame,
// which every level of a chain pays for.
__attribute__((noinline)) static void drop_value(std::string &pressed) {
    std::string name, value;
    if (split_valued(pressed, name, value)) pressed = name;
}

// "<key>=<number>" — how a remote-style pot or slider hands a level over
// in one go: Home Assistant gets brightness_pct=40 in one call instead of a run
// of steps. The key's Host Action on `slot` runs with every {value} in it
// replaced by the number; split_valued has already made sure the number is
// nothing else. Where a press of the key would run its Host Action, and nowhere
// else: in a Host Action's own body, a spare's only (key_here_).
bool EspidfBleKeyboard::run_valued_(int slot, const std::string &action) {
    std::string name, value, body;
    if (!split_valued(action, name, value)) return false;
    KeyRun run;
    if (!key_here_(slot, name, body, run)) {
        if (override_depth_ == 0 || is_spare_key_(name))
            ESP_LOGW(TAG, "%s: no Host Action for %s on this host", action.c_str(), name.c_str());
        else
            ESP_LOGW(TAG, "%s: in a Host Action only a spare key takes a value", action.c_str());
        return true;
    }
    // A copy, so the stored action stays as written.
    for (size_t at = body.find("{value}"); at != std::string::npos; at = body.find("{value}", at + value.size()))
        body.replace(at, 7, value);
    run_key_(run, body);
    return true;
}

// Hold whatever `action` resolves to, instead of tapping it.
//
// Deliberately a separate dispatcher rather than a "hold mode" flag threaded
// through execute_action(): that one recurses through repeat:, alternate: and
// the '|' split, and a sequence has no single key to leave down. Only actions
// that map to one report can be held, and the caller runs the rest normally.
bool EspidfBleKeyboard::hold_action(const std::string &action) {
    // A sequence has no single key to leave down. Caught before the parsing
    // below, which would otherwise match the first step and quietly drop the
    // rest — better to hand the whole thing back and let it run once.
    if (action.find('|') != std::string::npos) return false;

    // Another host's Host Action for this key, as in execute_action(): held from
    // that slot's override when it has one, otherwise held as an ordinary key.
    if (action.rfind("host_action:", 0) == 0) {
        int slot = 0;
        std::string name, body;
        if (!split_host_action(action, slot, name) || slot >= host_slots_) return false;
        if (held_body_(slot, name, body)) {
            const uint8_t depth = override_depth_;
            override_depth_ = MAX_KEY_DEPTH;   // no further: held_body_ has followed it to its end
            bool held = hold_action(body);
            override_depth_ = depth;
            return held;
        }
        return hold_action(name);
    }

    // Parametric forms first and overrides after, the same order execute_action
    // uses — so `combo:` and `consumer:` always mean exactly what they say and
    // only bare names are remappable.
    int a = 0, b = 0;
    if (sscanf(action.c_str(), "combo:%i:%i", &a, &b) == 2) {
        key_hold((uint8_t) a, (uint8_t) b);
        return true;
    }
    if (sscanf(action.c_str(), "key_hold:%i:%i", &a, &b) == 2) {
        key_hold((uint8_t) a, (uint8_t) b);
        return true;
    }
    if (sscanf(action.c_str(), "consumer:%i", &a) == 1 ||
        sscanf(action.c_str(), "consumer_hold:%i", &a) == 1) {
        consumer_hold((uint16_t) a);
        return true;
    }
    // Hold a character rather than type it, resolved through the active layout —
    // which key produces it is the layout's business, and only this side knows.
    // hold_char refuses anything with no single key to leave down: a character
    // the layout cannot type, a dead-key compose (two strokes), and by way of
    // decode_utf8_ a body of more than one character. Every refusal comes back
    // here as false, and the caller types it once instead.
    if (action.rfind("string:", 0) == 0) return hold_char(action.substr(7));
    if (sscanf(action.c_str(), "mouse_click:%i", &a) == 1 ||
        sscanf(action.c_str(), "mouse_hold:%i", &a) == 1) {
        send_mouse_click_start((uint8_t) a);
        return true;
    }
    // Per-host override, so holding `record` on a Windows slot holds whatever
    // that slot remapped it to. Where execute_action() would run it, and only
    // there: an override naming itself, or a pair naming each other, resolves to
    // the built-in rather than recursing.
    {
        std::string body;
        if (held_body_(-1, action, body)) {
            const uint8_t depth = override_depth_;
            override_depth_ = MAX_KEY_DEPTH;
            bool held = hold_action(body);
            override_depth_ = depth;
            return held;
        }
    }

    if (action == "left_click")   { send_mouse_click_start(0x01); return true; }
    if (action == "right_click")  { send_mouse_click_start(0x02); return true; }
    if (action == "middle_click") { send_mouse_click_start(0x04); return true; }

    for (const auto &e : NAMED_CONSUMERS) {
        if (action == e.name) { consumer_hold(e.usage); return true; }
    }
    for (const auto &e : NAMED_COMBOS) {
        if (action == e.name) { key_hold(e.modifier, e.keycode); return true; }
    }
    return false;
}
void EspidfBleKeyboard::send_volume_up()         { send_consumer(0x00E9); }
void EspidfBleKeyboard::send_volume_down()       { send_consumer(0x00EA); }
void EspidfBleKeyboard::send_mute()              { send_consumer(0x00E2); }

esp_err_t EspidfBleKeyboard::send_mouse_report_(uint8_t buttons, int8_t x, int8_t y, int8_t wheel) {
    uint8_t report[4] = {buttons, static_cast<uint8_t>(x), static_cast<uint8_t>(y), static_cast<uint8_t>(wheel)};
#ifdef USE_BLE_KB_USB
    if (usb_linked_.load()) return usb_send_(USB_POINTER, 0, report, sizeof(report));
#endif
    const esp_err_t ret =
        esp_ble_gatts_send_indicate(s_gatts_if, conn_id_, s_mouse_report_handle, sizeof(report), report, false);
    if (ret == ESP_OK) esp_ble_gatts_set_attr_value(s_mouse_report_handle, sizeof(report), report);
    return ret;
}

// Motion added to what is waiting, held to a sum a few reports can carry: a link
// stalled for seconds while a drag went on would otherwise fling the pointer
// when it came back.
static void add_mouse_motion(std::atomic<int32_t> &acc, int32_t v) {
    static const int32_t MOST = 1024;
    int32_t cur = acc.load();
    int32_t next;
    do {
        next = cur + v;
        if (next > MOST) next = MOST;
        else if (next < -MOST) next = -MOST;
    } while (!acc.compare_exchange_weak(cur, next));
}

// Up to ±127 of what an accumulator holds, taken out of it — the most one report
// carries. Lock-free: whichever task gets there takes it.
static int32_t take_mouse_step(std::atomic<int32_t> &acc) {
    int32_t cur = acc.load();
    while (true) {
        const int32_t step = cur > 127 ? 127 : (cur < -127 ? -127 : cur);
        if (step == 0 || acc.compare_exchange_weak(cur, cur - step)) return step;
    }
}

// Like the typing's tx_clear_, with room for a little more: a move goes straight
// out while at most two reports are still waiting, which is where a link that
// keeps up always is, so the pointer feels the same. Behind that, moves merge
// until the link catches up, rather than each holding a 530-byte message in the
// stack. The same fallbacks for a count that never comes back.
bool EspidfBleKeyboard::mouse_room_ok_(uint32_t now) {
    const uint16_t room = tx_room_();
    const uint32_t waited = mouse_wait_ms_ == 0 ? 0 : now - mouse_wait_ms_;
    if (tx_room_max_ == 0 || (room >= 1 && (room + 2 >= tx_room_max_ || waited > 500)) || waited > 3000) {
        mouse_wait_ms_ = 0;
        return true;
    }
    if (mouse_wait_ms_ == 0) mouse_wait_ms_ = now;
    return false;
}

void EspidfBleKeyboard::flush_mouse_(bool force) {
    if (!is_connected_) return;
    const uint32_t now = millis();
    // A large sum goes out in steps of what one report carries, a few a call;
    // anything left waits for the next.
    for (int i = 0; i < 4; i++) {
        if (pend_dx_.load() == 0 && pend_dy_.load() == 0 && pend_wheel_.load() == 0) return;
        if (!force && !mouse_room_ok_(now)) return;
        const int32_t dx = take_mouse_step(pend_dx_), dy = take_mouse_step(pend_dy_), w = take_mouse_step(pend_wheel_);
        if (dx == 0 && dy == 0 && w == 0) return;   // another task sent it
        if (send_mouse_report_(held_mouse_buttons_, (int8_t) dx, (int8_t) dy, (int8_t) w) != ESP_OK) {
            // Refused: kept for the next try rather than lost.
            pend_dx_.fetch_add(dx);
            pend_dy_.fetch_add(dy);
            pend_wheel_.fetch_add(w);
            return;
        }
    }
}

void EspidfBleKeyboard::wait_tx_room_(uint32_t ms) {
    sleep_ms_(ms);
    for (uint32_t waited = 0; waited < 500 && is_connected_; waited += 5) {
        const uint16_t room = tx_room_();
        if (tx_room_max_ == 0 || (room >= 1 && room + 2 >= tx_room_max_)) return;
        sleep_ms_(5);
    }
}

void EspidfBleKeyboard::send_mouse_click_start(uint8_t buttons) {
    if (!is_connected_) return;
    uint32_t now = millis();
    if (buttons == last_mouse_click_ && (now - last_mouse_click_ms_) < 30) {
        ESP_LOGD(TAG, "send_mouse_click dedup: 0x%02X after %ums", buttons, (unsigned) (now - last_mouse_click_ms_));
        return;
    }
    last_mouse_click_ = buttons;
    last_mouse_click_ms_ = now;
    // Starts the max_key_hold_ms clock like key_hold does. Without it a drag —
    // which has_held() counts — would be measured against a stale timestamp and
    // released the moment the guard next ran.
    if (!has_held()) hold_start_ms_ = now;
    // Motion still waiting lands first, so the click is where the pointer was taken.
    flush_mouse_(true);
    held_mouse_buttons_ = buttons;
    send_mouse_report_(buttons, 0, 0, 0);
    ESP_LOGI(TAG, "Mouse click start sent: buttons=0x%02X", buttons);
}

void EspidfBleKeyboard::send_mouse_click_release() {
    if (!is_connected_) return;
    flush_mouse_(true);   // the end of a drag lands before the button comes up
    held_mouse_buttons_ = 0;
    send_mouse_report_(0, 0, 0, 0);
    ESP_LOGI(TAG, "Mouse click release sent");
}

void EspidfBleKeyboard::send_mouse_click(uint8_t buttons) {
    send_mouse_click_start(buttons);
    vTaskDelay(pdMS_TO_TICKS(50));
    send_mouse_click_release();
}

// Moves/scrolls are a single report each — no delay, no trailing idle report.
// Relative reports need no "release" (hosts don't dedupe them; only absolute
// reports get deduped), and blocking here stalls the web server's HTTP task,
// which is the touchpad hot path.
void EspidfBleKeyboard::send_mouse_move(int8_t x, int8_t y) {
    if (!is_connected_) return;
    add_mouse_motion(pend_dx_, x);
    add_mouse_motion(pend_dy_, y);
    flush_mouse_();
    ESP_LOGV(TAG, "Mouse move: x=%d y=%d", x, y);
}

void EspidfBleKeyboard::send_mouse_scroll(int8_t wheel) {
    if (!is_connected_) return;
    add_mouse_motion(pend_wheel_, wheel);
    flush_mouse_();
    ESP_LOGV(TAG, "Mouse scroll: wheel=%d", wheel);
}

#ifdef USE_BLE_KB_REMOTE_CODES
// The host's TV has its own remote's report in place of the absolute mouse's, and would
// take a position for a button.
bool EspidfBleKeyboard::no_abs_mouse_() const {
    if (remote_codes_of(link_slot_.load()) == nullptr) return false;
    ESP_LOGW(TAG, "No absolute mouse on this host: its remote_codes: take the place of that");
    return true;
}

esp_err_t EspidfBleKeyboard::send_remote_report_(const uint8_t *data, uint8_t len) {
    return esp_ble_gatts_send_indicate(s_gatts_if, conn_id_, s_abs_mouse_report_handle, len, const_cast<uint8_t *>(data), false);
}

#endif
void EspidfBleKeyboard::send_mouse_move_abs(uint16_t x, uint16_t y, uint8_t buttons) {
    if (!is_connected_) return;
#ifdef USE_BLE_KB_REMOTE_CODES
    if (no_abs_mouse_()) return;
#endif
    if (x > 0x7FFF) x = 0x7FFF;
    if (y > 0x7FFF) y = 0x7FFF;
    // Report ID 5 layout: [buttons, X_lo, X_hi, Y_lo, Y_hi]. No zero-release —
    // a zeroed absolute report would snap the cursor to the top-left corner.
    uint8_t report[5] = {buttons,
                         static_cast<uint8_t>(x & 0xFF), static_cast<uint8_t>(x >> 8),
                         static_cast<uint8_t>(y & 0xFF), static_cast<uint8_t>(y >> 8)};
#ifdef USE_BLE_KB_USB
    if (usb_linked_.load()) {
        usb_send_(USB_EXTRA, 5, report, 5);
        if (buttons != 0) {
            vTaskDelay(pdMS_TO_TICKS(50));
            const uint8_t release[5] = {0, report[1], report[2], report[3], report[4]};
            usb_send_(USB_EXTRA, 5, release, 5);
        }
        cur_abs_x_ = x;
        cur_abs_y_ = y;
        ESP_LOGD(TAG, "Mouse abs move sent: x=%u y=%u buttons=0x%02X", x, y, buttons);
        return;
    }
#endif
    esp_ble_gatts_send_indicate(s_gatts_if, conn_id_, s_abs_mouse_report_handle, 5, report, false);
    esp_ble_gatts_set_attr_value(s_abs_mouse_report_handle, 5, report);
    if (buttons != 0) {
        // Click-at-position: release the button while staying at the same coords.
        vTaskDelay(pdMS_TO_TICKS(50));
        uint8_t release[5] = {0, report[1], report[2], report[3], report[4]};
        esp_ble_gatts_send_indicate(s_gatts_if, conn_id_, s_abs_mouse_report_handle, 5, release, false);
        esp_ble_gatts_set_attr_value(s_abs_mouse_report_handle, 5, release);
    }
    // Remember where WE put the cursor (for save/restore). Note: this is only the
    // device-commanded position; HID can't read the host's real cursor.
    cur_abs_x_ = x;
    cur_abs_y_ = y;
    ESP_LOGD(TAG, "Mouse abs move sent: x=%u y=%u buttons=0x%02X", x, y, buttons);
}

#ifdef USE_BLE_KB_GOTO_ROUTE
// send_mouse_goto's runs from the primary's top-left (`mid` pixels down, across, then up
// or down), for a desktop where they would leave the monitors the YAML lists: Windows
// stops the cursor at an edge with no monitor beyond it, and what is sent after that
// starts from there. This way keeps to the monitors, crossing from one to the next in the
// middle of where they meet. False, with nothing sent, when those runs keep to them too,
// or when nothing joins the target's monitor to the primary.
__attribute__((noinline)) bool EspidfBleKeyboard::goto_by_monitors_(int32_t x, int32_t y, int32_t mid) {
    const std::vector<MonitorRect> *mons = &monitors_;
#ifdef USE_BLE_KB_HOST_MONITORS
    const HostScreen *own = active_host_screen();
    if (own != nullptr) mons = &own->mons;
#endif
    // Counted from the primary, as Windows does; the YAML counts from the desktop's corner.
    const MonitorRect *home = nullptr;
    for (const auto &m : *mons) {
        if (m.primary && home == nullptr) home = &m;
    }
    if (home == nullptr || mons->size() > GOTO_MAX_SCREENS) return false;
    GotoScreen s[GOTO_MAX_SCREENS];
    uint8_t n = 0;
    for (const auto &m : *mons) {
        const int32_t left = m.x - home->x, top = m.y - home->y;
        if (std::abs(left) > 32767 || std::abs(top) > 32767 || m.width > 32767 || m.height > 32767) return false;
        s[n++] = {(int16_t) left, (int16_t) top, (int16_t) m.width, (int16_t) m.height, m.primary};
    }
    if (goto_clear(s, n, {0, 0}, {0, mid}) && goto_clear(s, n, {0, mid}, {x, mid}) && goto_clear(s, n, {x, mid}, {x, y}))
        return false;
    GotoPoint way[GOTO_MAX_POINTS];
    const uint8_t k = goto_way(s, n, {0, 0}, {x, y}, false, way);
    if (k == 0) return false;
    ESP_LOGI(TAG, "Mouse goto: over the monitors, in %u runs", (unsigned) k);
    int32_t at_x = 0, at_y = 0;
    for (uint8_t i = 0; i < k; i++) {
        // Counted from the corner, so the roundings don't add up.
        const int32_t to_x = (int32_t) lroundf((float) way[i].x * goto_scale_x_);
        const int32_t to_y = (int32_t) lroundf((float) way[i].y * goto_scale_y_);
        while (at_x != to_x || at_y != to_y) {
            const int32_t sx = goto_within(to_x - at_x, -127, 127), sy = goto_within(to_y - at_y, -127, 127);
            send_mouse_report_(held_mouse_buttons_, static_cast<int8_t>(sx), static_cast<int8_t>(sy), 0);
            at_x += sx;
            at_y += sy;
            wait_tx_room_(8);
        }
    }
    // The settle nudge, as below.
    send_mouse_report_(held_mouse_buttons_, 1, 0, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    send_mouse_report_(held_mouse_buttons_, -1, 0, 0);
    return true;
}

#endif
void EspidfBleKeyboard::send_mouse_goto(int32_t x, int32_t y) {
    if (!is_connected_) return;
#ifdef USE_BLE_KB_REMOTE_CODES
    if (no_abs_mouse_()) return;  // its moves are counted from where that one puts the cursor
#endif
    // Clamp to a sane virtual-desktop range to avoid runaway stepping.
    if (x < -32000) x = -32000; else if (x > 32000) x = 32000;
    if (y < -32000) y = -32000; else if (y > 32000) y = 32000;
    last_goto_x_ = x;
    last_goto_y_ = y;
    // Motion an interactive move left waiting would land in the middle of the steps.
    drop_mouse_motion_();
#ifdef USE_BLE_KB_PC_HELPER
    // With the PC Helper heard, straight there from where the cursor really is.
    if (pc_helper_goto_(x, y)) return;
#endif
    // 1) Anchor at ~the desktop origin (primary monitor top-left = Windows 0,0),
    //    which the absolute pointer reliably reaches. Two sends, for two reasons:
    //    (a) hosts ignore an absolute report IDENTICAL to the previous one (the
    //    prior goto also ended near the origin); and (b) Windows ignores an
    //    ALL-ZERO absolute report entirely — so home to (1,1) (a fraction of a
    //    pixel from the corner), not (0,0). Without this the cursor wouldn't
    //    re-home and the relative steps would pile on from the last position,
    //    drifting toward a corner.
    send_mouse_move_abs(64, 64);
    vTaskDelay(pdMS_TO_TICKS(20));
    send_mouse_move_abs(1, 1);
    vTaskDelay(pdMS_TO_TICKS(40));
    // 2) Step there relatively in <=127px chunks. Relative movement crosses
    //    monitor boundaries, so this reaches any monitor (incl. negative coords).
    //    Apply the calibration scale to compensate the host's pointer-speed/DPI
    //    scaling (e.g. ~0.5 if the cursor otherwise travels twice as far).
    //    Steps carry held_mouse_buttons_ so a click-and-hold drag survives the
    //    goto. The abs homing above must NOT carry it: send_mouse_move_abs
    //    treats nonzero buttons as click-at-position and would release the drag.
    float fx = (float) x * goto_scale_x_, fy = (float) y * goto_scale_y_;
    int32_t dx = (int32_t)(fx < 0 ? fx - 0.5f : fx + 0.5f);
    int32_t dy = (int32_t)(fy < 0 ? fy - 0.5f : fy + 0.5f);
    if (dx < -32000) dx = -32000; else if (dx > 32000) dx = 32000;
    if (dy < -32000) dy = -32000; else if (dy > 32000) dy = 32000;
    // Ground-truth diagnostic: shows the actual scales in effect and the relative
    // distance being sent. If scale != your YAML value, the config isn't reaching
    // the firmware; if relative is right but the cursor overshoots, it's host-side.
    ESP_LOGI(TAG, "Mouse goto: target=(%d,%d) scale=(%.4f,%.4f) relative=(%d,%d)",
             (int) x, (int) y, goto_scale_x_, goto_scale_y_, (int) dx, (int) dy);
#ifdef USE_BLE_KB_HOST_MONITORS
    // A host with a desktop of its own crosses at the middle of its own height.
    // This hides the top-level screen_h_ from the line that uses it below, which
    // is left as it was.
    const HostScreen *own_screen = active_host_screen();
    const uint32_t screen_h_ = own_screen != nullptr ? own_screen->h : this->screen_h_;
#endif
#ifdef USE_BLE_KB_GOTO_ROUTE
    // The three runs below need monitors all along the middle of the desktop. Without
    // them, a way that keeps to the ones there are.
    if (goto_by_monitors_(x, y, (int32_t) (screen_h_ / 2u))) {
#ifdef USE_BLE_KB_PC_HELPER
        pc_helper_finish_goto_(x, y);
#endif
        return;
    }
#endif
    // Decoupled move that still crosses monitors. The cursor homes to the top-left
    // corner, so a straight X run travels along the top edge and sticks at a
    // monitor's top-right corner (can't change screens — the "3839" jam). So:
    //   Phase 1: drop Y to MID-screen   Phase 2: cross X there   Phase 3: Y -> target
    // Y is always moved on its own (never bundled with X), so it doesn't inherit
    // X's diagonal speed — that's what caused the location drift.
    int32_t dmid = (int32_t)((float)(screen_h_ / 2u) * goto_scale_y_ + 0.5f);
    int32_t d = dmid;                       // Phase 1: Y -> mid-screen
    while (d != 0) {
        int32_t s = d > 127 ? 127 : (d < -127 ? -127 : d);
        send_mouse_report_(held_mouse_buttons_, 0, static_cast<int8_t>(s), 0);
        d -= s;
        wait_tx_room_(8);
    }
    d = dx;                                 // Phase 2: X across (mid-screen Y)
    while (d != 0) {
        int32_t s = d > 127 ? 127 : (d < -127 ? -127 : d);
        send_mouse_report_(held_mouse_buttons_, static_cast<int8_t>(s), 0, 0);
        d -= s;
        wait_tx_room_(8);
    }
    d = dy - dmid;                          // Phase 3: Y from mid -> target
    while (d != 0) {
        int32_t s = d > 127 ? 127 : (d < -127 ? -127 : d);
        send_mouse_report_(held_mouse_buttons_, 0, static_cast<int8_t>(s), 0);
        d -= s;
        wait_tx_room_(8);
    }
    // Settle nudge: after a burst of injected moves Windows can leave the cursor
    // sprite visually stale (it only redraws on a "real" mouse event), so it looks
    // like nothing happened until you touch a physical mouse. A +1/-1 wiggle nets
    // ~zero displacement but forces the cursor to redraw at the final spot.
    send_mouse_report_(held_mouse_buttons_, 1, 0, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    send_mouse_report_(held_mouse_buttons_, -1, 0, 0);
#ifdef USE_BLE_KB_PC_HELPER
    // Where the cursor really landed, corrected onto the target.
    pc_helper_finish_goto_(x, y);
#endif
}

#ifdef USE_BLE_KB_HOST_MONITORS
// mouse_abs_px and mouse_abs_mon on a host whose hosts: entry gives it a desktop
// of its own: execute_action's arithmetic on that host's size and monitors. True
// when the action was one of the two for such a host, done or refused as there;
// false sends it on to execute_action's own. Out of line for the reason
// run_alternate_ gives.
__attribute__((noinline)) bool EspidfBleKeyboard::host_screen_move_(const std::string &action) {
    const HostScreen *own = active_host_screen();
    if (own == nullptr) return false;
    float fx = 0, fy = 0;
    if (action.compare(0, 13, "mouse_abs_px:") == 0) {
        float px = 0, py = 0;
        if (sscanf(action.c_str(), "mouse_abs_px:%f:%f", &px, &py) != 2 || own->w == 0 || own->h == 0)
            return true;
        fx = px / (float) own->w;
        fy = py / (float) own->h;
    } else if (action.compare(0, 14, "mouse_abs_mon:") == 0) {
        int idx = 0; float px = 0, py = 0;
        if (sscanf(action.c_str(), "mouse_abs_mon:%i:%f:%f", &idx, &px, &py) != 3 ||
            idx < 0 || idx >= (int) own->mons.size() || own->w == 0 || own->h == 0)
            return true;
        const auto &m = own->mons[idx];
        px = px < 0 ? 0 : (px > 100 ? 100 : px);
        py = py < 0 ? 0 : (py > 100 ? 100 : py);
        fx = (m.x + px / 100.0f * m.width) / (float) own->w;
        fy = (m.y + py / 100.0f * m.height) / (float) own->h;
    } else {
        return false;
    }
    fx = fx < 0 ? 0 : (fx > 1 ? 1 : fx);
    fy = fy < 0 ? 0 : (fy > 1 ? 1 : fy);
    send_mouse_move_abs((uint16_t)(fx * 32767.0f), (uint16_t)(fy * 32767.0f));
    return true;
}
#endif
// A command typed into Windows' Run dialog. Hibernate and restart go this way
// because Windows acts on no HID usage for either (it ignores System Cold and
// Warm Restart).
void EspidfBleKeyboard::run_dialog_(const char *command) {
    if (!is_connected_) return;
    // Win+R is a single blocking key combo (no watchdog risk).
    send_key_combo(0x08, 0x15);
    vTaskDelay(pdMS_TO_TICKS(600));
    // Queue the command text + Enter through the non-blocking state machine.
    send_string(command);
}

void EspidfBleKeyboard::send_hibernate() { run_dialog_("shutdown /h\n"); }

// At once, but not forced: an app with unsaved work still gets to ask.
void EspidfBleKeyboard::send_restart() { run_dialog_("shutdown /r /t 0\n"); }

// ── Centralized action executor ──────────────────────────────────

// Split out of execute_action, and never inlined back into it. That function
// recurses up to MAX_ACTION_DEPTH deep, and a frame reserves the locals of every
// branch it contains — so a vector of branch strings declared here used to cost
// its space on every nested frame, including ones that only send a keycode.
// Measured on device: ~700 bytes a frame, 484 bytes of the web task's 4352 left
// at four deep. Each heavy branch now pays only where it is actually taken.
__attribute__((noinline)) void EspidfBleKeyboard::run_alternate_(const std::string &body) {
        // Branches are separated by '||'. A single '|' keeps its usual meaning
        // of "next step", so each branch can be a whole sequence — a power-off
        // that needs "code, wait, confirm" is one branch, not three presses.
        std::vector<std::string> branches;
        size_t start = 0;
        while (true) {
            size_t sep = body.find("||", start);
            std::string branch = (sep == std::string::npos) ? body.substr(start)
                                                            : body.substr(start, sep - start);
            while (!branch.empty() && branch.front() == ' ') branch.erase(branch.begin());
            while (!branch.empty() && branch.back() == ' ') branch.pop_back();
            if (!branch.empty()) branches.push_back(branch);
            if (sep == std::string::npos) break;
            start = sep + 2;
        }
        if (branches.empty()) return;

        uint8_t idx = 0;
        {
            LockGuard guard(shared_lock_);
            auto it = alternate_index_.find(body);
            if (it != alternate_index_.end()) {
                idx = it->second;
                it->second = (uint8_t) ((idx + 1) % branches.size());
            } else if (alternate_index_.size() < MAX_ALTERNATE_COUNTERS) {
                alternate_index_[body] = (uint8_t) (1 % branches.size());
            }
        }
        // Past the cap the counter simply isn't tracked and branch 0 runs every
        // time — a bounded map matters more than toggling an unbounded number
        // of distinct sequences.
        //
        // Recursing into execute_action means a branch is a normal action
        // string: multi-step, repeat:, delays, everything.
        execute_action(branches[idx % branches.size()]);
        }

// Not inlined, for the reason run_alternate_ gives.
__attribute__((noinline)) void EspidfBleKeyboard::run_if_(const std::string &action) {
        size_t colon = action.find(':', 3);
        if (colon == std::string::npos) return;
        const std::string key = action.substr(3, colon - 3);
        const std::string body = action.substr(colon + 1);

        std::vector<std::string> branches;
        size_t start = 0;
        while (true) {
            size_t sep = body.find("||", start);
            std::string branch = (sep == std::string::npos) ? body.substr(start)
                                                            : body.substr(start, sep - start);
            while (!branch.empty() && branch.front() == ' ') branch.erase(branch.begin());
            while (!branch.empty() && branch.back() == ' ') branch.pop_back();
            branches.push_back(branch);
            if (sep == std::string::npos) break;
            start = sep + 2;
        }

        bool on = false;
        if (!source_bool(key, on)) {
            // No such source, or none heard from yet. Deliberately does nothing:
            // the off-branch of a power button sends Wake-on-LAN, and guessing
            // "off" every time the device reboots before Home Assistant connects
            // would send it for no reason. Debug, not warn — this is per press.
            ESP_LOGD(TAG, "if:%s has no state yet; doing nothing", key.c_str());
            return;
        }
        const size_t want = on ? 0 : 1;
        // One branch means "when on, otherwise nothing".
        if (want < branches.size() && !branches[want].empty())
            execute_action(branches[want]);
        return;
    }

// How long ago, for a log line: "3h12m", "45m", "20s".
static std::string once_ago(uint64_t ms) {
    char buf[24];
    const uint64_t s = ms / 1000;
    if (s >= 3600) snprintf(buf, sizeof(buf), "%uh%02um", (unsigned) (s / 3600), (unsigned) (s % 3600 / 60));
    else if (s >= 60) snprintf(buf, sizeof(buf), "%um", (unsigned) (s / 60));
    else snprintf(buf, sizeof(buf), "%us", (unsigned) s);
    return buf;
}

// once:<time>:[<source>:]<action>, or once:<source>:<action> with no time (only
// a switch-on makes it due) — a step run only when it is due: <time> since
// it last ran, or its source switched on since. For a key that is only wanted
// now and then, such as the OK that picks a profile in an app that asks only
// after a while or a restart of the TV: pressed when nothing is asking, it would
// press whatever the screen has highlighted. A restart of this keyboard counts
// as a run (OnceRec), and every decision is logged, as a skip is otherwise a
// mystery. Not inlined, for the reason run_alternate_ gives.
__attribute__((noinline)) void EspidfBleKeyboard::run_once_(const std::string &step) {
    uint32_t period = 0;
    std::string source, todo;
    std::string group;
    if (!split_once(step.substr(5), [this](const std::string &key) { return flag_source_(key) != nullptr; },
                    period, source, group) ||
        !once_unwrap(group, todo)) {
        ESP_LOGW(TAG, "%s: once:<time>:[<source>:]<action> or once:<source>:<action> — a time such as 20h, a "
                      "binary-sensor source or both, then one step or (steps | in | brackets)", step.c_str());
        return;
    }
    const Source *src = source.empty() ? nullptr : flag_source_(source);
    const uint32_t ons = src != nullptr ? src->ons : 0;
    const uint64_t now = (uint64_t) (esp_timer_get_time() / 1000);
    // Looked up and marked as run in one go: two tasks at this step at once must
    // not both find it due.
    OnceRec was;
    bool known, due, kept = true;
    {
        LockGuard guard(shared_lock_);
        auto it = once_ran_.find(step);
        known = it != once_ran_.end();
        if (known) was = it->second;
        due = once_due(was, now, period, src != nullptr, ons);
        if (due) {
            if (known) it->second = {now, ons};
            else if (once_ran_.size() < MAX_ONCE_GATES) once_ran_[step] = {now, ons};
            else kept = false;
        }
    }
    if (!due) {
        const std::string ago = once_ago(now - was.ran_ms);
        ESP_LOGI(TAG, "%s skipped: %s %s ago%s%s%s", step.c_str(), known ? "ran" : "the keyboard restarted",
                 ago.c_str(), src != nullptr ? ", " : "", source.c_str(), src != nullptr ? " not switched on since" : "");
        return;
    }
    if (!kept) {
        ESP_LOGW(TAG, "More than %u once: steps: %s is not remembered, so it runs whenever it is due from boot",
                 (unsigned) MAX_ONCE_GATES, step.c_str());
    }
    ESP_LOGI(TAG, "%s: due, running %s", step.c_str(), todo.c_str());
    execute_action(todo);
}

// Blocks the calling task until the active slot's host is connected and ready
// for keys, or `timeout_ms` passes. Ready means the link was made for the active
// slot and is encrypted, or the host has subscribed to reports. It is not
// is_connected_: switch_host() closes the old link asynchronously, so for a
// moment after a switch the previous host still reads as connected — and a wait
// that trusted that would let the next keys go to the wrong machine.
//
// On timeout the macro carries on, so a switch_host:back at its end still
// brings the keyboard home. Both readiness flags are written on the Bluetooth
// task, so this works on the action task and, for the YAML run_action that runs
// inline, on the loop too — where the watchdog is fed while it waits.
// Connected on the link made for the active slot, and able to take keys: either
// encrypted, or already subscribed to a report. Here rather than in the header
// because the subscription flags are this file's.
bool EspidfBleKeyboard::host_ready_() const {
#ifdef USE_BLE_KB_USB
    // The PC has set the port up, which is what subscribing is to a Bluetooth host.
    if (usb_linked_.load()) return link_slot_.load() == (int8_t) active_slot_;
#endif
    return is_connected_ && link_slot_.load() == (int8_t) active_slot_ &&
           (link_secure_.load() || ((report_ccc_val | boot_kb_in_ccc_val | consumer_ccc_val) & 0x0001));
}

// A slot's on-connect action runs once its host has been ready for 400 ms — the
// settle wait:connected gives, since keys sent before a host subscribes are
// lost. It goes through the action queue, never here: a delay: in it would
// stall the loop. Skipped while an action chain is running, because a macro
// visiting a host has its own plan for it, and for 30 s after the slot last ran
// it, so two hosts whose actions switch to each other, or one that reconnects
// its own host, stop after one round.
void EspidfBleKeyboard::check_on_connect_() {
    if (!host_ready_()) {
        ready_since_ms_ = 0;
        on_connect_checked_ = false;
        return;
    }
    if (on_connect_checked_) return;
    const uint32_t now = millis();
    if (ready_since_ms_ == 0) {
        ready_since_ms_ = now | 1;
        return;
    }
    if (now - ready_since_ms_ < 400) return;
    on_connect_checked_ = true;
    const uint8_t slot = active_slot_;
#ifdef USE_BLE_KB_HOST_EVENTS
    announce_connect_(slot);  // the YAML on_connect, whatever the action below skips
#endif
    std::string todo;
    {
        LockGuard guard(shared_lock_);
        todo = on_connect_[slot];
    }
    if (todo.empty()) return;
    // Not the slot's own host — a stranger in the moment before it is refused.
#ifdef USE_BLE_KB_USB
    if (!usb_linked_.load())  // the USB port's PC is never a stranger
#endif
    if (find_slot_for_peer(peer_addr_) != (int8_t) slot) return;
    if (style_hold_.load() >= 0) {
        ESP_LOGI(TAG, "Slot %u connected mid-action; on-connect skipped",
                 (unsigned) slot);
        return;
    }
    if (on_connect_ran_ms_[slot] != 0 && now - on_connect_ran_ms_[slot] < 30000) {
        ESP_LOGW(TAG, "Slot %u reconnected within 30 s; on-connect skipped",
                 (unsigned) slot);
        return;
    }
    on_connect_ran_ms_[slot] = now | 1;
    ESP_LOGI(TAG, "Slot %u connected; running on-connect", (unsigned) slot);
    queue_action(todo);
}

bool EspidfBleKeyboard::wait_host_ready_(uint32_t timeout_ms) {
#ifdef USE_BLE_KB_USB
    if (active_slot_ != usb_slot_)  // the USB port connects without a radio
#endif
    if (!slot_broadcasts(active_slot_)) return false;   // nothing will ever connect
    auto ready = [this]() { return host_ready_(); };
    if (ready()) return true;
    const bool on_loop = xTaskGetCurrentTaskHandle() != action_task_;
    const uint32_t start = millis();
    while (millis() - start < timeout_ms) {
        vTaskDelay(pdMS_TO_TICKS(50));
        if (on_loop) App.feed_wdt();
#ifdef USE_BLE_KB_WAKE
        // The host may only be let in once a wake packet's time is up, and with the
        // loop waiting here nothing else sees to that.
        if (xTaskGetCurrentTaskHandle() == loop_task_) wake_poll_();
#endif
        if (stopping_()) return false;   // stop: reached the chain waiting here
        if (ready()) {
            // A host subscribes to its reports straight after encryption, and
            // keys sent in that gap are dropped.
            vTaskDelay(pdMS_TO_TICKS(400));
            ESP_LOGD(TAG, "wait:connected ready after %u ms", (unsigned) (millis() - start));
            return true;
        }
    }
    ESP_LOGW(TAG, "wait:connected timed out after %u ms; continuing", (unsigned) timeout_ms);
    return false;
}

// caps_lock:on|off|toggle. On and off tap Caps Lock only when the host reports
// it the other way, then wait for the host's LED report, so text queued next is
// corrected against the new state rather than the old one. That is the way to
// type lowercase on a Mac, where Shift can't undo Caps Lock. A host that has
// never reported its locks is left alone: a tap would be a guess. Toggle always
// taps, and waits like on and off whenever the host has said where it stands.
void EspidfBleKeyboard::set_caps_lock_(const std::string &how) {
    const int now = host_caps();
    int want;
    if (how == "toggle") {
        if (now < 0) {
            send_key_combo(0, 0x39);
            return;
        }
        want = now ? 0 : 1;
    } else if (how == "on" || how == "off") {
        want = how == "on" ? 1 : 0;
        if (now < 0) {
            ESP_LOGW(TAG, "caps_lock:%s skipped: host hasn't reported Caps Lock", how.c_str());
            return;
        }
        if (now == want) return;
    } else {
        ESP_LOGW(TAG, "caps_lock: takes on, off or toggle — got '%s'", how.c_str());
        return;
    }
    send_key_combo(0, 0x39);
    const bool on_loop = xTaskGetCurrentTaskHandle() != action_task_;
    const uint32_t start = millis();
    while (millis() - start < 500) {
        vTaskDelay(pdMS_TO_TICKS(20));
        if (on_loop) App.feed_wdt();
        if (host_caps() == want) return;
    }
    ESP_LOGW(TAG, "caps_lock:%s not confirmed within 500 ms", how.c_str());
}

// A delay: on the main loop is slept in slices with the watchdog fed between
// them — ten seconds of it in one piece is what rebooted the device from a card
// press, before chains had a task of their own. Anywhere else, one sleep.
void EspidfBleKeyboard::sleep_ms_(uint32_t ms) {
    if (xTaskGetCurrentTaskHandle() != loop_task_) {
        vTaskDelay(pdMS_TO_TICKS(ms));
        return;
    }
    while (ms > 0) {
        const uint32_t slice = ms > 100 ? 100 : ms;
        vTaskDelay(pdMS_TO_TICKS(slice));
        App.feed_wdt();
#ifdef USE_BLE_KB_WAKE
        wake_poll_();  // as in wait_host_ready_()
#endif
        ms -= slice;
    }
}

// Kept out of execute_action's frame, for the reason run_alternate_ gives: the
// step string here is the last of the big locals that every nested frame was
// reserving whether or not it split anything.
__attribute__((noinline)) void EspidfBleKeyboard::run_steps_(const std::string &action) {
    size_t start = 0;
    while (start < action.size()) {
        if (stopping_()) return;   // stop: reached this chain (run_stop_)
        // At the next '|' — or, for a once: step with its action in brackets,
        // the first '|' after the group (once_step_end).
        const size_t end = once_step_end(action, start);
        std::string step = action.substr(start, end - start);
        while (!step.empty() && step.front() == ' ') step.erase(step.begin());
        while (!step.empty() && step.back() == ' ') step.pop_back();
        if (!step.empty()) {
            execute_action(step);
        }
        start = end + 1;
        // Text a step queued is typed before the next step runs. Not in a to: run:
        // its steps are only gathered here, and the keyboard they go to spaces them.
        if (start < action.size() && !redirecting_()) {
            wait_typed_();
            if (step.find("delay:") != 0) vTaskDelay(pdMS_TO_TICKS(50));
        }
    }
}

// ── Timers ───────────────────────────────────────────────────────
// parse_after_time, the time format after: and once: share, is in once_gate.h.

static std::string after_trim(const std::string &s) {
    const size_t b = s.find_first_not_of(' ');
    if (b == std::string::npos) return std::string();
    return s.substr(b, s.find_last_not_of(' ') - b + 1);
}

// after:[<name>:]<time>:<action>, after:<name>:cancel and after:cancel. Checked
// before the '|' split, as repeat: is: the action is the whole rest of the
// string. Nothing runs here — the timer goes in the table and loop() hands it
// to the action queue when it is due.
__attribute__((noinline)) void EspidfBleKeyboard::run_after_(const std::string &action) {
    if (timer_mutex_ == nullptr) return;
    const std::string body = action.substr(6);
    if (after_trim(body) == "cancel") {
        xSemaphoreTake(timer_mutex_, portMAX_DELAY);
        const uint8_t n = timer_count_;
        while (timer_count_ > 0) drop_timer_(timer_count_ - 1);
        xSemaphoreGive(timer_mutex_);
        timers_changed_.store(true);
        ESP_LOGI(TAG, "Timers: %u cancelled", (unsigned) n);
        return;
    }
    // Fields split at ':' — a name if it starts with a letter, the time, then the
    // action, which keeps every ':' of its own.
    size_t colon = body.find(':');
    std::string field = after_trim(body.substr(0, colon));
    std::string name;
    if (!field.empty() && ((field[0] >= 'a' && field[0] <= 'z') || (field[0] >= 'A' && field[0] <= 'Z'))) {
        // A letter, then letters, digits or _, at most 15, any case.
        bool ok = field.size() <= 15;
        for (char c : field) {
            if (c >= 'A' && c <= 'Z') c = (char) (c - 'A' + 'a');
            ok = ok && ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_');
            name += c;
        }
        if (!ok) {
            ESP_LOGW(TAG, "after: bad timer name '%s'",
                     field.c_str());
            return;
        }
        const std::string rest = colon == std::string::npos ? std::string() : after_trim(body.substr(colon + 1));
        if (rest == "cancel") {
            xSemaphoreTake(timer_mutex_, portMAX_DELAY);
            bool found = false;
            for (uint8_t i = 0; i < timer_count_; i++) {
                if (strcmp(timers_[i].name, name.c_str()) != 0) continue;
                drop_timer_(i);
                found = true;
                break;
            }
            xSemaphoreGive(timer_mutex_);
            timers_changed_.store(true);
            if (found) {
                ESP_LOGI(TAG, "Timer '%s' cancelled", name.c_str());
            } else {
                ESP_LOGI(TAG, "No timer '%s' to cancel", name.c_str());
            }
            return;
        }
        // The time is the next field.
        if (colon != std::string::npos) {
            const size_t next = body.find(':', colon + 1);
            field = after_trim(body.substr(colon + 1, next == std::string::npos ? std::string::npos : next - colon - 1));
            colon = next;
        }
    }
    uint32_t ms = 0;
    if (colon == std::string::npos || !parse_after_time(field, ms)) {
        ESP_LOGW(TAG, "after: needs a time (90s, 30m, 1h30m) then an action, got %s", action.c_str());
        return;
    }
    std::string todo = after_trim(body.substr(colon + 1));
    if (todo.empty()) {
        ESP_LOGW(TAG, "after: has no action to run — %s", action.c_str());
        return;
    }
    // The host it runs for: the one whose page the key was on, else the active one.
    int8_t slot = page_slot_ctx_ >= 0 ? page_slot_ctx_ : timer_page_() >= 0 ? timer_page_() : (int8_t) active_slot_;
#ifdef USE_BLE_KB_PEERS
    // A step of a to: run that would have gone to the linked keyboard still goes
    // there when the timer fires, to whichever host that keyboard is on then.
    if (redirecting_()) {
        todo = "to:" + peers_[out_peer_].name + ":" + todo;
        slot = -1;
    }
#endif
    xSemaphoreTake(timer_mutex_, portMAX_DELAY);
    // The same name, or an unnamed timer with the same action and host, is
    // replaced: a second press of "Sleep 30" starts the 30 minutes again.
    int at = -1;
    for (uint8_t i = 0; i < timer_count_ && at < 0; i++) {
        if (name.empty() ? (timers_[i].name[0] == '\0' && timers_[i].slot == slot && timers_[i].action == todo)
                         : strcmp(timers_[i].name, name.c_str()) == 0)
            at = i;
    }
    const bool replaced = at >= 0;
    if (at < 0 && timer_count_ < MAX_TIMERS) at = timer_count_++;
    if (at >= 0) {
        Timer &t = timers_[at];
        snprintf(t.name, sizeof(t.name), "%s", name.c_str());
        t.due_ms = millis() + ms;
        t.slot = slot;
        t.action = todo;
        t.again = false;
    }
    xSemaphoreGive(timer_mutex_);
    if (at < 0) {
        ESP_LOGW(TAG, "Timers: all %u in use; not set: %s", (unsigned) MAX_TIMERS, action.c_str());
        return;
    }
    timers_changed_.store(true);
    ESP_LOGI(TAG, "Timer%s%s %s: %s in %u s, for host %d", name.empty() ? "" : " '",
             name.empty() ? "" : (name + "'").c_str(), replaced ? "restarted" : "set", todo.c_str(),
             (unsigned) (ms / 1000), (int) slot);
}

// again:[<name>:]<time> — the macro this step is in, run again after <time> as if
// it were pressed then: on whichever host is active, not the one it was set on,
// as a macro that visits a host does its own switching. Outside a macro, the
// press its chain started from. A step, not the rest of the string, so it can go
// anywhere: first, and the runs start <time> apart; last, and <time> passes
// between them. Each run sets it again, so it repeats until after:cancel,
// after:<name>:cancel or a restart. A timer in after:'s table, for no host, and
// replaced as after:'s are: by its name, or unnamed by the same action, so the
// macro pressed while it repeats never starts a second round.
__attribute__((noinline)) void EspidfBleKeyboard::run_again_(const std::string &step) {
    if (timer_mutex_ == nullptr) return;
    std::string name;
    uint32_t ms = 0;
    if (!split_again(step.substr(6), name, ms)) {
        ESP_LOGW(TAG, "%s: again:<time> or again:<name>:<time>, with a time such as 30s, 5m or 1h", step.c_str());
        return;
    }
    std::string todo;
    int8_t slot = -1;
    if (again_macro_ != nullptr) {
        todo = "macro:" + *again_macro_;
#ifdef USE_BLE_KB_PEERS
        // In a to: run, as after: sets it: its keys still go to the linked keyboard.
        if (redirecting_()) todo = "to:" + peers_[out_peer_].name + ":" + todo;
#endif
    } else if (again_press_ != nullptr) {
        todo = again_press_action(*again_press_, TIMER_JOB);
        slot = timer_page_ctx_;   // a timer's page, which a press on it names itself
    }
    if (todo.empty()) {
        ESP_LOGW(TAG, "%s: nothing to run again; put it in a macro with the steps it repeats", step.c_str());
        return;
    }
    xSemaphoreTake(timer_mutex_, portMAX_DELAY);
    int at = -1;
    for (uint8_t i = 0; i < timer_count_ && at < 0; i++) {
        if (name.empty() ? (timers_[i].name[0] == '\0' && timers_[i].slot == slot && timers_[i].action == todo)
                         : strcmp(timers_[i].name, name.c_str()) == 0)
            at = i;
    }
    const bool replaced = at >= 0;
    if (at < 0 && timer_count_ < MAX_TIMERS) at = timer_count_++;
    if (at >= 0) {
        Timer &t = timers_[at];
        snprintf(t.name, sizeof(t.name), "%s", name.c_str());
        t.due_ms = millis() + ms;
        t.slot = slot;
        t.action = todo;
        t.again = true;   // a repeat, which stop: ends
    }
    xSemaphoreGive(timer_mutex_);
    if (at < 0) {
        ESP_LOGW(TAG, "Timers: all %u in use; not set: %s", (unsigned) MAX_TIMERS, step.c_str());
        return;
    }
    timers_changed_.store(true);
    ESP_LOGI(TAG, "Again%s%s %s: %s in %u s", name.empty() ? "" : " '", name.empty() ? "" : (name + "'").c_str(),
             replaced ? "restarted" : "set", todo.c_str(), (unsigned) (ms / 1000));
}

// ── stop: ────────────────────────────────────────────────────────
// stop:<macro name> and stop:all. A stop is asked for once, in the book
// (stop_book.h); each chain looks at it between its steps and in its waits
// (stopping_), and ends the frames it reaches. Presses still queued and repeats
// still to come are taken out here, by whoever asks.

// A frame of this task's chain: the chain's own (no name, and the press it began
// with, which may be a macro's text) or a macro's. Its number, for stop_pop_;
// 0xFF when there is no room, which no stop then reaches.
uint8_t EspidfBleKeyboard::stop_push_(const std::string *name, const std::string *press) {
    StopTask &st = stop_task_();
    if (st.depth >= MAX_STOP_FRAMES) return 0xFF;
    if (st.depth == 0) {
        st.cut = -1;
        st.seen = stop_gen_.load();
    }
    st.frames[st.depth] = {name, press, stop_gen_.load()};
    return st.depth++;
}

// The frame is done. If it was the one a stop reached, what called it carries on.
void EspidfBleKeyboard::stop_pop_(uint8_t frame) {
    StopTask &st = stop_task_();
    if (frame == 0xFF || frame >= st.depth) return;
    st.depth = frame;
    if (st.cut >= (int8_t) frame) st.cut = -1;
}

bool EspidfBleKeyboard::stopping_() {
    StopTask &st = stop_task_();
    if (st.cut >= 0) return true;
    const uint32_t g = stop_gen_.load();
    if (g == st.seen) return false;   // nothing asked for since the last look
    st.seen = g;
    if (st.depth == 0 || stop_mutex_ == nullptr) return false;
    int cut = -1;
    std::string by;
    xSemaphoreTake(stop_mutex_, portMAX_DELAY);
    for (uint8_t i = 0; i < st.depth && cut < 0; i++) {
        if (stop_book_.stopped(st.frames[i].name, st.frames[i].press, st.frames[i].gen, TIMER_JOB, &by)) cut = i;
    }
    xSemaphoreGive(stop_mutex_);
    if (cut < 0) return false;
    st.cut = (int8_t) cut;
    if (by == "all") ESP_LOGI(TAG, "Stopped by stop:all");
    else ESP_LOGI(TAG, "Stopped macro '%s'", by.c_str());
    // Nothing it held stays held, and nothing it queued to type goes out.
    release_held();
    drop_typing_("stopped");
    return true;
}

// delay:, as sleep_ms_ but woken by a stop: the action task sleeps on its
// notification, which run_stop_ gives; the loop and the web task in slices.
void EspidfBleKeyboard::stop_sleep_(uint32_t ms) {
    const bool on_action = action_task_ != nullptr && xTaskGetCurrentTaskHandle() == action_task_;
    const uint32_t start = millis();
    while (!stopping_()) {
        const uint32_t done = millis() - start;
        if (done >= ms) return;
        const uint32_t left = ms - done;
        if (on_action) ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(left) > 0 ? pdMS_TO_TICKS(left) : 1);
        else sleep_ms_(left > 100 ? 100 : left);
    }
}

std::string EspidfBleKeyboard::stop_lead_(const std::string &action, int own) {
    if (action.empty()) return std::string();
    if (action[0] == TIMER_JOB) {   // a fired timer: what it runs, for the host it was set on
        const size_t c = action.find(':');
        return c == std::string::npos ? std::string() : stop_lead_(action.substr(c + 1), atoi(action.c_str() + 1));
    }
    if ((unsigned char) action[0] < 0x20) return std::string();   // a job of another kind
    return leading_stop(
        action,
        [this](const std::string &name, std::string &out) { return find_macro_(name, out); },
        [this, own](int slot, const std::string &name, std::string &out, bool nested) {
            if (nested && !is_spare_key_(name)) return false;   // the built-in key, in a Host Action
            if (slot >= 0) return find_override_((uint8_t) slot, name, out);
            // As the key will run (run_timer_job_): on a visit to the timer's own
            // host, or on its slot's page, or as pressed now.
            if (own >= 0 && own < host_slots_) {
                if (find_override_((uint8_t) own, name, out)) return true;
                if (slot_has_host_(own)) return false;
            }
            return find_override_(active_slot_, name, out);
        });
}

// stop:<macro name> or stop:all. In order: the queue, so a press picked up while
// it is gone through still began before the stop and is caught by it; the
// repeats; then the book, which every running chain looks at. The chain that
// asked is never stopped by it, so stop:all | macro:<name> hands over.
__attribute__((noinline)) void EspidfBleKeyboard::run_stop_(const std::string &step) {
    StopTask &st = stop_task_();
    if (st.skip) {   // run already, when its press was queued
        st.skip = false;
        return;
    }
    const std::string name = stop_name_after(step, 5);
    if (name.empty()) {
        ESP_LOGW(TAG, "stop: needs a macro's name, or all");
        return;
    }
    const bool all = name == "all";
    // Its text too: a macro pressed on the web page's macro buttons, or run by
    // its number, runs as that rather than as macro:<name>.
    std::string body;
    if (!all && !find_macro_(name, body))
        ESP_LOGW(TAG, "%s: no macro of that name; stopping what runs it anyway", step.c_str());
    auto its_job = [&](const std::string &j) {
        return job_runs_macro(j, name, TIMER_JOB) || press_is_body(j, body, TIMER_JOB);
    };
    unsigned dropped = 0, repeats = 0;
    if (action_queue_ != nullptr) {
        std::vector<std::string *> keep;
        std::string *job = nullptr;
        while (xQueueReceive(action_queue_, &job, 0) == pdTRUE) {
            if (job == nullptr) continue;
            const bool its = all || its_job(*job) ||
                             (job->size() > 1 && (*job)[0] == STOP_DONE_JOB && its_job(job->substr(1)));
            if (!its) {
                keep.push_back(job);
                continue;
            }
            if ((*job)[0] == SPELL_JOB) skb_job_.store(false);   // so the next text queues one again
            delete job;
            dropped++;
        }
        for (auto *k : keep) {
            if (xQueueSend(action_queue_, &k, 0) != pdTRUE) delete k;   // never: their room was just made
        }
    }
    if (timer_mutex_ != nullptr) {
        xSemaphoreTake(timer_mutex_, portMAX_DELAY);
        for (uint8_t i = 0; i < timer_count_;) {
            if (timers_[i].again && (all || its_job(timers_[i].action))) {
                drop_timer_(i);
                repeats++;
            } else {
                i++;
            }
        }
        xSemaphoreGive(timer_mutex_);
        if (repeats > 0) timers_changed_.store(true);
    }
    if (stop_mutex_ == nullptr) return;
    xSemaphoreTake(stop_mutex_, portMAX_DELAY);
    const uint32_t g = all ? stop_book_.request_all() : stop_book_.request_named(name, press_hash(body, TIMER_JOB));
    xSemaphoreGive(stop_mutex_);
    stop_gen_.store(g);
    for (uint8_t i = 0; i < st.depth; i++) st.frames[i].gen = g;   // not the chain that asked
    st.seen = g;
    // A chain in a delay: on the action task wakes to see it.
    if (action_task_ != nullptr && xTaskGetCurrentTaskHandle() != action_task_) xTaskNotifyGive(action_task_);
    if (all) {
        drop_typing_("stop:all");
        release_held();
        if (skb_mutex_ != nullptr) {
            xSemaphoreTake(skb_mutex_, portMAX_DELAY);
            skb_text_.clear();
            xSemaphoreGive(skb_mutex_);
        }
    }
    ESP_LOGI(TAG, "%s: %u queued press%s dropped, %u repeat%s cancelled; anything running it ends at its next step",
             step.c_str(), dropped, dropped == 1 ? "" : "es", repeats, repeats == 1 ? "" : "s");
}

uint32_t EspidfBleKeyboard::busy() const {
    uint32_t n = chains_running_.load();
    if (action_queue_ != nullptr) n += (uint32_t) uxQueueMessagesWaiting(action_queue_);
    if (type_busy_.load()) n++;
    return n;
}

// Under timer_mutex_: the table stays packed, its last entry taking the gap, and
// the action's memory goes back to the heap.
void EspidfBleKeyboard::drop_timer_(uint8_t i) {
    timer_count_--;
    if (i != timer_count_) timers_[i] = std::move(timers_[timer_count_]);
    std::string().swap(timers_[timer_count_].action);
}

// What @timer shows for the soonest timer: minutes, then seconds in the last one.
// Rounded up, as a TV counts its sleep timer down.
static std::string after_left_text(uint32_t left_ms) {
    char buf[24];
    const uint32_t secs = (left_ms + 999) / 1000;
    if (secs < 60) {
        snprintf(buf, sizeof(buf), "%u s", (unsigned) secs);
    } else {
        const uint32_t mins = (secs + 59) / 60;
        if (mins <= 60) snprintf(buf, sizeof(buf), "%u min", (unsigned) mins);
        else if (mins < 24 * 60 && mins % 60 == 0) snprintf(buf, sizeof(buf), "%u h", (unsigned) (mins / 60));
        else if (mins < 24 * 60) snprintf(buf, sizeof(buf), "%u h %u min", (unsigned) (mins / 60), (unsigned) (mins % 60));
        else if (mins % 1440 / 60 == 0) snprintf(buf, sizeof(buf), "%u d", (unsigned) (mins / 1440));
        else snprintf(buf, sizeof(buf), "%u d %u h", (unsigned) (mins / 1440), (unsigned) (mins % 1440 / 60));
    }
    return buf;
}

// From loop(), connected or not: due timers leave the table for the action queue,
// and @timer follows the soonest one.
void EspidfBleKeyboard::timers_loop_() {
    if (timer_mutex_ == nullptr) return;
    const uint32_t now = millis();
    const bool changed = timers_changed_.exchange(false);
    if (!changed && (timer_count_ == 0 || now - timer_lcd_ms_ < 250)) return;
    if (xSemaphoreTake(timer_mutex_, 0) != pdTRUE) {
        if (changed) timers_changed_.store(true);   // look again next pass
        return;
    }
    timer_lcd_ms_ = now;
    std::string jobs[MAX_TIMERS];
    // What a job doesn't carry, for one the queue has no room for.
    char names[MAX_TIMERS][sizeof(Timer::name)];
    bool agains[MAX_TIMERS];
    uint8_t n_jobs = 0;
    uint32_t soonest = UINT32_MAX;
    for (uint8_t i = 0; i < timer_count_;) {
        Timer &t = timers_[i];
        const int32_t left = (int32_t) (t.due_ms - now);
        if (left > 0) {
            if ((uint32_t) left < soonest) soonest = (uint32_t) left;
            i++;
            continue;
        }
        // A visit to another host waits for a held key to be let go and for
        // typing to finish: switching would drop both.
        const bool visits = t.slot >= 0 && t.slot != (int8_t) active_slot_ && t.slot < (int8_t) host_slots_ &&
                            slot_broadcasts((uint8_t) t.slot);
        if (visits && (has_held() || type_busy_.load())) {
            t.due_ms = now + 1000;
            if (1000 < soonest) soonest = 1000;
            i++;
            continue;
        }
#ifdef USE_BLE_KB_USB
        // The USB port's PC is visited too, though no radio calls it.
        if (t.slot == (int8_t) usb_slot_ && t.slot != (int8_t) active_slot_ && (has_held() || type_busy_.load())) {
            t.due_ms = now + 1000;
            if (1000 < soonest) soonest = 1000;
            i++;
            continue;
        }
#endif
        memcpy(names[n_jobs], t.name, sizeof(t.name));
        agains[n_jobs] = t.again;
        jobs[n_jobs++] = std::string(1, TIMER_JOB) + std::to_string((int) t.slot) + ":" + t.action;
        ESP_LOGI(TAG, "Timer%s%s due: %s", t.name[0] ? " " : "", t.name, t.action.c_str());
        drop_timer_(i);   // its place now holds the last one, looked at next
    }
    xSemaphoreGive(timer_mutex_);
    // Outside the lock: with no action task, queue_action runs the action here,
    // and that may set another timer.
    for (uint8_t j = 0; j < n_jobs; j++) {
        if (queue_action(jobs[j])) continue;
        // Queue full: back into the table to try again in a second.
        const size_t sep = jobs[j].find(':');
        xSemaphoreTake(timer_mutex_, portMAX_DELAY);
        if (timer_count_ < MAX_TIMERS) {
            Timer &t = timers_[timer_count_++];
            memcpy(t.name, names[j], sizeof(t.name));
            t.due_ms = now + 1000;
            t.slot = (int8_t) atoi(jobs[j].c_str() + 1);
            t.action = jobs[j].substr(sep + 1);
            t.again = agains[j];
            if (1000 < soonest) soonest = 1000;
        }
        xSemaphoreGive(timer_mutex_);
    }
    const std::string text = soonest == UINT32_MAX ? std::string() : after_left_text(soonest);
    if (text != timer_lcd_) {
        timer_lcd_ = text;
        pending_lcd_publish_.store(true);
    }
}

// A fired timer, on the action task: its action for the host it was set on. That
// host active, or none: as it is. A slot that never advertises: here, whichever
// host is active, as keys on that slot's page (timer_page_ctx_). Any other host: a
// visit — there and back, as a macro does it — so a monitor's power-off goes to
// the monitor even when the PC is the host by then.
__attribute__((noinline)) void EspidfBleKeyboard::run_timer_job_(const std::string &job) {
    char *end = nullptr;
    const long slot = strtol(job.c_str() + 1, &end, 10);
    if (end == nullptr || *end != ':') return;
    const std::string todo(end + 1);
    const bool known = slot >= 0 && slot < host_slots_;
    if (known && !slot_has_host_(slot)) {
        timer_page_ctx_ = (int8_t) slot;
        timer_left_ctx_ = -1;
        execute_action(todo);
        timer_page_ctx_ = -1;
        return;
    }
    if (!known || slot == active_slot_) {
        execute_action(todo);
        return;
    }
    ESP_LOGI(TAG, "Timer: visiting host %ld for %s", slot, todo.c_str());
    switch_host((uint8_t) slot, true);
    wait_host_ready_(10000);
    execute_action(todo);
    wait_typed_();   // or the switch back drops what it typed
    return_to_last_host_();
}

void EspidfBleKeyboard::append_timers_json(std::string &out) {
    out += "[";
    if (timer_mutex_ != nullptr && xSemaphoreTake(timer_mutex_, pdMS_TO_TICKS(50)) == pdTRUE) {
        const uint32_t now = millis();
        // Soonest first, by picking the smallest left each time — there are at most eight.
        bool done[MAX_TIMERS] = {};
        for (uint8_t k = 0; k < timer_count_; k++) {
            int best = -1;
            for (uint8_t i = 0; i < timer_count_; i++) {
                if (done[i]) continue;
                if (best < 0 || (int32_t) (timers_[i].due_ms - timers_[best].due_ms) < 0) best = i;
            }
            done[best] = true;
            const int32_t left = (int32_t) (timers_[best].due_ms - now);
            char buf[48];
            snprintf(buf, sizeof(buf), "%s[\"%s\",%u,%d]", k ? "," : "", timers_[best].name,
                     (unsigned) (left > 0 ? ((uint32_t) left + 999) / 1000 : 0), (int) timers_[best].slot);
            out += buf;
        }
        xSemaphoreGive(timer_mutex_);
    }
    out += "]";
}

// One line per chain, and only when it ran the stack down far enough to matter.
// Says which task, how deep it went and what was left, so the cost per frame can
// be read off rather than guessed at.
void EspidfBleKeyboard::report_action_stack_() {
    // Only a chain that came close is worth a line. Everything else is silence,
    // which is what a working device should print. The task name is in the
    // message because which task ran the chain is half the diagnosis: it ran on
    // the web server's 4352-byte task until it got its own.
    if (act_low_ <= 1200) {
        ESP_LOGW(TAG, "Action chain on '%s': %u frames deep, %u B stack left",
                 pcTaskGetName(nullptr), (unsigned) act_deepest_, (unsigned) act_low_);
    }
    act_low_ = (UBaseType_t) -1;
    act_deepest_ = 0;
}

// Actions handed over by the web server run here, not on its task. See
// queue_action() for the measurements that made this necessary.
void EspidfBleKeyboard::action_task_entry_(void *arg) {
    auto *self = static_cast<EspidfBleKeyboard *>(arg);
    std::string *job = nullptr;
#ifdef USE_BLE_KB_PEERS
    // With peers, wake twice a second even when idle: that is when the cache
    // behind the page's view of them is refreshed, and only with nothing queued.
    const TickType_t wait = self->peers_.empty() ? portMAX_DELAY : pdMS_TO_TICKS(500);
#else
    const TickType_t wait = portMAX_DELAY;
#endif
    while (true) {
        if (xQueueReceive(self->action_queue_, &job, wait) == pdTRUE && job != nullptr) {
            // Its first stop: ran when it was queued (queue_action).
            if (!job->empty() && (*job)[0] == STOP_DONE_JOB) {
                job->erase(0, 1);
                self->stop_task_().skip = true;
            }
#ifdef USE_BLE_KB_PEERS
            // A keyboard or mouse request for a peer is not an action string at
            // all, and a merged run of one key goes straight to the peer too:
            // execute_action would split its '|' and press the key here.
            if (!self->peers_.empty() && !job->empty() && (*job)[0] == PEER_JOB)
                self->run_peer_forward_(*job);
            else if (!self->peers_.empty() && self->coalesce_peer_presses_(*job))
                self->run_peer_action_(*job);
            else
#endif
            self->execute_action(*job);
            self->stop_task_().skip = false;   // for a job that ran no chain (a peer's)
            delete job;
            job = nullptr;
        }
#ifdef USE_BLE_KB_PEERS
        if (!self->peers_.empty() && uxQueueMessagesWaiting(self->action_queue_) == 0)
            self->refresh_peers_();
#endif
    }
}

void EspidfBleKeyboard::queue_macro_index_(int32_t index) {
    std::string body;
    bool found;
    {
        LockGuard guard(shared_lock_);
        found = index >= 0 && (size_t) index < macros_.size();
        if (found) body = macros_[(size_t) index].action;
    }
    if (!found) {
        ESP_LOGW(TAG, "run_macro: no macro at index %d (try run_macro_name)", (int) index);
        return;
    }
    queue_action(body);
}

bool EspidfBleKeyboard::queue_action(const std::string &action) {
    // A press that starts with a stop: runs that stop now, on the task it came
    // in on, never behind what it is meant to stop. The rest of it is queued
    // marked, so the chain skips the stop it starts with (StopTask::skip).
    if (!action.empty() && action[0] != STOP_DONE_JOB) {
        const std::string stop = stop_lead_(action);
        if (!stop.empty()) {
            run_stop_(stop);
            if (once_trim(action) == stop) return true;
            if (action_queue_ == nullptr) {
                stop_task_().skip = true;
                execute_action(action);
                stop_task_().skip = false;
                return true;
            }
            return queue_action(std::string(1, STOP_DONE_JOB) + action);
        }
    }
    // No task means setup() could not create one; running inline is what this
    // did before, and a working button on a thin stack beats no button at all.
    if (action_queue_ == nullptr) {
#ifdef USE_BLE_KB_PEERS
        if (!action.empty() && action[0] == PEER_JOB) {
            run_peer_forward_(action);
            return true;
        }
#endif
        execute_action(action);
        return true;
    }
    auto *job = new std::string(action);
    if (xQueueSend(action_queue_, &job, 0) != pdTRUE) {
        // The queue is only this deep because a chain can take seconds — a
        // backlog means someone is pressing faster than the actions run, and
        // dropping the newest says so rather than queueing minutes of them.
        delete job;
        ESP_LOGW(TAG, "Action queue full, dropped: %s", action.c_str());
        return false;
    }
    return true;
}

// The next few are parts of execute_action(), kept out of it so that their texts
// don't grow the frame every step of a chain adds to the stack.

// A press, for a panel's @last and @station.
__attribute__((noinline)) void EspidfBleKeyboard::note_press_(const std::string &action) {
    // A key pressed on a tab showing another host's page arrives wrapped in
    // host_action:N:, and the panel wants the key — the style labels it — not
    // the wrapper.
    std::string pressed = action, body;
    // The host the press belongs to: the one whose page it was made on.
    int page_slot = active_slot_;
    if (action.rfind("host_action:", 0) == 0 &&
        (!split_host_action(action, page_slot, pressed) || page_slot >= host_slots_))
        page_slot = active_slot_;
    drop_value(pressed);
    // A long press on a spare picks a station too. Kept with its @long, so
    // the panel can tell it from a tap on the same key. Not a spare whose
    // Host Action is App search: that is a search key, and the station it
    // must leave alone is what App search picks the app's keyboard by.
    const bool spare = is_spare_action(is_long_name(pressed) ? pressed.substr(0, pressed.size() - 5) : pressed);
    const bool picks = spare && pressed.size() < sizeof(station_[0]) &&
                       !(find_override_((uint8_t) page_slot, pressed, body) && is_screen_keys_action(body));
    bool changed = false;
    {
        LockGuard guard(shared_lock_);
        if (last_action_ != pressed) {
            last_action_ = pressed;
            changed = true;
        }
        if (picks && pressed != station_[page_slot]) {
            memcpy(station_[page_slot], pressed.c_str(), pressed.size() + 1);
            changed = true;
        }
    }
    if (changed) pending_lcd_publish_.store(true);
    // With a screen keyboard in use, an arrow pressed by hand moves the
    // highlight it believes in, and a key that leaves the search screen ends it.
    if (skb_slot_.load() >= 0 && !skb_spelling_.load()) skb_note_press_(pressed);
}

// The key's Host Action, when it has one. In another one's steps a spare's only, so
// one whose steps name the key itself, or chain back to it, runs the built-in action
// instead of recursing (key_here_). From a copy: a save on the web page changes the
// list while this runs, and one with a delay: or a repeat: in it can run for a long
// time.
__attribute__((noinline)) bool EspidfBleKeyboard::run_override_(const std::string &action) {
    std::string body;
    KeyRun run;
    if (!key_here_(-1, action, body, run)) return false;
    run_key_(run, body);
    return true;
}

// Run a key as another host's Host Action, whichever host is active. This is
// how a tab showing a No BLE slot's page gets keys programmed on that slot
// while the device stays on the host it is on. A key the slot leaves alone
// runs as an ordinary press — the active host's own override, else the
// built-in — so a volume key beside the programmed ones still reaches the TV.
__attribute__((noinline)) void EspidfBleKeyboard::run_host_action_(const std::string &action) {
    int slot = 0;
    std::string name, body;
    if (!split_host_action(action, slot, name) || slot >= host_slots_) {
        ESP_LOGW(TAG, "host_action needs slot:name (host_action:3:spare1), got %s", action.c_str());
        return;
    }
    // A timer it sets belongs to this page's host, not the active one.
    const int8_t outer = page_slot_ctx_;
    int8_t left = page_left_ctx_;
    page_slot_ctx_ = (int8_t) slot;
    page_left_ctx_ = -1;
    bool ran = run_valued_(slot, name);   // a key with a value takes that slot's too
    KeyRun run;
    if (!ran && key_here_(slot, name, body, run)) {
        run_key_(run, body);   // from a copy, as in run_override_()
        ran = true;
    }
    page_slot_ctx_ = outer;
    // In a Host Action of another page, a visit this one began goes on there, and
    // one it came back from is over.
    if (left < 0) left = page_left_ctx_;
    page_left_ctx_ = outer < 0 || left == (int8_t) active_slot_ ? (int8_t) -1 : left;
    if (!ran) execute_action(name);
}

__attribute__((noinline)) void EspidfBleKeyboard::set_lcd_msg_(const std::string &action) {
    std::string msg = action.substr(4);
    if (msg.size() > MAX_LCD_MSG_LEN) msg.resize(MAX_LCD_MSG_LEN);
    {
        LockGuard guard(shared_lock_);
        if (lcd_msg_ == msg) return;
        lcd_msg_.swap(msg);
    }
    pending_lcd_publish_.store(true);
}

#ifdef USE_TEXT
// A copy of what the entity holds, kept as it changes: ESPHome rewrites the
// entity's own on the main loop, and a key that types it runs on another task.
void EspidfBleKeyboard::add_custom_text(text::Text *t) {
    const size_t at = custom_texts_.size();
    custom_texts_.push_back(t->state);
    t->add_on_state_callback([this, at](std::string state) {
        LockGuard guard(shared_lock_);
        custom_texts_[at].swap(state);
    });
}

// send_custom_text, the first of them, or send_custom_text:<number>.
__attribute__((noinline)) void EspidfBleKeyboard::send_custom_text_(const std::string &action) {
    int idx = 0;
    if (action.find("send_custom_text:") == 0)
        sscanf(action.c_str(), "send_custom_text:%i", &idx);
    std::string text;
    if (idx >= 0 && idx < (int) custom_texts_.size()) {
        LockGuard guard(shared_lock_);
        text = custom_texts_[idx];
    }
    if (!text.empty()) send_string(text);
}
#endif

void EspidfBleKeyboard::execute_action(const std::string &action) {
    // Depth guard for every recursive path below — repeat:, alternate: and the
    // '|' split all re-enter here, and nesting them multiplies rather than adds.
    // Counted once at the entry instead of at each call site, so a path added
    // later is covered by construction rather than by remembering.
    //
    // This matters most for the web endpoint, which runs the whole chain inline
    // on the server task: an action string is free-form and arrives from the
    // network, so without a cap a nested one is an unauthenticated way to run
    // the stack off its end. The counter is decremented on every exit, which is
    // what the RAII guard is for — this function returns from a dozen places.
    if (action_depth_ >= MAX_ACTION_DEPTH) {
        ESP_LOGW(TAG, "Action nested more than %u deep, stopping: %s", (unsigned) MAX_ACTION_DEPTH,
                 action.c_str());
        return;
    }
    struct DepthGuard {
        EspidfBleKeyboard *kb;
        uint8_t &depth;
        DepthGuard(EspidfBleKeyboard *k, uint8_t &d) : kb(k), depth(d) {
            if (depth++ == 0) kb->chains_running_.fetch_add(1);
        }
        // Report once the whole chain has unwound, not per level: logging from
        // inside the chain costs the very stack being measured. The remote's
        // style catches up here for the same reason it is held in the first
        // place — this is the one place that knows a chain is over, however
        // deeply the switch was nested — and only once no task is running one.
        ~DepthGuard() {
            if (--depth != 0) return;
            EspidfBleKeyboard::StopTask &st = kb->stop_task_();   // the chain's stop frames
            st.depth = 0;
            st.cut = -1;
            st.skip = false;
            kb->report_action_stack_();
            if (kb->chains_running_.fetch_sub(1) == 1) kb->release_style_hold_();
        }
    } depth_guard(this, action_depth_);

    // How deep this chain went, and how little stack was left at the bottom.
    // Recorded rather than logged here for the reason the guard gives.
    {
        UBaseType_t left = uxTaskGetStackHighWaterMark(nullptr);
        if (left < act_low_) act_low_ = left;
        if (action_depth_ > act_deepest_) act_deepest_ = action_depth_;
    }
    // A chain run on the main loop — one of this component's buttons pressed from
    // Home Assistant, or the YAML run_action — holds the loop for as long as it
    // takes, and the task watchdog reboots the device after five seconds of that.
    // Every step feeds it, as do delay: and the waits.
    if (xTaskGetCurrentTaskHandle() == loop_task_) App.feed_wdt();
    // The press this chain started from, for an again: step in it (run_again_).
    if (action_depth_ == 1) again_press_ = &action;
    // stop: (run_stop_). The chain's own frame begins with it; inside a stopped
    // frame nothing more runs, down to the frame that was stopped.
    if (action_depth_ == 1) stop_push_(nullptr, &action);
    else if (stopping_()) return;

    // A timer firing (timers_loop_): not a press, so never a panel's @last.
    if (!action.empty() && action[0] == TIMER_JOB) { run_timer_job_(action); return; }
    // Text waiting to be spelled on a screen keyboard, handed over by send_string.
    if (!action.empty() && action[0] == SPELL_JOB) { skb_spell_queued_(); return; }
    // Run this later. Before the '|' split, as repeat: is, because the whole rest
    // of the string is what runs then; and before anything a to: run gathers, so
    // the timer itself is what carries its keys to the linked keyboard.
    if (action.rfind("after:", 0) == 0) { run_after_(action); return; }
    // This macro again later. With after:, so a to: run never gathers it for the
    // linked keyboard; but one step only, as it never takes the rest of a string.
    if (action.rfind("again:", 0) == 0 && action.find('|') == std::string::npos) { run_again_(action); return; }
    // Stop a macro, or every one. Here with again:, so a to: run keeps it on this
    // keyboard. One step only, as again: is.
    if (action.rfind("stop:", 0) == 0 && action.find('|') == std::string::npos) { run_stop_(action); return; }

    // Remember the outermost press, for the @last and @station panel values.
    // Depth 1 here because the guard above has already counted this call: any
    // deeper one is a step of a macro or a chain, and recording those would
    // leave the panel showing the last leaf of a sequence rather than the key
    // that was actually pressed.
    // Container verbs are excluded: recording one verbatim would put a whole
    // conditional or a repeat count on a panel instead of the key that was hit.
    // A press sent to a linked keyboard is that keyboard's to show, not this one's,
    // and so are the keys of a to: step.
    // Only while no other task is running a chain: a button that a macro presses
    // runs its own action on the main loop meanwhile, and that is not the key that
    // was pressed.
    if (action_depth_ == 1 && chains_running_.load() == 1 && action.find("lcd:") != 0 && action.find("if:") != 0 &&
        action.find("alternate:") != 0 && action.find("repeat:") != 0 && action.find("peer:") != 0 &&
        action.find("to:") != 0 && action.find("once:") != 0)
        note_press_(action);

    // Repeat: run the rest of the action N times. Checked before the '|' split
    // so the count covers the whole remaining sequence. Runs inline/synchronously
    // like other multi-step macros, so the count is capped to bound how long it
    // can block the caller; unbounded/background looping is handled separately.
    if (action.find("repeat:") == 0) {
        int count = 0;
        size_t sep = action.find(':', 7);  // ':' after the count
        if (sep != std::string::npos && sscanf(action.c_str(), "repeat:%i", &count) == 1) {
            std::string body = action.substr(sep + 1);
            const int MAX_REPEAT = 1000;  // inline safety cap
            if (count > MAX_REPEAT) count = MAX_REPEAT;
            uint32_t sent = last_send_string_ms_;
            for (int i = 0; i < count && !body.empty(); i++) {
                // Text the last round queued is typed first, as between the steps
                // of a chain, and the same text again is not a call sent twice. A
                // round with no text in it goes on at once, whatever is being typed.
                if (last_send_string_ms_ != sent && !redirecting_()) {
                    wait_typed_();
                    forget_sent();
                    sent = last_send_string_ms_;
                }
                execute_action(body);
            }
        }
        return;
    }
    // Alternate: run ONE step per invocation instead of all of them, cycling
    // on each call. Like repeat:, it must be checked before the '|' split
    // because it needs the whole remaining sequence, not a single step.
    //
    // The counter is keyed on the body rather than the caller, so the same
    // alternate string driven from the web remote, the HA card and a macro
    // stays in step — they're all working one physical device.
    //
    // This is assumed state: HID is one-way, so the device cannot know what it
    // actually toggled. Switch the target off by other means and the sequence
    // is inverted until it's pressed through once more.
    if (action.find("alternate:") == 0) { run_alternate_(action.substr(10)); return; }
    // Branch on something the device actually knows, rather than on a counter
    // that only hopes to agree with it. Same '||' grammar as alternate: above —
    // first branch when the source is on, second when off — and checked here,
    // before the '|' split, for the same reason: the split would otherwise cut a
    // branch into pieces and run its tail unconditionally.
    if (action.find("if:") == 0) { run_if_(action); return; }
#ifdef USE_BLE_KB_PEERS
    // A step of a to: run. Whatever it would send to a host is gathered for that
    // keyboard instead — gather_for_peer_() says which steps; the rest run here,
    // as does all of a visit to one of this keyboard's own hosts. The three verbs
    // above have already chosen what runs, here, as they would without it.
    if (in_to_run_() && gather_for_peer_(action)) return;
    // Text typed on a linked keyboard runs to the end of the string, '|' and
    // all: splitting it would chop the text and run its tail as an action here.
    // Only this one peer form is taken before the split — `peer:x:a | peer:x:b`
    // is still two steps, as every other verb's chain is.
    if (action.rfind("peer:", 0) == 0) {
        const size_t sep = action.find(':', 5);
        if (sep != std::string::npos && action.compare(sep + 1, 7, "string:") == 0) {
            run_peer_action_(action);
            return;
        }
    }
#endif
    // Multi-step actions: split on '|' and execute each step. A once: step whose
    // bracketed group holds the bars is one step, not several (once_step_end).
    if (once_step_end(action, 0) < action.size()) { run_steps_(action); return; }
    // Delay action for multi-step macros
    if (action.find("delay:") == 0) {
        int ms = 0;
        if (sscanf(action.c_str(), "delay:%i", &ms) == 1 && ms > 0 && ms <= 10000)
            stop_sleep_((uint32_t) ms);
        else if (ms > 10000)
            ESP_LOGW(TAG, "%s skipped: delay max 10000 ms; use after:<time>:<action>", action.c_str());
        return;
    }
    // wait:connected[:ms] — hold the macro until the host is ready for keys,
    // rather than guessing how long a reconnect takes after a switch.
    if (action.find("wait:connected") == 0) {
        int ms = 10000;
        if (action.size() > 15 && action[14] == ':') ms = atoi(action.c_str() + 15);
        wait_host_ready_((uint32_t) std::clamp(ms, 100, 60000));
        return;
    }
    if (action.find("caps_lock:") == 0) { set_caps_lock_(action.substr(10)); return; }
    // Parametric actions
    if (action.find("combo:") == 0) {
        int mod = 0, key = 0;
        if (sscanf(action.c_str(), "combo:%i:%i", &mod, &key) == 2)
            send_key_combo((uint8_t) mod, (uint8_t) key);
        return;
    }
    if (action.find("consumer:") == 0) {
        int usage = 0;
        if (sscanf(action.c_str(), "consumer:%i", &usage) == 1)
            send_consumer((uint16_t) usage);
        return;
    }
    if (action.find("mouse_click:") == 0) {
        int buttons = 0;
        if (sscanf(action.c_str(), "mouse_click:%i", &buttons) == 1)
            send_mouse_click((uint8_t) buttons);
        return;
    }
    if (action.find("mouse_hold:") == 0) {
        int buttons = 0;
        if (sscanf(action.c_str(), "mouse_hold:%i", &buttons) == 1)
            send_mouse_click_start((uint8_t) buttons);
        return;
    }
    // Press and hold — the key stays down on the host until `release`. This is
    // what makes push-to-talk work; every other keyboard action here taps.
    if (action.find("key_hold:") == 0) {
        int mod = 0, key = 0;
        if (sscanf(action.c_str(), "key_hold:%i:%i", &mod, &key) == 2)
            key_hold((uint8_t) mod, (uint8_t) key);
        return;
    }
    if (action.find("consumer_hold:") == 0) {
        int usage = 0;
        if (sscanf(action.c_str(), "consumer_hold:%i", &usage) == 1)
            consumer_hold((uint16_t) usage);
        return;
    }
    // Generic form: hold whatever the body resolves to, including named and
    // per-host-overridden actions. A body that can't be held still does
    // something — running it once beats a button that appears dead.
    if (action.find("hold:") == 0) {
        std::string body = action.substr(5);
        while (!body.empty() && body.front() == ' ') body.erase(body.begin());
        if (body.empty()) return;
        if (!hold_action(body)) {
            ESP_LOGW(TAG, "'%s' cannot be held — running it once instead", body.c_str());
            execute_action(body);
        }
        return;
    }
    if (action.find("mouse_move:") == 0) {
        int x = 0, y = 0;
        if (sscanf(action.c_str(), "mouse_move:%i:%i", &x, &y) == 2)
            send_mouse_move((int8_t) x, (int8_t) y);
        return;
    }
    if (action.find("mouse_scroll:") == 0) {
        int wheel = 0;
        if (sscanf(action.c_str(), "mouse_scroll:%i", &wheel) == 1)
            send_mouse_scroll((int8_t) wheel);
        return;
    }
    // Absolute pointer: percent of the mapped space (0..100).
    if (action.find("mouse_abs:") == 0) {
        float px = 0, py = 0;
        if (sscanf(action.c_str(), "mouse_abs:%f:%f", &px, &py) == 2) {
            px = px < 0 ? 0 : (px > 100 ? 100 : px);
            py = py < 0 ? 0 : (py > 100 ? 100 : py);
            send_mouse_move_abs((uint16_t)(px / 100.0f * 32767.0f),
                                (uint16_t)(py / 100.0f * 32767.0f));
        }
        return;
    }
#ifdef USE_BLE_KB_HOST_MONITORS
    // A host with a desktop of its own in its hosts: entry is placed on that one;
    // every other host goes on to the two below, as before.
    if (action.compare(0, 10, "mouse_abs_") == 0 && host_screen_move_(action)) return;
#endif
    // Absolute pointer: pixels within the configured screen/virtual-desktop size.
    if (action.find("mouse_abs_px:") == 0) {
        float px = 0, py = 0;
        if (sscanf(action.c_str(), "mouse_abs_px:%f:%f", &px, &py) == 2 &&
            screen_w_ > 0 && screen_h_ > 0) {
            float fx = px / (float) screen_w_;
            float fy = py / (float) screen_h_;
            fx = fx < 0 ? 0 : (fx > 1 ? 1 : fx);
            fy = fy < 0 ? 0 : (fy > 1 ? 1 : fy);
            send_mouse_move_abs((uint16_t)(fx * 32767.0f), (uint16_t)(fy * 32767.0f));
        }
        return;
    }
    // Absolute pointer: percent within a declared monitor's region.
    if (action.find("mouse_abs_mon:") == 0) {
        int idx = 0; float px = 0, py = 0;
        if (sscanf(action.c_str(), "mouse_abs_mon:%i:%f:%f", &idx, &px, &py) == 3 &&
            idx >= 0 && idx < (int) monitors_.size() && screen_w_ > 0 && screen_h_ > 0) {
            const auto &m = monitors_[idx];
            px = px < 0 ? 0 : (px > 100 ? 100 : px);
            py = py < 0 ? 0 : (py > 100 ? 100 : py);
            float fx = (m.x + px / 100.0f * m.width) / (float) screen_w_;
            float fy = (m.y + py / 100.0f * m.height) / (float) screen_h_;
            fx = fx < 0 ? 0 : (fx > 1 ? 1 : fx);
            fy = fy < 0 ? 0 : (fy > 1 ? 1 : fy);
            send_mouse_move_abs((uint16_t)(fx * 32767.0f), (uint16_t)(fy * 32767.0f));
        }
        return;
    }
    // Absolute desktop pixel via home-then-relative: works across ALL monitors
    // (relative movement spans the virtual desktop, unlike the absolute pointer
    // which Windows confines to the primary monitor). X/Y are Windows virtual-
    // desktop coordinates (the primary monitor's top-left is 0,0; screens left of
    // it are negative). Requires "Enhance pointer precision" OFF and a fixed
    // pointer-speed slider position the per-axis scale is calibrated to (moving
    // it even one notch loses pixel accuracy).
    if (action.find("mouse_goto:") == 0) {
        int tx = 0, ty = 0;
        if (sscanf(action.c_str(), "mouse_goto:%i:%i", &tx, &ty) == 2)
            send_mouse_goto(tx, ty);
        return;
    }
    // Run an action on a linked keyboard. Consumed even in a build without
    // peers:, or the whole string would be typed to the host as text.
    if (action.rfind("peer:", 0) == 0) {
#ifdef USE_BLE_KB_PEERS
        run_peer_action_(action);
#else
        ESP_LOGW(TAG, "%s needs a peers: list in this keyboard's YAML", action.c_str());
#endif
        return;
    }
    // Run an action here with its keys going to a linked keyboard's host: this
    // keyboard's macro, that keyboard's keys. Consumed without peers: too, as peer:
    // is, so it is never typed.
    if (action.rfind("to:", 0) == 0) {
#ifdef USE_BLE_KB_PEERS
        run_to_peer_(action);
#else
        ESP_LOGW(TAG, "%s needs a peers: list in this keyboard's YAML", action.c_str());
#endif
        return;
    }
    // A key as another host's Host Action, whichever host is active.
    if (action.rfind("host_action:", 0) == 0) { run_host_action_(action); return; }
    if (action.find("switch_host:") == 0) {
        const std::string arg = action.substr(12);
        if (arg == "back") {
            return_to_last_host_();
            return;
        }
        if (arg == "next" || arg == "prev" || arg == "previous") {
            cycle_host_(arg == "next" ? 1 : -1);
            return;
        }
        int slot = 0;
        if (sscanf(action.c_str(), "switch_host:%i", &slot) == 1)
            switch_host((uint8_t) slot, true);
        return;
    }
    if (action.find("forget_host:") == 0) {
        int slot = 0;
        if (sscanf(action.c_str(), "forget_host:%i", &slot) == 1)
            forget_host((uint8_t) slot);
        return;
    }
    // advertise:<N>:on|off|toggle, or advertise:on|off|toggle for the active
    // host: the Host Actions tick from a button or a macro, under its rules.
    if (action.rfind("advertise:", 0) == 0) {
        std::string how = action.substr(10);
        long slot = active_slot_;
        const size_t colon = how.find(':');
        if (colon != std::string::npos) {
            char *end = nullptr;
            slot = strtol(how.c_str(), &end, 10);
            if (colon == 0 || end != how.c_str() + colon) slot = -1;
            how.erase(0, colon + 1);
        }
        if (slot < 0 || slot >= host_slots_ || (how != "on" && how != "off" && how != "toggle")) {
            ESP_LOGW(TAG, "advertise: takes on, off or toggle after an optional host slot "
                          "(advertise:4:off), got %s", action.c_str());
            return;
        }
        // Storage that refuses it doesn't stop it: it holds until a restart.
        set_slot_broadcast((uint8_t) slot, how == "toggle" ? !slot_broadcasts((uint8_t) slot) : how == "on", false);
        return;
    }
    // Fire a Home Assistant action — the escape hatch to hardware BLE can't
    // reach, like an IR blaster's remote.send_command. Must be consumed here
    // even when API support is compiled out: falling through would type the
    // whole string to the host as text.
    if (action.find("ha_action:") == 0) {
        do_ha_action_(action.substr(10));
        return;
    }
    // Write the rest of the string onto any @msg line a remote style is showing.
    // Everything after the colon is the text, colons included, so a message can
    // read "Now playing: Netflix". Chain it with whatever the key really does —
    // consumer:0x0223 | lcd:Netflix — and the panel names where you are.
    if (action.find("lcd:") == 0) { set_lcd_msg_(action); return; }

    // A key with a value, "spare12=40": the active host's Host Action for the
    // key, the number put into it. Never a name to type.
    if (run_valued_(-1, action)) return;

    // Per-host override: a named action can be remapped for the active host slot
    // (e.g. "record" -> Game Bar's Win+Alt+R on a Windows host, while a TV host
    // keeps the HID Record usage). Only bare names reach here — every parametric
    // form above has already returned — so only named actions are remappable.
    if (run_override_(action)) return;
    // A long press on a key this host gives no second action. The name must not
    // reach the typed-text fallback below, or the host would receive it as text.
    if (is_long_name(action)) {
        ESP_LOGD(TAG, "%s: no long-press action on this host", action.c_str());
        return;
    }

    // Named actions
    if (action == "ctrl_alt_del")      send_ctrl_alt_del();
    else if (action == "sleep")        send_sleep();
    else if (action == "shutdown")     send_shutdown();
    else if (action == "hibernate")    send_hibernate();
    else if (action == "restart")      send_restart();
    else if (action == "power")        send_power();
    else if (action == "play_pause")   send_media_play_pause();
    else if (action == "next_track")   send_media_next();
    else if (action == "prev_track")   send_media_prev();
    else if (action == "stop")         send_media_stop();
    else if (action == "record")       send_media_record();
    else if (action == "volume_up")    send_volume_up();
    else if (action == "volume_down")  send_volume_down();
    else if (action == "mute")         send_mute();
    else if (action == "do_not_disturb") send_do_not_disturb();
    // Remote keys for the same thing as switch_host:next|prev|back — bare names,
    // so a style can place them and a host can remap them.
    else if (action == "next_host")    cycle_host_(1);
    else if (action == "prev_host")    cycle_host_(-1);
    else if (action == "last_host")    return_to_last_host_();
    // Keys a remote acts on itself and never sends: the web page's, to move a
    // tab across linked keyboards, the keyboard, typing and touchpad keys, which
    // open a keyboard or a mouse pad under the remote on the page and the Home
    // Assistant card alike, and a style's group:<name> keys, which open a group of
    // keys over it. Arriving from anywhere else — a macro, a Host Action — there
    // is nothing for them to do here, and falling through would type their names
    // on the host.
    else if (action == "next_keyboard" || action == "prev_host_all" || action == "next_host_all" ||
             action == "keyboard" || action == "typing" || action == "touchpad" ||
             action.rfind("group:", 0) == 0)
        ESP_LOGI(TAG, "%s only does something on a remote's screen", action.c_str());
    // A style's host:<slot> key, which a remote acts on as a tap on that host in
    // its host bar. Consumed in every build, so it is never typed on the host;
    // a macro switches host with switch_host:<slot>.
    else if (action.rfind("host:", 0) == 0)
        ESP_LOGI(TAG, "%s only does something on a remote's screen", action.c_str());
    else if (action == "left_click")   send_mouse_click(0x01);
    else if (action == "right_click")  send_mouse_click(0x02);
    else if (action == "middle_click") send_mouse_click(0x04);
    else if (action == "left_click_hold")   send_mouse_click_start(0x01);
    else if (action == "right_click_hold")  send_mouse_click_start(0x02);
    else if (action == "middle_click_hold") send_mouse_click_start(0x04);
    else if (action == "mouse_release")     send_mouse_click_release();
    // Ends any hold — keys, consumer usage and mouse buttons. `key_release` is
    // the name the YAML automation action uses, kept as an alias so both read
    // naturally next to `key_hold:`.
    else if (action == "release" || action == "key_release") release_held();
#ifdef USE_BLE_KB_PC_HELPER
    // The real cursor, while the active host's helper knows it.
    else if (action == "mouse_abs_save" && pc_helper_save_cursor_()) {}
    else if (action == "mouse_abs_restore" && pc_helper_restore_cursor_()) {}
#endif
    else if (action == "mouse_abs_save") {
        saved_abs_x_ = cur_abs_x_; saved_abs_y_ = cur_abs_y_; has_saved_abs_ = true;
    }
    else if (action == "mouse_abs_restore") {
        if (has_saved_abs_) send_mouse_move_abs(saved_abs_x_, saved_abs_y_);
    }
#ifdef USE_TEXT
    else if (action == "send_custom_text" || action.find("send_custom_text:") == 0) send_custom_text_(action);
#endif
    // Press another ESPHome button (wake_on_lan, template, …) by object id.
    // Must precede the remote/string/typed-text fallbacks below, or the action
    // string gets typed to the host as literal text instead of running.
    else if (action.find("press_button:") == 0) {
        press_external_button_(action.substr(13));
    }
    // An IR code. Here in a build without IR too, so a macro copied from a
    // keyboard that has it never types "ir:…" into the host.
    else if (action.find("ir:") == 0) {
        run_ir_(action.substr(3));
    }
    // A PC Helper clicking at a spot: here in a build without one too,
    // for the reason ir: gives.
    else if (action.rfind("pc_click:", 0) == 0) {
        run_pc_click_(action.substr(9));
    }
    // A TV's wake packet, or the listener for one: here in a build with neither too,
    // for the reason ir: gives.
    else if (action.rfind("wake:", 0) == 0) {
        run_wake_(action.substr(5));
    }
    // A button of a TV's own remote, or learning those, likewise.
    else if (action.rfind("remote:", 0) == 0) {
        run_remote_(action.substr(7));
    }
    // A step run only when it is due. One step, after the '|' split, so the
    // steps after it in a macro always run.
    else if (action.find("once:") == 0) {
        run_once_(action);
    }
    // Run a stored macro by name. Same placement rule as press_button: above —
    // an unmatched name must not reach the send-as-text fallback.
    else if (action.find("macro:") == 0) {
        // Blanks after the colon are not part of the name: "macro: x" is x.
        size_t from = 6, to = action.size();
        while (from < to && action[from] == ' ') from++;
        while (to > from && action[to - 1] == ' ') to--;
        run_macro_by_name_(action.substr(from, to - from));
    }
    // Remote buttons (D-pad, Power, Channel, colour and app keys) — table-driven
    // so the chain doesn't carry 22 near-identical branches.
    // A screen keyboard's search and its on/off: see screen_keys.cpp. Here, with
    // the other names that must not reach the typed-text fallback.
    else if (action == "screen_search") run_screen_search_(std::string());
    else if (action.rfind("screen_search:", 0) == 0) run_screen_search_(action.substr(14));
    else if (action.rfind("screen_keys:", 0) == 0) run_screen_keys_(action.substr(12));
    // With one in use, Backspace is its Backspace key, if it has one.
    else if (action == "backspace" && skb_slot_.load() >= 0 && skb_backspace_()) { /* spelled */ }
    else if (execute_remote_action_(action)) { /* handled */ }
    else if (action.find("string:") == 0) send_string(action.substr(7));
    else send_string(action);  // Fallback: send as typed text
}

bool EspidfBleKeyboard::execute_macro(uint8_t index) {
    // From a copy: saving or deleting a macro while this one runs moves the rest.
    std::string body;
    size_t stored;
    {
        LockGuard guard(shared_lock_);
        stored = macros_.size();
        if (index < stored) body = macros_[index].action;
    }
    // Logged, not silent: the caller is usually a lambda that discards the
    // return, so without this a macro deleted out from under an index-based
    // automation would do nothing with no trace of why.
    if (index >= stored) {
        ESP_LOGW(TAG, "No macro at index %u (%u stored); try execute_macro(\"<name>\")", index, (unsigned) stored);
        return false;
    }
    execute_action(body);
    return true;
}

// The name form of the above, and the one to prefer — it is the identifier
// `macro:<name>` already uses, and it survives a delete that renumbers the rest.
bool EspidfBleKeyboard::execute_macro(const std::string &name) {
    return run_macro_by_name_(name);
}

bool EspidfBleKeyboard::find_macro_(const std::string &name, std::string &out) const {
    LockGuard guard(shared_lock_);
    for (const auto &m : macros_) {
        if (m.name != name) continue;
        out = m.action;
        return true;
    }
    return false;
}

// Backs the `macro:<name>` action, so a host override can *reference* a macro
// rather than hold a copy of its text and drift when the macro is edited.
//
// By name, not index: delete_macro erases from the middle of the vector, so an
// index would silently repoint at whatever shifted up. Names survive that, and
// a missing one fails loudly instead of running the wrong thing.
bool EspidfBleKeyboard::run_macro_by_name_(const std::string &name) {
    // Macros can now call each other, so a cycle is reachable. These run inline
    // (callers depend on the steps completing in order), so the stack is the
    // thing at risk — a depth cap is the guard, not deferral.
    if (macro_depth_ >= MAX_MACRO_DEPTH) {
        ESP_LOGW(TAG, "Macro nesting too deep at '%s' — stopping", name.c_str());
        return false;
    }
    std::string body;   // a copy, as in execute_macro()
    if (!find_macro_(name, body)) {
        ESP_LOGW(TAG, "No macro named '%s'", name.c_str());
        return false;
    }
    macro_depth_++;
    const std::string *outer_macro = again_macro_;   // what an again: step in it runs
    again_macro_ = &name;
    const uint8_t stop_frame = stop_push_(&name);    // what a stop:<name> reaches
    // A macro runs as it does when pressed by itself, wherever it is called
    // from: called from a key's Host Action, its keys still take the active
    // host's Host Actions. Only a Host Action's own steps mean the built-in
    // key (override_depth_). A macro that comes back round to itself stops at
    // MAX_MACRO_DEPTH, as one calling itself always has.
    const uint8_t outer_override = override_depth_;
    override_depth_ = 0;
    execute_action(body);
    override_depth_ = outer_override;
    stop_pop_(stop_frame);
    again_macro_ = outer_macro;
    macro_depth_--;
    return true;
}

void EspidfBleKeyboard::press_external_button_(const std::string &object_id) {
    if (!expose_buttons_) return;
    // App has no get_buttons() at all when the config has no `button:`.
#ifdef USE_BUTTON
    char oid_buf[OBJECT_ID_MAX_LEN];
    for (auto *b : App.get_buttons()) {
        if (b == nullptr) continue;
        // get_object_id_to writes into the caller's buffer and hands back a
        // StringRef; .str() because StringRef::c_str() isn't guaranteed to be
        // null-terminated, only the pointer/length pair is meaningful.
        if (b->get_object_id_to(oid_buf).str() != object_id) continue;
        // Re-checked here, not just in the scan: without it a hidden button
        // stays reachable by typing its action into a macro by hand.
        if (std::find(hidden_buttons_.begin(), hidden_buttons_.end(), b) != hidden_buttons_.end()) {
            ESP_LOGW(TAG, "Button '%s' is in hide_buttons — not pressed", object_id.c_str());
            return;
        }
        // Only a button triggering *itself* is refused. Chaining to a different
        // button is legitimate — a template button deciding between two actions
        // and calling execute_action("press_button:…") is the documented way to
        // build a stateful toggle.
        if (pressing_button_ == b) {
            ESP_LOGW(TAG, "Button '%s' triggers itself — not pressed", object_id.c_str());
            return;
        }
        ESP_LOGI(TAG, "Pressing button '%s'", object_id.c_str());
        // Run it on the main loop, not the caller's task. Web handlers execute
        // on the AsyncTCP task, and unlike every other action here — which are
        // known BLE writes — this runs whatever automation the user attached:
        // network I/O, `delay:` steps needing the scheduler, anything.
        //
        // Deferring also means a nested press schedules another loop iteration
        // rather than growing the stack, so a chain can't overflow it.
        this->defer([this, b]() {
            button::Button *prev = pressing_button_;
            pressing_button_ = b;
            b->press();
            pressing_button_ = prev;
        });
        return;
    }
#endif  // USE_BUTTON
    ESP_LOGW(TAG, "No button with object id '%s'", object_id.c_str());
}

// Backs the `ha_action:<domain>.<action>;key=value;…` action — asks Home
// Assistant to run one of its own actions over the native API, which is how a
// remote key reaches hardware the ESP can't: an IR blaster's
// remote.send_command, a script, a scene.
//
// Payload records split on ';'; the first is the action name, the rest are
// data pairs split at the FIRST '=' so values may contain '=' (base64
// padding). Keys and values are trimmed of surrounding whitespace, inner
// spaces survive. '|' never reaches here (it is the chain separator) and ';'
// cannot be escaped — documented limits, consistent with the rest of the
// action vocabulary.
void EspidfBleKeyboard::do_ha_action_(const std::string &payload) {
#if defined(USE_API) && defined(USE_API_HOMEASSISTANT_SERVICES)
    if (!ha_action_enabled_) {
        ESP_LOGW(TAG, "ha_action ignored: set ha_action: true in YAML");
        return;
    }
    auto trim = [](const std::string &s) {
        size_t b = s.find_first_not_of(" \t");
        if (b == std::string::npos) return std::string();
        size_t e = s.find_last_not_of(" \t");
        return s.substr(b, e - b + 1);
    };
    size_t sep = payload.find(';');
    std::string service = trim(payload.substr(0, sep));
    size_t dot = service.find('.');
    if (dot == 0 || dot == std::string::npos || dot + 1 >= service.size() ||
        service.find('.', dot + 1) != std::string::npos) {
        ESP_LOGW(TAG, "ha_action '%s' is not a domain.action name", service.c_str());
        return;
    }
    std::map<std::string, std::string> data;
    while (sep != std::string::npos) {
        size_t start = sep + 1;
        sep = payload.find(';', start);
        std::string record = trim(payload.substr(
            start, sep == std::string::npos ? std::string::npos : sep - start));
        if (record.empty()) continue;
        size_t eq = record.find('=');
        std::string key = eq == std::string::npos ? std::string() : trim(record.substr(0, eq));
        if (key.empty()) {
            ESP_LOGW(TAG, "ha_action: skipping '%s', not key=value", record.c_str());
            continue;
        }
        data[key] = trim(record.substr(eq + 1));
    }
    // `button.<name>` or `input_button.<name>` alone presses that button. HA
    // makes each script an action of its own, so `script.<name>` works bare,
    // but a button's only action is its domain's press. No action shares
    // those names (input_button.reload aside), so the short form hides none.
    const std::string domain = service.substr(0, dot), name = service.substr(dot + 1);
    if (data.count("entity_id") == 0 &&
        ((domain == "button" && name != "press") ||
         (domain == "input_button" && name != "press" && name != "reload"))) {
        data["entity_id"] = service;
        service = domain + ".press";
    }
    // Our own is_connected() is the BLE host, so ask the API server directly.
    // The call is not queued anywhere — an absent client just loses it.
    if (api::global_api_server == nullptr || !api::global_api_server->is_connected())
        ESP_LOGW(TAG, "ha_action: HA not connected; call dropped");
    // Same rationale as press_external_button_: web handlers run on the
    // AsyncTCP task and the API send belongs on the main loop. One consequence:
    // `delay:` steps block the loop, so consecutive ha_action steps in a chain
    // coalesce at its end — space repeated calls with the action's own data
    // (num_repeats, delay_secs) instead.
    this->defer([this, service, data]() {
        ESP_LOGI(TAG, "ha_action: %s (%u data fields)", service.c_str(), (unsigned) data.size());
        this->call_homeassistant_service(service, data);
    });
#else
    (void) payload;
    ESP_LOGW(TAG, "ha_action needs api: and ha_action: true in YAML");
#endif
}

// Buttons from other ESPHome platforms, discovered once on first use. Built
// lazily rather than in setup() because components register with App in an
// order this component can't rely on — scanning too early misses whatever
// initialises after us.
//
// Actions key off the entity's object id rather than a list index: these
// strings get persisted in NVS by macros and per-host overrides, and an index
// would silently repoint every stored override the moment a button is added to
// the YAML.
const std::vector<EspidfBleKeyboard::ButtonInfo> &EspidfBleKeyboard::get_external_buttons() {
    if (external_scanned_ || !expose_buttons_) return external_buttons_;
    external_scanned_ = true;

#ifdef USE_BUTTON
    char oid_buf[OBJECT_ID_MAX_LEN];
    for (auto *b : App.get_buttons()) {
        if (b == nullptr || b->is_internal()) continue;
        if (std::find(own_buttons_.begin(), own_buttons_.end(), b) != own_buttons_.end())
            continue;  // ours already — registered with its real action
        if (std::find(hidden_buttons_.begin(), hidden_buttons_.end(), b) != hidden_buttons_.end())
            continue;  // hide_buttons:
        // .str() on both: these are StringRefs into ESPHome's own storage, and
        // c_str() on one isn't guaranteed null-terminated. str() copies using
        // the length, which is what we want anyway since we keep the strings.
        // The name is copied out before oid_buf is reused for the object id.
        // get_name() is deprecated from 2026.11 (gone in 2027.5), and
        // get_name_to() doesn't exist before it.
#if ESPHOME_VERSION_CODE >= VERSION_CODE(2026, 11, 0)
        static_assert(ENTITY_NAME_BUF_SIZE <= OBJECT_ID_MAX_LEN, "oid_buf holds the name too");
        std::string name = b->get_name_to(std::span<char, ENTITY_NAME_BUF_SIZE>(oid_buf, ENTITY_NAME_BUF_SIZE)).str();
#else
        std::string name = b->get_name().str();
#endif
        external_buttons_.push_back({std::move(name),
                                     "press_button:" + b->get_object_id_to(oid_buf).str()});
    }
#endif  // USE_BUTTON
    ESP_LOGI(TAG, "Discovered %u external button(s) for the web page",
             (unsigned) external_buttons_.size());
    return external_buttons_;
}

void EspidfBleKeyboardButton::press_action() {
    if (!parent_) return;
    parent_->execute_action(action_);
}

}  // namespace espidf_ble_keyboard
}  // namespace esphome




