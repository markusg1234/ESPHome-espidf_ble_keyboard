// Learning what a TV remote's buttons send, with `remote:learn`.
// Built only when the YAML has remote_learn: (USE_BLE_KB_REMOTE_LEARN).
//
// A remote's link to its TV is encrypted, so nothing can listen in. It is paired with
// this keyboard instead, for as long as it takes to press its buttons: found by the
// advert it sends in pairing mode, connected to the way a TV does, and asked what its
// reports mean (hid_report.h). Each press is then logged as the step that sends the same.
// Afterwards its pairing is removed, and nothing of it is kept.
//
// The host that is connected stays connected. Its events and the remote's come to the
// same handlers, so those ask learn_gap_() and learn_server_() first. The keyboard doesn't
// advertise meanwhile, as while wake:listen runs (wake_packets.cpp).
//
// The stack's callbacks only leave notes. Everything is done from loop().
#include "espidf_ble_keyboard.h"

#ifdef USE_BLE_KB_REMOTE_LEARN

#include "hid_report.h"
#include "esphome/core/log.h"

#include "esp_heap_caps.h"

#include <algorithm>
#include <cstdlib>
#include <memory>
#include <new>

namespace esphome {
namespace espidf_ble_keyboard {

static const char *const TAG = "espidf_ble_keyboard.learn";

// How long nothing may happen before it is over.
static const uint32_t LEARN_SECONDS = 60, LEARN_MAX_SECONDS = 3600;
// A second link and what the stack notes down of a remote take about half of this.
static const size_t LEARN_HEAP = 22 * 1024;
static const uint16_t LEARN_APP = 0x4C52;
// The chip reports each packet once a scan, so a scan is begun again this often.
static const uint32_t RESCAN_MS = 3000;
// What says it is a remote is taken from anywhere in the room, half a second after the
// first, in case there are two. Anything else with keys is taken only from right beside
// the ESP32, and once no remote has shown up.
static const uint32_t REMOTE_MS = 500, OTHER_MS = 3000;
static const int8_t OTHER_DBM = -60;
// A code without a release that comes again within this is the button still held.
static const uint32_t REPEAT_MS = 400;
// For a report of the maker's own: how long one with nothing in its first byte waits for
// one that has, and how long a button waits for the word that it was let go.
static const uint32_t REST_MS = 1000, RELEASE_MS = 5000;
static const uint8_t DOWN_MAX = 4;
static const uint16_t ATTRIBUTES_MAX = 128;
#ifdef CONFIG_BT_GATTC_NOTIF_REG_MAX
static const uint8_t REPORTS_MAX = CONFIG_BT_GATTC_NOTIF_REG_MAX;
#else
static const uint8_t REPORTS_MAX = 5;
#endif
#ifdef CONFIG_BT_SMP_MAX_BONDS
static const int BONDS_MAX = CONFIG_BT_SMP_MAX_BONDS;
#else
static const int BONDS_MAX = 15;
#endif

static EspidfBleKeyboard *s_keyboard = nullptr;
static void client_event(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if, esp_ble_gattc_cb_param_t *param) {
    s_keyboard->learn_client_(event, gattc_if, param);
}

// All there is of it while it runs.
struct EspidfBleKeyboard::Learner {
    enum Stage : uint8_t {
        LOOKING,    // for a remote in pairing mode
        OPENING,    // connecting
        PAIRING,
        SEARCHING,  // the stack is finding out what the remote is made of
        READING,    // its descriptions, and asking for its reports
        READY,
        AWAY,       // it has let go, as remotes do between presses
        ENDING,     // hanging up
    };

    // What the stack's task leaves for loop(). One writer and one reader, so no lock.
    struct Note {
        enum What : uint8_t { SEEN, SCAN_FAILED, APP, OPENED, PAIRED, SEARCHED, READ, WROTE, BUTTON, GONE };
        What what{SEEN};
        uint8_t status{0};
        uint16_t handle{0};
        esp_bd_addr_t from{};
        // SEEN
        uint8_t type{0};  // of its address
        int8_t rssi{0};
        bool remote{false}, pairing{false}, direct{false};
        uint8_t len{0};
        uint8_t data[ESP_BLE_ADV_DATA_LEN_MAX]{};  // SEEN: its name, or its advert when it was here before
        uint8_t advert_len{0};
        uint8_t advert[ESP_BLE_ADV_DATA_LEN_MAX]{};  // SEEN: and with its name, what it calls with to be paired
    };
    static const uint8_t RING = 16;
    // Kept free for what must not get lost when a remote sends more than can be logged.
    static const uint8_t SPARE = 4;

    struct Report {
        uint16_t handle{0};
        uint16_t config{0}, reference{0};  // its descriptors: what turns it on, and which report it is
        uint8_t hid{0};                    // which description it is in
        uint8_t id{0};
        bool input{true};
        uint8_t downs{0};
        uint32_t at_ms{0};
        HidDown down[DOWN_MAX];
        // For one of the maker's own, which is sent as it came (code())
        bool coded{false};      // it has had a button in its first byte
        bool is_down{false};    // which wasn't let go yet
        bool needs_said{false};
        uint32_t since_ms{0};   // when that was, or what is in `rest` came
        uint8_t rest_len{0};
        uint8_t rest[REMOTE_REPORT_LEN]{};  // what came with nothing in its first byte
    };
    struct Hid {
        uint16_t handle{0};
        std::vector<uint8_t> map;
    };

    explicit Learner(EspidfBleKeyboard &keyboard) : kb(keyboard) {}

    EspidfBleKeyboard &kb;
    std::atomic<uint8_t> stage{LOOKING};
    Note ring[RING];
    std::atomic<uint8_t> head{0}, tail{0};
    std::atomic<uint32_t> dropped{0};
    uint8_t value[512];  // what the last read got: one is asked for at a time
    uint16_t value_len{0};

    uint32_t patience_ms{0};
    uint32_t began_ms{0}, quiet_ms{0}, looking_ms{0}, scan_ms{0}, ending_ms{0};
    bool scanning{false}, opening{false}, hung_up{false}, eased{false};
    uint8_t scan_fails{0}, open_fails{0}, refusals{0};
    esp_gatt_if_t client_if{ESP_GATT_IF_NONE};
    uint16_t conn_id{0};
    esp_ble_addr_type_t type{BLE_ADDR_TYPE_PUBLIC};
    Note best;
    bool best_set{false};
    uint32_t best_ms{0};
    int8_t far_dbm{-128};
    bool said_not_pairing{false}, said_away{false}, said_pointer{false}, said_identity{false};
    bool paired{false};
    esp_bd_addr_t bond{};  // the address its pairing is filed under
    bool known{false};     // its reports have been read
    std::vector<Hid> hids;
    std::vector<Report> reports;
    uint16_t maker_handle{0};
    uint8_t maker[7]{};
    size_t step{0};
    uint32_t presses{0}, skipped{0};
    uint32_t burst_ms{0}, raw_ms{0};
    uint8_t burst{0};
    uint32_t advert{0};  // a hash of the last one logged

    // ── On the stack's task ─────────────────────────────────────────────────

    void leave(const Note &n, uint8_t spare = 0) {
        const uint8_t at = head.load(std::memory_order_relaxed);
        const uint8_t used = (uint8_t) ((at + RING - tail.load(std::memory_order_acquire)) % RING);
        if (used + 1 + spare >= RING) {
            dropped.fetch_add(1);
            return;
        }
        ring[at] = n;
        head.store((uint8_t) ((at + 1) % RING), std::memory_order_release);
    }

    // This component's own advert as it goes out (raw_adv_data), up to what it says it is.
    template<typename R> static bool is_own_kind(const R &r) {
        static const uint8_t OURS[] = {0x02, 0x01, 0x06, 0x03, 0x03, 0x12, 0x18, 0x03, 0x19};
        return r.adv_data_len == sizeof(OURS) + 2 && memcmp(r.ble_adv, OURS, sizeof(OURS)) == 0 &&
               r.ble_addr_type == BLE_ADDR_TYPE_RANDOM;
    }

    template<typename R> void see(const R &r) {
        if (r.search_evt != ESP_GAP_SEARCH_INQ_RES_EVT) return;
        Note n;
        n.direct = r.ble_evt_type == ESP_BLE_EVT_CONN_DIR_ADV;
        if (!n.direct && r.ble_evt_type != ESP_BLE_EVT_CONN_ADV) return;
        memcpy(n.from, r.bda, sizeof(n.from));
        n.type = (uint8_t) r.ble_addr_type;
        n.rssi = (int8_t) r.rssi;
        const uint8_t now = stage.load();
        if (now == AWAY) {
            if (memcmp(r.bda, kb.learn_addr_, sizeof(esp_bd_addr_t)) != 0) return;
            n.len = std::min<uint8_t>(r.adv_data_len, sizeof(n.data));
            memcpy(n.data, r.ble_adv, n.len);
        } else if (now == LOOKING) {
            RemoteAdvert a;
            a.read(r.ble_adv, r.adv_data_len);
            a.read(r.ble_adv + r.adv_data_len, r.scan_rsp_len);
            if (kb.learn_only_set_) {
                if (memcmp(r.bda, kb.learn_only_.data(), sizeof(esp_bd_addr_t)) != 0) return;
            } else if (n.direct || !a.has_keys || is_own_kind(r)) {
                return;
            }
            n.remote = a.remote;
            n.pairing = a.pairing;
            static_assert(sizeof(a.name) <= sizeof(n.data), "a name fits a note");
            memcpy(n.data, a.name, sizeof(a.name));
            if (!n.direct) n.advert_len = std::min<uint8_t>(r.adv_data_len, sizeof(n.advert));
            memcpy(n.advert, r.ble_adv, n.advert_len);
        } else {
            return;
        }
        leave(n, SPARE);
    }

    bool gap(esp_gap_ble_cb_event_t event, const esp_ble_gap_cb_param_t *param) {
        Note n;
        switch (event) {
            case ESP_GAP_BLE_SCAN_RESULT_EVT:
                see(param->scan_rst);
                return true;
            case ESP_GAP_BLE_SCAN_PARAM_SET_COMPLETE_EVT:
            case ESP_GAP_BLE_SCAN_START_COMPLETE_EVT:
                n.what = Note::SCAN_FAILED;
                if ((event == ESP_GAP_BLE_SCAN_START_COMPLETE_EVT ? param->scan_start_cmpl.status : param->scan_param_cmpl.status) !=
                    ESP_BT_STATUS_SUCCESS)
                    leave(n);
                return true;
            // An advert asked for just before this began stays unsent, as in wake_heard_().
            case ESP_GAP_BLE_ADV_DATA_RAW_SET_COMPLETE_EVT:
            case ESP_GAP_BLE_SCAN_RSP_DATA_RAW_SET_COMPLETE_EVT:
                return true;
            case ESP_GAP_BLE_AUTH_CMPL_EVT: {
                const auto &a = param->ble_security.auth_cmpl;
                n.what = Note::PAIRED;
                n.status = a.success ? 0 : a.fail_reason != 0 ? a.fail_reason : 0xFF;
                memcpy(n.from, a.bd_addr, sizeof(n.from));
                leave(n);
                return true;
            }
            default:
                return false;
        }
    }

    void client(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if, const esp_ble_gattc_cb_param_t *param) {
        Note n;
        uint8_t spare = 0;
        switch (event) {
            case ESP_GATTC_REG_EVT:
                if (param->reg.app_id != LEARN_APP) return;
                n.what = Note::APP;
                n.status = (uint8_t) param->reg.status;
                n.handle = gattc_if;
                break;
            case ESP_GATTC_OPEN_EVT:
                n.what = Note::OPENED;
                n.status = (uint8_t) param->open.status;
                n.handle = param->open.conn_id;
                break;
            case ESP_GATTC_CLOSE_EVT:
                n.what = Note::GONE;
                n.status = (uint8_t) param->close.reason;
                break;
            case ESP_GATTC_CANCEL_OPEN_EVT:
                n.what = Note::GONE;
                break;
            case ESP_GATTC_SEARCH_CMPL_EVT:
                n.what = Note::SEARCHED;
                n.status = (uint8_t) param->search_cmpl.status;
                break;
            case ESP_GATTC_READ_CHAR_EVT:
            case ESP_GATTC_READ_DESCR_EVT:
                n.what = Note::READ;
                n.status = (uint8_t) param->read.status;
                n.handle = param->read.handle;
                value_len = n.status != ESP_GATT_OK || param->read.value == nullptr
                                ? 0
                                : std::min<uint16_t>(param->read.value_len, sizeof(value));
                if (value_len > 0) memcpy(value, param->read.value, value_len);
                break;
            case ESP_GATTC_WRITE_DESCR_EVT:
                n.what = Note::WROTE;
                n.status = (uint8_t) param->write.status;
                n.handle = param->write.handle;
                break;
            case ESP_GATTC_NOTIFY_EVT:
                n.what = Note::BUTTON;
                n.handle = param->notify.handle;
                n.len = std::min<uint16_t>(param->notify.value_len, sizeof(n.data));
                if (n.len > 0) memcpy(n.data, param->notify.value, n.len);
                spare = SPARE;
                break;
            default:
                return;
        }
        leave(n, spare);
    }

    // ── From loop() ─────────────────────────────────────────────────────────

    bool take(Note &n) {
        const uint8_t at = tail.load(std::memory_order_relaxed);
        if (at == head.load(std::memory_order_acquire)) return false;
        n = ring[at];
        tail.store((uint8_t) ((at + 1) % RING), std::memory_order_release);
        return true;
    }

    void progress() { quiet_ms = millis(); }

    // From the active slot's own address, which a remote keeps as its TV's while it is
    // paired, and calls when a button is pressed.
    void scan() {
        esp_ble_scan_params_t params = {};
        // An answer to a scan has the name. One that comes back is in more of a hurry.
        params.scan_type = stage == AWAY ? BLE_SCAN_TYPE_PASSIVE : BLE_SCAN_TYPE_ACTIVE;
        params.own_addr_type = BLE_ADDR_TYPE_RANDOM;
        params.scan_filter_policy = BLE_SCAN_FILTER_ALLOW_ALL;
        params.scan_interval = 0xA0;  // 50 ms in every 100, as for wake:listen
        params.scan_window = 0x50;
        params.scan_duplicate = BLE_SCAN_DUPLICATE_ENABLE;
        if (scanning) esp_ble_gap_stop_scanning();
        esp_ble_gap_set_scan_params(&params);
        esp_ble_gap_start_scanning(0);  // until stopped
        scanning = true;
        scan_ms = millis();
    }

    void start(uint32_t seconds) {
        began_ms = quiet_ms = looking_ms = millis();
        patience_ms = seconds * 1000;
        s_keyboard = &kb;
        esp_ble_gattc_register_callback(client_event);
        esp_ble_gattc_app_register(LEARN_APP);
        esp_ble_gap_set_rand_addr(kb.slot_addrs_[kb.active_slot_]);
        scan();
    }

    // One pass of the keyboard's loop(). False once it is over.
    bool pass() {
        Note n;
        while (take(n)) heard(n);
        const uint32_t now = millis();
        switch (stage.load()) {
            case LOOKING:
                look(now);
                break;
            case AWAY:
                if (now - scan_ms >= RESCAN_MS) scan();
                break;
            case ENDING:
                if (kb.learn_linked_.load() && !hung_up) {
                    hung_up = true;
                    esp_ble_gap_disconnect(kb.learn_addr_);
                }
                return (kb.learn_linked_.load() || opening) && now - ending_ms < 3000;
            default:
                break;
        }
        for (auto &r : reports) waited(r, now);
        // Not `now`: found() may have set quiet_ms after it.
        if (stage != ENDING && millis() - quiet_ms >= patience_ms) end();
        return true;
    }

    void end() {
        if (stage == ENDING) return;
        if (scanning) esp_ble_gap_stop_scanning();
        scanning = false;
        if (opening) {
            esp_ble_gattc_cancel_open_params_t params = {};
            params.gattc_if = client_if;
            memcpy(params.remote_bda, kb.learn_addr_, sizeof(esp_bd_addr_t));
            esp_ble_gattc_cancel_open(&params);
        }
        ending_ms = millis();
        stage = ENDING;
    }

    void heard(const Note &n) {
        switch (n.what) {
            case Note::SEEN:
                if (stage == LOOKING) consider(n);
                else if (stage == AWAY) returned(n);
                break;
            case Note::SCAN_FAILED:
                // The next one may work.
                if (++scan_fails < 3) break;
                ESP_LOGW(TAG, "Bluetooth refused the scan");
                end();
                break;
            case Note::APP:
                if (n.status == ESP_GATT_OK) {
                    client_if = (esp_gatt_if_t) n.handle;
                } else {
                    ESP_LOGW(TAG, "Bluetooth refused another connection (0x%02X)", n.status);
                    end();
                }
                break;
            case Note::OPENED:
                opened(n);
                break;
            case Note::PAIRED:
                pairing_over(n);
                break;
            case Note::SEARCHED:
                if (stage != SEARCHING) break;
                ESP_LOGD(TAG, "The search ended with 0x%02X", n.status);
                // All that was read stays true. Only its reports are asked for again.
                if (known) {
                    step = hids.size() + 1 + reports.size();
                } else {
                    collect();
                    step = 0;
                }
                stage = READING;
                next();
                break;
            case Note::READ:
                if (stage != READING) break;
                got(n);
                next();
                break;
            case Note::WROTE:
                if (stage != READING) break;
                if (n.status != ESP_GATT_OK) {
                    ESP_LOGD(TAG, "Its report at 0x%04X stays off (0x%02X)", n.handle, n.status);
                }
                next();
                break;
            case Note::BUTTON:
                if (known && stage != ENDING) button(n);
                break;
            case Note::GONE:
                opening = false;
                ESP_LOGD(TAG, "The connection ended (0x%02X)", n.status);
                if (stage == LOOKING || stage == AWAY || stage == ENDING) break;
                if (known && !said_away) {
                    said_away = true;
                    ESP_LOGI(TAG, "The remote let go, to save its battery. It connects again when a button is pressed");
                }
                again();
                break;
        }
    }

    // Back to looking: for the remote itself once it has been paired with, or for any.
    void again() {
        for (auto &r : reports) r.downs = 0;
        best_set = false;
        looking_ms = millis();
        stage = paired ? AWAY : LOOKING;
        scan();
    }

    // One that could be it.
    void consider(const Note &n) {
        char addr[18];
        format_bd_addr(n.from, addr);
        if (!kb.learn_only_set_) {
            if (kb.find_slot_for_peer(n.from) >= 0) return;  // a host of this keyboard
            if (!n.pairing) {
                if (n.remote && !said_not_pairing) {
                    said_not_pairing = true;
                    ESP_LOGI(TAG, "\"%s\" (%s) is a remote, but not in pairing mode", (const char *) n.data, addr);
                }
                return;
            }
            if (!n.remote && n.rssi < OTHER_DBM) {
                far_dbm = std::max(far_dbm, n.rssi);
                return;
            }
        }
        const uint32_t now = millis();
        // A scan that was on before this one heard it without its name.
        if (best_set && best.data[0] == 0 && memcmp(best.from, n.from, sizeof(best.from)) == 0)
            memcpy(best.data, n.data, sizeof(best.data));
        if (best_set && (best.remote != n.remote ? best.remote : best.rssi >= n.rssi)) return;
        if (!best_set || best.remote != n.remote) best_ms = now;
        best = n;
        best_set = true;
    }

    void look(uint32_t now) {
        if (best_set && client_if != ESP_GATT_IF_NONE &&
            (kb.learn_only_set_ || (best.remote ? now - best_ms >= REMOTE_MS : now - looking_ms >= OTHER_MS))) {
            // Not while a host is being paired with, or its pairing could be taken for this one.
            const bool host_busy = kb.is_connected_ && !kb.link_secure_.load() && !kb.host_ready_();
            if (!host_busy || now - began_ms >= 10000) {
                found(best);
                return;
            }
        }
        if (now - scan_ms >= RESCAN_MS) scan();
    }

    void found(const Note &n) {
        char addr[18];
        format_bd_addr(n.from, addr);
        // Left by a restart half-way. The stack doesn't pair anew over a pairing it has.
        esp_bd_addr_t old;
        memcpy(old, n.from, sizeof(old));
        if (kb.peer_is_bonded(old)) {
            esp_ble_remove_bond_device(old);
        } else if (esp_ble_get_bond_device_num() >= BONDS_MAX) {
            // One more would push the oldest out, and with it a host.
            ESP_LOGW(TAG, "Found \"%s\" (%s), but all %d places for a pairing are taken. Forget a host first",
                     (const char *) n.data, addr, BONDS_MAX);
            end();
            return;
        }
        ESP_LOGI(TAG, "Found \"%s\" (%s), %d dBm: connecting", (const char *) n.data, addr, n.rssi);
        if (!eased) {
            // Before it connects, as it may ask to pair at once.
            kb.learn_security_(true);
            eased = true;
            progress();  // only this once, or one that never pairs would keep it going
        }
        connect(n);
    }

    // It was paired with here, and calls again. What it calls with is what it would send
    // its TV in standby.
    void returned(const Note &n) {
        uint32_t hash = 2166136261u ^ n.direct;
        for (uint8_t i = 0; i < n.len; i++) hash = (hash ^ n.data[i]) * 16777619u;
        if (hash != advert) {
            advert = hash;
            char bytes[3 * ESP_BLE_ADV_DATA_LEN_MAX + 1];
            if (n.direct) ESP_LOGI(TAG, "It called directly, as it would its TV in standby. That has no bytes to copy");
            else ESP_LOGI(TAG, "It called with \"%s\", as it would its TV in standby", hex(n.data, n.len, bytes));
        }
        connect(n);
    }

    void connect(const Note &n) {
        if (scanning) esp_ble_gap_stop_scanning();
        scanning = false;
        memcpy(kb.learn_addr_, n.from, sizeof(esp_bd_addr_t));
        type = (esp_ble_addr_type_t) n.type;
        // 15-30 ms, and four seconds of silence before the link counts as lost.
        esp_ble_gap_set_prefer_conn_params(kb.learn_addr_, 12, 24, 0, 400);
        stage = OPENING;
        opening = esp_ble_gattc_open(client_if, kb.learn_addr_, type, true) == ESP_OK;
        if (opening) return;
        Note failed;
        failed.status = 0xFF;
        opened(failed);
    }

    void opened(const Note &n) {
        opening = false;
        if (stage != OPENING) return;  // being ended, which hangs up
        if (n.status != ESP_GATT_OK) {
            ESP_LOGW(TAG, "It didn't connect (0x%02X)", n.status);
            if (++open_fails >= 5) end();
            else again();
            return;
        }
        open_fails = 0;
        conn_id = n.handle;
        if (!paired) {
            ESP_LOGI(TAG, "Connected: pairing");
            stage = PAIRING;
            esp_ble_set_encryption(kb.learn_addr_, ESP_BLE_SEC_ENCRYPT);
            return;
        }
        // It keeps what it was asked for, and sends the press that brought it back as soon
        // as the link is encrypted. So the stack has to know now where that goes.
        if (known)
            for (auto &r : reports)
                if (r.input) esp_ble_gattc_register_for_notify(client_if, kb.learn_addr_, r.handle);
        esp_ble_set_encryption(kb.learn_addr_, ESP_BLE_SEC_ENCRYPT);
        search();
    }

    void search() {
        stage = SEARCHING;
        esp_ble_gattc_search_service(client_if, conn_id, nullptr);
    }

    void pairing_over(const Note &n) {
        if (n.status != 0) {
            ESP_LOGW(TAG, "The remote didn't pair (0x%02X)", n.status);
            if (stage != PAIRING) return;
            if (++refusals >= 3) end();
            else esp_ble_gap_disconnect(kb.learn_addr_);  // and when that is done, once more
            return;
        }
        memcpy(bond, n.from, sizeof(bond));
        paired = true;
        if (stage != PAIRING) return;
        progress();
        ESP_LOGI(TAG, "Paired: reading what its buttons send");
        search();
    }

    static bool is(const esp_bt_uuid_t &uuid, uint16_t v) { return uuid.len == ESP_UUID_LEN_16 && uuid.uuid.uuid16 == v; }

    // What there is to ask it for: its keys, and who made it. Nothing else of it is touched:
    // a remote can have a service of its own for updating its firmware.
    void collect() {
        hids.clear();
        reports.clear();
        maker_handle = 0;
        for (uint16_t i = 0;; i++) {
            esp_gattc_service_elem_t service;
            uint16_t count = 1;
            if (esp_ble_gattc_get_service(client_if, conn_id, nullptr, &service, &count, i) != ESP_GATT_OK || count == 0) break;
            const bool keys = is(service.uuid, ESP_GATT_UUID_HID_SVC);
            if ((!keys && !is(service.uuid, ESP_GATT_UUID_DEVICE_INFO_SVC)) || service.end_handle < service.start_handle) continue;
            count = (uint16_t) std::min<uint32_t>((uint32_t) service.end_handle - service.start_handle + 1, ATTRIBUTES_MAX);
            std::unique_ptr<esp_gattc_db_elem_t[]> db(new (std::nothrow) esp_gattc_db_elem_t[count]);
            if (!db || esp_ble_gattc_get_db(client_if, conn_id, service.start_handle, service.end_handle, db.get(), &count) != ESP_GATT_OK)
                continue;
            if (keys) hids.emplace_back();
            bool ours = false;  // the descriptors that come next are the last report's
            for (uint16_t j = 0; j < count; j++) {
                const auto &e = db[j];
                if (e.type == ESP_GATT_DB_DESCRIPTOR && ours) {
                    if (is(e.uuid, ESP_GATT_UUID_CHAR_CLIENT_CONFIG)) reports.back().config = e.attribute_handle;
                    if (is(e.uuid, ESP_GATT_UUID_RPT_REF_DESCR)) reports.back().reference = e.attribute_handle;
                }
                if (e.type != ESP_GATT_DB_CHARACTERISTIC) continue;
                ours = false;
                if (is(e.uuid, ESP_GATT_UUID_PNP_ID)) maker_handle = e.attribute_handle;
                if (!keys) continue;
                if (is(e.uuid, ESP_GATT_UUID_HID_REPORT_MAP)) hids.back().handle = e.attribute_handle;
                if (!is(e.uuid, ESP_GATT_UUID_HID_REPORT) || !(e.properties & ESP_GATT_CHAR_PROP_BIT_NOTIFY) || reports.size() >= REPORTS_MAX)
                    continue;
                ours = true;
                reports.emplace_back();
                reports.back().handle = e.attribute_handle;
                reports.back().hid = (uint8_t) (hids.size() - 1);
            }
        }
        ESP_LOGD(TAG, "It has %u set(s) of keys and %u report(s). %u bytes of memory are free", (unsigned) hids.size(),
                 (unsigned) reports.size(), (unsigned) heap_caps_get_free_size(MALLOC_CAP_8BIT));
    }

    // The next thing to ask for: each description, who made it, which report is which, and
    // then the reports themselves. One at a time, as the stack takes no more.
    void next() {
        while (true) {
            size_t i = step++;
            if (i < hids.size()) {
                if (hids[i].handle != 0 && read(hids[i].handle)) return;
                continue;
            }
            i -= hids.size();
            if (i == 0) {
                if (maker_handle != 0 && read(maker_handle)) return;
                continue;
            }
            i--;
            if (i < reports.size()) {
                if (reports[i].reference != 0 &&
                    esp_ble_gattc_read_char_descr(client_if, conn_id, reports[i].reference, ESP_GATT_AUTH_REQ_NONE) == ESP_OK)
                    return;
                continue;
            }
            i -= reports.size();
            if (i >= reports.size()) break;
            Report &r = reports[i];
            if (!r.input || r.config == 0) continue;
            esp_ble_gattc_register_for_notify(client_if, kb.learn_addr_, r.handle);
            uint8_t on[2] = {1, 0};
            if (esp_ble_gattc_write_char_descr(client_if, conn_id, r.config, sizeof(on), on, ESP_GATT_WRITE_TYPE_RSP,
                                               ESP_GATT_AUTH_REQ_NONE) == ESP_OK)
                return;
        }
        stage = READY;
        if (known) return;
        if (reports.empty()) {
            ESP_LOGW(TAG, "It has no buttons to read over Bluetooth");
            end();
            return;
        }
        known = true;
        progress();
        describe();
        ESP_LOGI(TAG, "Ready: press its buttons one by one. Each is logged as the step that sends it");
    }

    bool read(uint16_t handle) { return esp_ble_gattc_read_char(client_if, conn_id, handle, ESP_GATT_AUTH_REQ_NONE) == ESP_OK; }

    void got(const Note &n) {
        if (n.status != ESP_GATT_OK) {
            ESP_LOGD(TAG, "It doesn't give what is at 0x%04X (0x%02X)", n.handle, n.status);
            return;
        }
        for (auto &h : hids)
            if (h.handle == n.handle) h.map.assign(value, value + value_len);
        if (n.handle == maker_handle) memcpy(maker, value, std::min<size_t>(value_len, sizeof(maker)));
        for (auto &r : reports) {
            if (r.reference != n.handle || value_len < 2) continue;
            r.id = value[0];
            r.input = value[1] == 1;  // the others are what a host sends
        }
    }

    static const char *hex(const uint8_t *data, size_t len, char *out) {
        out[0] = 0;
        for (size_t i = 0; i < len; i++) snprintf(out + 3 * i, 4, i + 1 < len ? "%02X " : "%02X", data[i]);
        return out;
    }

    // For whoever wants to add what this keyboard can't send.
    void describe() {
        ESP_LOGD(TAG, "Maker %04X, product %04X, version %04X", maker[1] | maker[2] << 8, maker[3] | maker[4] << 8,
                 maker[5] | maker[6] << 8);
        for (auto &r : reports)
            ESP_LOGD(TAG, "Report %u at 0x%04X%s", r.id, r.handle, r.input ? "" : ", not sent");
        for (auto &h : hids) {
            for (size_t at = 0; at < h.map.size(); at += 32) {
                char bytes[3 * 32 + 1];
                ESP_LOGD(TAG, "Description: %s", hex(h.map.data() + at, std::min<size_t>(32, h.map.size() - at), bytes));
            }
        }
    }

    // Eight lines a second is more than anybody presses.
    bool may_log() {
        const uint32_t now = millis();
        if (now - burst_ms >= 1000) {
            burst_ms = now;
            burst = 0;
        }
        if (burst >= 8) {
            skipped++;
            return false;
        }
        burst++;
        return true;
    }

    void button(const Note &n) {
        Report *r = nullptr;
        for (auto &one : reports)
            if (one.handle == n.handle) r = &one;
        if (r == nullptr) return;
        progress();
        HidDown down[DOWN_MAX];
        const auto &map = hids[r->hid].map;
        const int count = hid_report_down(map.data(), map.size(), r->id, n.data, n.len, down, DOWN_MAX);
        const bool blank = std::all_of(n.data, n.data + n.len, [](uint8_t b) { return b == 0; });
        if (count < 1 && blank) {
            r->downs = 0;
            let_go(*r, n);
            return;
        }
        if (count < 1 || count > DOWN_MAX) {
            unread(*r, n);
            return;
        }
        const uint32_t now = millis();
        uint8_t modifiers = 0, other = 0, steps = 0;
        for (int i = 0; i < count; i++) {
            if (down[i].usage >= 0x0700E0 && down[i].usage <= 0x0700E7) modifiers |= (uint8_t) (1 << (down[i].usage & 7));
            else other++;
        }
        for (int i = 0; i < count; i++) {
            char step_text[24];
            if (hid_is_pointer(down[i].usage) || hid_step(down[i], modifiers, step_text, sizeof(step_text))) steps++;
        }
        bool new_modifier = false, new_code = false;
        std::vector<uint8_t> own;
        const char *why = nullptr;
        const bool codes = steps == 0 && other > 0 && can_send(*r, own, why);
        for (int i = 0; i < count; i++) {
            const HidDown &d = down[i];
            bool held = false;
            for (uint8_t j = 0; j < r->downs; j++) held = held || (r->down[j].same(d) && (!d.relative || now - r->at_ms < REPEAT_MS));
            if (held) continue;
            if (d.usage >= 0x0700E0 && d.usage <= 0x0700E7) new_modifier = true;
            else if (hid_is_pointer(d.usage)) pointer();
            else if (codes) new_code = true;
            else pressed(*r, d, modifiers, n, why);
        }
        if (new_modifier && other == 0 && may_log()) {
            presses++;
            ESP_LOGI(TAG, "Button: combo:0x%02X:0x00", modifiers);
        }
        if (codes && n.data[0] == 0) let_go(*r, n);
        else if (new_code) code(*r, n);
        std::copy(down, down + count, r->down);
        r->downs = (uint8_t) count;
        r->at_ms = now;
    }

    void pressed(const Report &r, const HidDown &d, uint8_t modifiers, const Note &n, const char *why) {
        if (!may_log()) return;
        presses++;
        char step_text[24], bytes[3 * ESP_BLE_ADV_DATA_LEN_MAX + 1];
        if (hid_step(d, modifiers, step_text, sizeof(step_text))) {
            ESP_LOGI(TAG, "Button: %s", step_text);
            return;
        }
        const uint16_t page = d.usage >> 16;
        ESP_LOGI(TAG, "Button: %s %04X:%04X = %d (report %u: %s), which this keyboard can't send%s%s",
                 page >= 0xFF00 ? "the maker's own code" : "code", page, (unsigned) (d.usage & 0xFFFF), (int) d.value, r.id,
                 hex(n.data, n.len, bytes), why == nullptr ? "" : ": ", why == nullptr ? "" : why);
    }

    // ── Codes of the maker's own ──
    // No step of the keyboard's own sends them, so the whole report is the step. The TV has
    // to know of that report, which is what remote_codes: in the YAML is for.

    // Whether that can be, with the report's description in `own`, or what is in the way.
    bool can_send(const Report &r, std::vector<uint8_t> &own, const char *&why) const {
        const auto &map = hids[r.hid].map;
        const HidPart part = hid_part(map.data(), map.size(), r.id);
        own.assign(map.begin() + part.at, map.begin() + part.at + part.len);
        if (part.needs_page) own.insert(own.begin(), {0x06, (uint8_t) (part.page & 0xFF), (uint8_t) (part.page >> 8)});
        why = r.id == 0              ? "the report has no number"
              : r.id <= OWN_REPORTS  ? "it has a report with that number itself"
              : part.len == 0        ? "the report is described together with others"
              : part.needs_more      ? "the report's description leans on others"
              : part.bits == 0 || part.bits % 8 != 0 || part.bits > 8 * REMOTE_REPORT_LEN
                                     ? "the report isn't 1 to 20 whole bytes"
              : own.size() > REMOTE_CODES_LEN ? "the report's description is too long"
                                             : nullptr;
        return why == nullptr;
    }

    // With something in its first byte, which is where these remotes have the button.
    void code(Report &r, const Note &n) {
        r.coded = r.is_down = true;
        r.since_ms = millis();
        r.rest_len = 0;
        say_code(n.data, n.len);
    }

    // With nothing there: it was let go, or the remote says something else, as some do
    // before a press. Unless its codes begin with a 0, which shows when nothing better
    // comes (waited()).
    void let_go(Report &r, const Note &n) {
        const bool blank = std::all_of(n.data, n.data + n.len, [](uint8_t b) { return b == 0; });
        if (!r.is_down && (r.coded || blank)) return;
        r.rest_len = blank ? 0 : (uint8_t) std::min<size_t>(n.len, sizeof(r.rest));
        memcpy(r.rest, n.data, r.rest_len);
        if (r.is_down) say_needs(r);
        else r.since_ms = millis();
        r.is_down = false;
    }

    // From pass(), for each report.
    void waited(Report &r, uint32_t now) {
        const int32_t since = (int32_t) (now - r.since_ms);
        if (r.is_down && since >= (int32_t) RELEASE_MS) {
            say_needs(r);
        } else if (!r.coded && r.rest_len > 0 && since >= (int32_t) REST_MS) {
            say_code(r.rest, r.rest_len);
            r.rest_len = 0;
            say_needs(r);
        }
    }

    void say_code(const uint8_t *data, size_t len) {
        if (!may_log()) return;
        presses++;
        while (len > 1 && data[len - 1] == 0) len--;  // the step fills up with zeros
        char bytes[3 * ESP_BLE_ADV_DATA_LEN_MAX + 1];
        ESP_LOGI(TAG, "Button: remote:%s", hex(data, len, bytes));
    }

    // Once a report: what the TV has to be told of it.
    void say_needs(Report &r) {
        std::vector<uint8_t> own;
        const char *why;
        if (r.needs_said || !can_send(r, own, why)) return;
        r.needs_said = true;
        char text[3 * (REMOTE_CODES_LEN + REMOTE_REPORT_LEN) + 12];
        hex(own.data(), own.size(), text);
        if (r.rest_len > 0) {
            strcat(text, " release ");
            hex(r.rest, r.rest_len, text + strlen(text));
        }
        ESP_LOGI(TAG, "To send that, put this in the TV's hosts: entry in the YAML: remote_codes: \"%s\"", text);
        say_identity();
    }

    // For a TV that takes them from its own remote alone: how to look like that. `best` is
    // the one that was found, and stays it once that has been paired with.
    void say_identity() {
        if (said_identity || best.data[0] == 0) return;
        said_identity = true;
        char ids[3 * sizeof(maker) + 1], advert_text[3 * ESP_BLE_ADV_DATA_LEN_MAX + 1];
        hex(maker, maker[0] == 0 ? 0 : sizeof(maker), ids);
        hex(best.advert, best.advert_len, advert_text);
        ESP_LOGI(TAG, "If the TV takes that from its own remote only, add this too, and pair again: remote_identity: \"%s | %s | %s\"",
                 (const char *) best.data, ids, advert_text);
    }

    void pointer() {
        if (said_pointer) return;
        said_pointer = true;
        ESP_LOGI(TAG, "It moves a pointer too, which isn't logged");
    }

    // Something else than keys. A microphone sends a hundred of these a second.
    void unread(const Report &r, const Note &n) {
        const uint32_t now = millis();
        if ((raw_ms != 0 && now - raw_ms < 1000) || !may_log()) {
            skipped++;
            return;
        }
        raw_ms = now | 1;
        char bytes[3 * ESP_BLE_ADV_DATA_LEN_MAX + 1];
        ESP_LOGI(TAG, "Sent as no known button (report %u): %s", r.id, hex(n.data, n.len, bytes));
    }

    // It is over: no callback uses this any more.
    void close() {
        if (paired) esp_ble_remove_bond_device(bond);
        if (client_if != ESP_GATT_IF_NONE) esp_ble_gattc_app_unregister(client_if);
        if (eased) kb.learn_security_(false);
        const unsigned lost = skipped + dropped.load();
        for (auto &r : reports)
            if (r.coded) say_needs(r);  // when it is over before the button was let go
        if (known) {
            ESP_LOGI(TAG, "Done: %u press(es) logged. The remote is no longer paired here, so pair it with its TV again",
                     (unsigned) presses);
            if (lost > 0) ESP_LOGI(TAG, "%u more came too fast to log", lost);
            ESP_LOGI(TAG, "A button that logged nothing most likely sends infrared only");
        } else if (paired) {
            ESP_LOGW(TAG, "The remote paired, but what its buttons send couldn't be read. Pair it with its TV again");
        } else if (refusals > 0) {
            ESP_LOGW(TAG, "The remote wouldn't pair. Some take nothing but their own TV");
        } else if (eased) {
            ESP_LOGW(TAG, "The remote was found, but didn't answer");
        } else {
            ESP_LOGW(TAG, "No remote was found. It has to be in pairing mode, and its TV off or out of reach");
            if (far_dbm > -128)
                ESP_LOGI(TAG, "A keyboard or the like was, at %d dBm. If that was it, hold it closer: %d dBm or stronger", far_dbm,
                         OTHER_DBM);
        }
    }
};

// ── Bluetooth's handlers ─────────────────────────────────────────────────────

// Whose pairing it is. The remote may be filed under another address than it connected
// from, so anything that is no host's is taken for it, while it is connected.
bool EspidfBleKeyboard::learn_is_remote_(const esp_bd_addr_t addr) const {
    if (!learn_linked_.load()) return false;
    if (memcmp(addr, learn_link_, sizeof(esp_bd_addr_t)) == 0) return true;
    return memcmp(addr, peer_addr_, sizeof(esp_bd_addr_t)) != 0 && find_slot_for_peer(addr) < 0;
}

bool EspidfBleKeyboard::learn_gap_(esp_gap_ble_cb_event_t event, const esp_ble_gap_cb_param_t *param) {
    const bool pairing = event == ESP_GAP_BLE_AUTH_CMPL_EVT;
    if (pairing && !learn_is_remote_(param->ble_security.auth_cmpl.bd_addr)) return false;
    // Said before the pointer is read, so learn_loop_() never frees what is in use here.
    learner_used_.store(true);
    Learner *l = learner_.load();
    const bool taken = l != nullptr && l->gap(event, param);
    learner_used_.store(false);
    return taken || pairing;
}

// The link this keyboard made itself is the remote's. Known by its address from then on,
// also when the learning is over before the link is.
bool EspidfBleKeyboard::learn_server_(esp_gatts_cb_event_t event, const esp_ble_gatts_cb_param_t *param) {
    if (event == ESP_GATTS_CONNECT_EVT && param->connect.link_role == 0) {
        memcpy(learn_link_, param->connect.remote_bda, sizeof(esp_bd_addr_t));
        learn_linked_.store(true);
        return true;
    }
    if (event == ESP_GATTS_DISCONNECT_EVT && learn_linked_.load() &&
        memcmp(param->disconnect.remote_bda, learn_link_, sizeof(esp_bd_addr_t)) == 0) {
        learn_linked_.store(false);
        return true;
    }
    return false;
}

void EspidfBleKeyboard::learn_client_(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if,
                                      const esp_ble_gattc_cb_param_t *param) {
    learner_used_.store(true);
    if (Learner *l = learner_.load()) l->client(event, gattc_if, param);
    learner_used_.store(false);
}

// ── From loop() ──────────────────────────────────────────────────────────────

void EspidfBleKeyboard::learn_begin_(uint32_t seconds) {
    if (Learner *l = learner_.load()) {
        if (l->stage == Learner::ENDING) return;
        l->patience_ms = seconds * 1000;
        l->progress();
        ESP_LOGI(TAG, "Still at it: over after %u s without a button", (unsigned) seconds);
        return;
    }
    if (learn_linked_.load()) {
        ESP_LOGW(TAG, "The last remote is still connected. Try again in a moment");
        return;
    }
    const size_t room = heap_caps_get_free_size(MALLOC_CAP_8BIT);
    auto *l = room < LEARN_HEAP ? nullptr : new (std::nothrow) Learner(*this);
    if (l == nullptr) {
        ESP_LOGW(TAG, "Not enough memory to learn a remote: %u bytes are free, and it takes %u", (unsigned) room,
                 (unsigned) LEARN_HEAP);
        return;
    }
#ifdef USE_BLE_KB_WAKE_LISTEN
    wake_listen_end_();
#endif
    ESP_LOGI(TAG, "Looking for a remote for %u s: put it in pairing mode, close to the ESP32", (unsigned) seconds);
    learner_.store(l);
    wake_now_.store(WAKE_ON | WAKE_LEARN);
    wake_apply_();
    l->start(seconds);
}

// True while it runs.
bool EspidfBleKeyboard::learn_loop_() {
    Learner *l = learner_.load();
    if (l->pass()) return true;
    learner_.store(nullptr);
    while (learner_used_.load()) vTaskDelay(1);
    l->close();
    delete l;
    wake_now_.store(0);
    wake_apply_();
    return false;
}

// From whichever task runs the chain. Passed on as run_wake_() does.
void EspidfBleKeyboard::run_learn_(const std::string &rest) {
    long seconds = LEARN_SECONDS;
    if (rest.size() > 6) {
        char *end = nullptr;
        const long given = strtol(rest.c_str() + 6, &end, 10);
        if (end != rest.c_str() + 6) seconds = std::clamp<long>(given, 1, LEARN_MAX_SECONDS);
    }
    wake_ask_.store(WAKE_ON | WAKE_LEARN | (uint32_t) seconds);
    if (xTaskGetCurrentTaskHandle() == loop_task_) wake_poll_();
}

}  // namespace espidf_ble_keyboard
}  // namespace esphome

#endif  // USE_BLE_KB_REMOTE_LEARN
