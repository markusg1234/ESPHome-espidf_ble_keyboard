// Wake packets: the Bluetooth advert that turns a TV on, sent with `wake:<name>`.
// Built only when the YAML has wake_packets: or wake_listen: (USE_BLE_KB_WAKE), or
// remote_learn:, which keeps the radio quiet the same way (remote_learn.cpp).
//
// A TV in standby keeps a Bluetooth chip awake that waits for one advert, the one its
// own remote sends when a key is pressed. What is in it differs from make to make, so
// the packets are in the YAML, as bytes.
//
// A packet goes out in place of the keyboard's own advertising, for a few seconds.
// do_start_advertising() asks wake_advert_() first, so whatever restarts advertising
// meanwhile (a host leaving, a host switch) carries on with the packet, and loop()
// brings the usual advertising back when its time is up or the TV has connected.
//
// `wake:listen` (USE_BLE_KB_WAKE_LISTEN) logs the packets sent nearby, to find out
// what a TV's own remote sends.
#include "espidf_ble_keyboard.h"

#ifdef USE_BLE_KB_WAKE

#include "esphome/core/log.h"

#include "esp_mac.h"

#include <algorithm>
#include <cstdlib>
#include <new>

namespace esphome {
namespace espidf_ble_keyboard {

static const char *const TAG = "espidf_ble_keyboard.wake";

void EspidfBleKeyboard::wake_setup_() {
    if (!wake_public_set_) return;
    char addr[18];
    format_bd_addr(wake_public_.data(), addr);
    const esp_err_t err = esp_iface_mac_addr_set(wake_public_.data(), ESP_MAC_BT);
    if (err == ESP_OK)
        ESP_LOGI(TAG, "Public Bluetooth address set to %s", addr);
    else
        ESP_LOGE(TAG, "Public Bluetooth address not set to %s: %s", addr, esp_err_to_name(err));
}

#ifdef USE_BLE_KB_WAKE_LISTEN

static const uint32_t LISTEN_SECONDS = 30, LISTEN_MAX_SECONDS = 600;
// A remote held against the ESP32 is far stronger than this, and most of what else
// is in the room weaker.
static const int LISTEN_DBM = -60;
// 50 ms in every 100, in 0.625 ms: Wi-Fi has the other half.
static const uint16_t LISTEN_INTERVAL = 0xA0, LISTEN_WINDOW = 0x50;

// What the listener has heard. Written by the stack's task, read by loop().
struct EspidfBleKeyboard::WakeEar {
    struct Heard {
        esp_bd_addr_t from;
        uint8_t type;
        uint8_t kind;
        int8_t rssi;
        uint8_t len;
        uint8_t data[ESP_BLE_ADV_DATA_LEN_MAX];
    };
    // One writer and one reader, so no lock.
    static const uint8_t RING = 32;
    Heard ring[RING];
    std::atomic<uint8_t> head{0}, tail{0};
    std::atomic<uint32_t> dropped{0};
    std::atomic<uint32_t> weak{0};         // too far away to be the remote
    std::atomic<int> strongest_weak{-128};
    std::atomic<bool> failed{false};
    int weakest{LISTEN_DBM};
    // The packets logged: by a hash each, the oldest making room for the newest.
    static const uint8_t SHOWN = 64;
    uint32_t shown[SHOWN];
    uint32_t count{0};

    void hear(const esp_ble_gap_cb_param_t *param);
    void show(bool all);
};

void EspidfBleKeyboard::WakeEar::hear(const esp_ble_gap_cb_param_t *param) {
    const auto &r = param->scan_rst;
    if (r.search_evt != ESP_GAP_SEARCH_INQ_RES_EVT) return;
    if (r.rssi < weakest) {
        weak.fetch_add(1);
        if (r.rssi > strongest_weak.load()) strongest_weak.store(r.rssi);
        return;
    }
    const uint8_t at = head.load(std::memory_order_relaxed), next = (uint8_t) ((at + 1) % RING);
    if (next == tail.load(std::memory_order_acquire)) {
        dropped.fetch_add(1);
        return;
    }
    Heard &h = ring[at];
    memcpy(h.from, r.bda, sizeof(h.from));
    h.type = (uint8_t) r.ble_addr_type;
    h.kind = (uint8_t) r.ble_evt_type;
    h.rssi = (int8_t) r.rssi;
    h.len = std::min<uint8_t>(r.adv_data_len, sizeof(h.data));
    memcpy(h.data, r.ble_adv, h.len);
    head.store(next, std::memory_order_release);
}

// Logs what was heard and not logged yet. One packet a loop pass, so that a burst
// doesn't crowd the log's other lines out, or all that is left.
void EspidfBleKeyboard::WakeEar::show(bool all) {
    uint8_t at = tail.load(std::memory_order_relaxed);
    while (at != head.load(std::memory_order_acquire)) {
        const Heard h = ring[at];
        at = (uint8_t) ((at + 1) % RING);
        tail.store(at, std::memory_order_release);

        uint32_t hash = 2166136261u;
        auto mix = [&hash](const uint8_t *p, size_t n) {
            while (n--) hash = (hash ^ *p++) * 16777619u;
        };
        mix(h.from, sizeof(h.from));
        mix(&h.kind, 1);
        mix(h.data, h.len);
        if (std::find(shown, shown + std::min<uint32_t>(count, SHOWN), hash) != shown + std::min<uint32_t>(count, SHOWN))
            continue;
        shown[count++ % SHOWN] = hash;

        char addr[18], bytes[3 * ESP_BLE_ADV_DATA_LEN_MAX + 1] = "";
        format_bd_addr(h.from, addr);
        for (uint8_t i = 0; i < h.len; i++) snprintf(bytes + 3 * i, 4, i + 1 < h.len ? "%02X " : "%02X", h.data[i]);
        // A random address whose top two bits aren't both set lasts a few minutes.
        const char *type = !(h.type & 1) ? "public" : (h.from[0] >> 6) == 3 ? "random" : "random, changes";
        if (h.kind == ESP_BLE_EVT_CONN_DIR_ADV)
            ESP_LOGI(TAG, "Heard %s (%s), %d dBm: a direct call, which has no bytes to copy", addr, type, h.rssi);
        else
            ESP_LOGI(TAG, "Heard %s (%s), %d dBm%s: \"%s\"", addr, type, h.rssi,
                     h.kind == ESP_BLE_EVT_CONN_ADV ? ", connectable" : "", bytes);
        if (!all) return;
    }
}

bool EspidfBleKeyboard::wake_heard_(esp_gap_ble_cb_event_t event, const esp_ble_gap_cb_param_t *param) {
    // Said before the pointer is read, so wake_listen_end_() never frees what is
    // still being written to here.
    wake_ear_used_.store(true);
    WakeEar *ear = wake_ear_.load();
    bool taken = ear != nullptr;
    if (taken) {
        switch (event) {
            case ESP_GAP_BLE_SCAN_RESULT_EVT:
                ear->hear(param);
                break;
            case ESP_GAP_BLE_SCAN_PARAM_SET_COMPLETE_EVT:
                if (param->scan_param_cmpl.status != ESP_BT_STATUS_SUCCESS) ear->failed.store(true);
                break;
            case ESP_GAP_BLE_SCAN_START_COMPLETE_EVT:
                if (param->scan_start_cmpl.status != ESP_BT_STATUS_SUCCESS) ear->failed.store(true);
                break;
            // An advert asked for just before the listener began stays unsent.
            case ESP_GAP_BLE_ADV_DATA_RAW_SET_COMPLETE_EVT:
            case ESP_GAP_BLE_SCAN_RSP_DATA_RAW_SET_COMPLETE_EVT:
                break;
            default:
                taken = false;
                break;
        }
    }
    wake_ear_used_.store(false);
    return taken;
}

// The keyboard doesn't advertise meanwhile, so no host connects and takes the radio's
// time. A host already connected stays.
void EspidfBleKeyboard::wake_listen_(uint32_t seconds, int8_t weakest) {
    // Asked for again: from the start, as the chip reports each packet once a scan.
    wake_listen_end_();
    auto *ear = new (std::nothrow) WakeEar;
    if (ear == nullptr) {
        ESP_LOGW(TAG, "Not enough memory to listen");
        if (wake_now_.load() & WAKE_LISTEN) {
            wake_now_.store(0);
            wake_apply_();
        }
        return;
    }
    ear->weakest = weakest;
    wake_ear_.store(ear);
    wake_now_.store(WAKE_ON | WAKE_LISTEN);
    wake_until_ms_ = millis() + seconds * 1000;
    wake_apply_();
    // A chip passes a direct call on only when it is for its own address, so to hear
    // the ones for the TV it listens as the TV.
    esp_ble_gap_set_rand_addr(slot_addrs_[active_slot_]);
    esp_ble_scan_params_t params = {};
    params.scan_type = BLE_SCAN_TYPE_PASSIVE;
    params.own_addr_type = wake_listen_as_tv_ ? BLE_ADDR_TYPE_PUBLIC : BLE_ADDR_TYPE_RANDOM;
    params.scan_filter_policy = BLE_SCAN_FILTER_ALLOW_ALL;
    params.scan_interval = LISTEN_INTERVAL;
    params.scan_window = LISTEN_WINDOW;
    params.scan_duplicate = BLE_SCAN_DUPLICATE_ENABLE;
    esp_ble_gap_set_scan_params(&params);
    esp_ble_gap_start_scanning(0);  // until stopped
    ESP_LOGI(TAG, "Listening for %u s%s: hold the TV's remote against the ESP32 and press its power button. Other "
                  "devices nearby show up too, pressed or not", (unsigned) seconds, wake_listen_as_tv_ ? " as the TV" : "");
}

// Only stops it. What the radio does next is the caller's to say (wake_apply_).
void EspidfBleKeyboard::wake_listen_end_() {
    WakeEar *ear = wake_ear_.exchange(nullptr);
    if (ear == nullptr) return;
    esp_ble_gap_stop_scanning();
    while (wake_ear_used_.load()) vTaskDelay(1);
    ear->show(true);
    const unsigned weak = ear->weak.load(), dropped = ear->dropped.load();
    if (ear->failed.load())
        ESP_LOGW(TAG, "Listening failed: Bluetooth refused the scan");
    else if (ear->count > 0 && weak > 0)
        ESP_LOGI(TAG, "Done listening: %u packet(s). The strongest of %u weaker than %d dBm had %d dBm",
                 (unsigned) ear->count, weak, ear->weakest, ear->strongest_weak.load());
    else if (ear->count > 0)
        ESP_LOGI(TAG, "Done listening: %u packet(s)", (unsigned) ear->count);
    else if (weak > 0)
        ESP_LOGI(TAG, "Done listening: nothing at %d dBm or stronger. The strongest of %u weaker ones had %d dBm",
                 ear->weakest, weak, ear->strongest_weak.load());
    else
        ESP_LOGI(TAG, "Done listening: nothing heard");
    if (dropped > 0) ESP_LOGW(TAG, "%u more came too fast to log", dropped);
    if (!ear->failed.load()) {
        ESP_LOGI(TAG, "If none came as you pressed, the remote uses infrared, or is still connected to its TV, which any "
                      "key may then turn on");
        if (!wake_listen_as_tv_) ESP_LOGI(TAG, "Or it called its TV directly: wake_listen: needs the TV's address to hear that");
    }
    delete ear;
}

#endif  // USE_BLE_KB_WAKE_LISTEN

WakeRadio EspidfBleKeyboard::wake_advert_(WakeAdvert &out) {
    const uint32_t now = wake_now_.load();
    if (now == 0) return WakeRadio::OFF;
    if (now & (WAKE_LISTEN | WAKE_LEARN)) return WakeRadio::LISTENING;
    const WakePacket &p = wake_packets_[now & 0xFF];
    const uint8_t slot = (now >> 8) & 0xFF;
    memcpy(out.data, p.data, sizeof(out.data));
    out.len = p.len;
    memcpy(out.from, p.source == WAKE_FROM_SLOT ? slot_addrs_[slot] : p.remote, sizeof(out.from));
    out.from_public = p.source == WAKE_FROM_PUBLIC;
    for (uint8_t i = 0; p.own_at != 0 && i < 6; i++) out.data[p.own_at + i] = out.from[p.own_reversed ? 5 - i : i];
    // The TV may connect to it when it is the active host's own advertising that the
    // packet stands in for. Otherwise nothing may: this keyboard has one link, and a
    // TV that connects to what it takes for its own remote can pair with it again and
    // lose the real one.
    out.connectable = p.source == WAKE_FROM_SLOT && slot == active_slot_ && slot_broadcasts(slot) && !is_connected_;
    out.interval = p.interval;
#ifdef CONFIG_IDF_TARGET_ESP32
    // Bluetooth 4.2: an advert nothing can connect to goes out ten times a second at most.
    if (!out.connectable) out.interval = std::max<uint16_t>(out.interval, 0xA0);
#endif
    wake_connectable_.store(out.connectable);
    return WakeRadio::SENDING;
}

void EspidfBleKeyboard::wake_send_(uint8_t index, uint8_t slot) {
    const WakePacket &p = wake_packets_[index];
#ifdef USE_BLE_KB_WAKE_LISTEN
    wake_listen_end_();
#endif
    const uint32_t now = WAKE_ON | (uint32_t) slot << 8 | index;
    wake_until_ms_ = millis() + p.duration_ms;
    if (now == wake_now_.load()) {
        ESP_LOGD(TAG, "Still sending \"%s\", from the start again", p.name);
        return;
    }
    wake_now_.store(now);
    wake_apply_();
    char addr[18];
    format_bd_addr(p.source == WAKE_FROM_SLOT ? slot_addrs_[slot] : p.remote, addr);
    ESP_LOGI(TAG, "Sending \"%s\" for %.1f s from %s%s", p.name, p.duration_ms / 1000.0f, addr,
             wake_connectable_.load() ? ", which the TV can connect to" : "");
}

bool EspidfBleKeyboard::wake_loop_() {
    if (const uint32_t ask = wake_ask_.exchange(0)) {
#ifdef USE_BLE_KB_REMOTE_LEARN
        if (ask & WAKE_LEARN) learn_begin_(ask & 0xFFFF);
        else if (learner_.load() != nullptr) ESP_LOGW(TAG, "A remote is being learned, so wake: does nothing now");
        else
#endif
#ifdef USE_BLE_KB_WAKE_LISTEN
        if (ask & WAKE_LISTEN) wake_listen_(ask & 0xFFFF, (int8_t) - (int) ((ask >> 16) & 0x7F));
        else
#endif
            wake_send_(ask & 0xFF, (ask >> 8) & 0xFF);
    }
    const uint32_t now = wake_now_.load();
    if (now == 0) return false;
#ifdef USE_BLE_KB_REMOTE_LEARN
    if (now & WAKE_LEARN) return learn_loop_();
#endif
    const bool over = (int32_t) (millis() - wake_until_ms_) >= 0;
#ifdef USE_BLE_KB_WAKE_LISTEN
    if (WakeEar *ear = wake_ear_.load()) {
        ear->show(false);
        if (!over && !ear->failed.load()) return true;
        wake_listen_end_();
        wake_now_.store(0);
        wake_apply_();
        return false;
    }
#endif
    if (is_connected_ && wake_connectable_.load() && link_slot_.load() == (int8_t) ((now >> 8) & 0xFF)) {
        // Connecting ends an advert by itself. This is for a host that was already
        // on its way in as the packet took over, which ends only the one before.
        wake_now_.store(0);
        esp_ble_gap_stop_advertising();
        ESP_LOGI(TAG, "\"%s\" is over: the host connected", wake_packets_[now & 0xFF].name);
    } else if (over) {
        wake_now_.store(0);
        wake_apply_();
        ESP_LOGD(TAG, "\"%s\" is over", wake_packets_[now & 0xFF].name);
    }
    return false;
}

// The `wake:` action, from whichever task runs the chain. The radio is loop()'s to
// change. A chain running on the loop holds it up, so there it is done right away.
void EspidfBleKeyboard::run_wake_(const std::string &rest) {
    if (rest == "listen" || rest.rfind("listen:", 0) == 0) {
#ifdef USE_BLE_KB_WAKE_LISTEN
        long seconds = LISTEN_SECONDS;
        int dbm = LISTEN_DBM;
        if (rest.size() > 7) {
            const char *p = rest.c_str() + 7;
            char *end = nullptr;
            const long given = strtol(p, &end, 10);
            if (end != p) seconds = std::clamp<long>(given, 1, LISTEN_MAX_SECONDS);
            if (*end == ':' && atoi(end + 1) != 0) dbm = atoi(end + 1);
        }
        const uint32_t below = std::clamp(std::abs(dbm), 1, 127);
        wake_ask_.store(WAKE_ON | WAKE_LISTEN | below << 16 | (uint32_t) seconds);
#else
        ESP_LOGW(TAG, "wake:listen needs wake_listen: true in the YAML");
        return;
#endif
    } else {
        size_t i = 0;
        while (i < wake_packets_.size() && rest != wake_packets_[i].name) i++;
        if (i == wake_packets_.size()) {
            ESP_LOGW(TAG, "No wake packet named \"%s\" in the YAML", rest.c_str());
            return;
        }
        const WakePacket &p = wake_packets_[i];
        const uint8_t slot = p.slot < 0 ? active_slot_ : (uint8_t) p.slot;
        wake_ask_.store(WAKE_ON | (uint32_t) slot << 8 | (uint32_t) i);
    }
    if (xTaskGetCurrentTaskHandle() == loop_task_) wake_poll_();
}

}  // namespace espidf_ble_keyboard
}  // namespace esphome

#else  // USE_BLE_KB_WAKE

#include "esphome/core/log.h"

namespace esphome {
namespace espidf_ble_keyboard {

static const char *const TAG = "espidf_ble_keyboard.wake";

void EspidfBleKeyboard::run_wake_(const std::string &rest) {
    ESP_LOGW(TAG, "wake:%s needs %s in the YAML", rest.c_str(),
             rest.rfind("listen", 0) == 0 ? "wake_listen: true" : "wake_packets:");
}

}  // namespace espidf_ble_keyboard
}  // namespace esphome

#endif  // USE_BLE_KB_WAKE
