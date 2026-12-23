// IR codes: learned from a remote pointed at `ir_receiver`, pasted on the page or
// restored from a backup, and sent with the `ir:<name>` action through
// `ir_transmitter`. Built only when the YAML names one of them (USE_BLE_KB_IR).
//
// A code is kept as text, "<carrier Hz>:<µs>,-<µs>,…" with marks positive and
// spaces negative: ESPHome's raw form, so a code copied from a receiver's log
// line, or from anywhere else that writes raw timings, pastes in as it is. A
// receiver hears a code with its carrier already taken off, so a learned one is
// given ir_carrier_frequency, 38 kHz unless the YAML says otherwise.
#include "espidf_ble_keyboard.h"

#ifdef USE_BLE_KB_IR

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#include <cstdlib>

namespace esphome {
namespace espidf_ble_keyboard {

static const char *const TAG = "espidf_ble_keyboard.ir";

// Long enough to pick a remote up and press the button.
static const uint32_t IR_LEARN_MS = 15000;
// A frame shorter than this is a repeat code or noise, not a code worth keeping:
// a held NEC button sends 9000,-2250,560 between its frames.
static const size_t IR_MIN_TIMINGS = 6;
static const size_t IR_MAX_TIMINGS = 1000;
static const int32_t IR_MAX_US = 200000;
static const uint32_t IR_MAX_TIMES = 20;
static const uint32_t IR_DEFAULT_GAP_MS = 40;

// Parses a stored or pasted body. `out` may be null, to check one only.
static bool parse_ir_body(const std::string &body, uint32_t &carrier, std::vector<int32_t> *out) {
    const char *p = body.c_str();
    char *end = nullptr;
    const unsigned long hz = strtoul(p, &end, 10);
    if (end == p || *end != ':' || hz > 500000) return false;
    carrier = (uint32_t) hz;
    p = end + 1;
    size_t count = 0;
    bool want_mark = true;
    while (*p) {
        while (*p == ' ') p++;
        const long v = strtol(p, &end, 10);
        if (end == p || v == 0 || v > IR_MAX_US || v < -IR_MAX_US) return false;
        // Marks and spaces take turns, starting with a mark: anything else is a
        // code that was cut or garbled on its way here.
        if ((v > 0) != want_mark) return false;
        want_mark = !want_mark;
        if (++count > IR_MAX_TIMINGS) return false;
        if (out != nullptr) out->push_back((int32_t) v);
        p = end;
        while (*p == ' ') p++;
        if (*p == ',') {
            p++;
            if (!*p) return false;
        } else if (*p) {
            return false;
        }
    }
    return count >= 2;
}

int EspidfBleKeyboard::find_ir_code_(const std::string &name) const {
    if (name.empty()) return -1;
    LockGuard guard(shared_lock_);
    for (uint8_t i = 0; i < MAX_IR_CODES; i++) {
        if (name == ir_names_[i]) return i;
    }
    return -1;
}

void EspidfBleKeyboard::load_ir_names_() {
    nvs_handle_t handle;
    if (nvs_open("espidf_ble_kb", NVS_READONLY, &handle) != ESP_OK) return;
    unsigned loaded = 0;
    for (uint8_t i = 0; i < MAX_IR_CODES; i++) {
        char bkey[12], nkey[12];
        snprintf(bkey, sizeof(bkey), "irc%u", i);
        snprintf(nkey, sizeof(nkey), "irn%u", i);
        char name[sizeof(ir_names_[0])];
        size_t nlen = sizeof(name);
        if (nvs_get_str(handle, nkey, name, &nlen) != ESP_OK || !valid_style_id(name)) continue;
        // A null buffer asks for the length alone, so the body is never read.
        size_t blen = 0;
        if (nvs_get_blob(handle, bkey, nullptr, &blen) != ESP_OK || blen == 0 || blen > MAX_IR_LEN) continue;
        memcpy(ir_names_[i], name, sizeof(name));
        ir_sizes_[i] = (uint16_t) blen;
        loaded++;
    }
    nvs_close(handle);
    if (loaded) ESP_LOGI(TAG, "Found %u IR code(s)", loaded);
}

bool EspidfBleKeyboard::read_ir_code(const std::string &name, std::string &out) const {
    const int index = find_ir_code_(name);
    if (index < 0) return false;
    nvs_handle_t handle;
    if (nvs_open("espidf_ble_kb", NVS_READONLY, &handle) != ESP_OK) return false;
    char key[12];
    snprintf(key, sizeof(key), "irc%d", index);
    size_t len = 0;
    bool ok = false;
    if (nvs_get_blob(handle, key, nullptr, &len) == ESP_OK && len > 0 && len <= MAX_IR_LEN) {
        out.resize(len);
        ok = nvs_get_blob(handle, key, &out[0], &len) == ESP_OK;
        if (!ok) out.clear();
    }
    nvs_close(handle);
    return ok;
}

EspidfBleKeyboard::IrSave EspidfBleKeyboard::save_ir_code_(const std::string &name, const std::string &body) {
    // Same rule as an icon's name, so it rides in an action string and a URL
    // without either needing escaping.
    if (!valid_style_id(name)) return IrSave::BAD_NAME;
    uint32_t carrier = 0;
    if (body.size() > MAX_IR_LEN || !parse_ir_body(body, carrier, nullptr)) return IrSave::BAD_CODE;
    int index = find_ir_code_(name);
    {
        LockGuard guard(shared_lock_);
        for (uint8_t i = 0; index < 0 && i < MAX_IR_CODES; i++) {
            if (!ir_names_[i][0]) index = i;
        }
    }
    if (index < 0) return IrSave::FULL;
    nvs_handle_t handle;
    if (nvs_open("espidf_ble_kb", NVS_READWRITE, &handle) != ESP_OK) return IrSave::WRITE_FAILED;
    char bkey[12], nkey[12];
    snprintf(bkey, sizeof(bkey), "irc%d", index);
    snprintf(nkey, sizeof(nkey), "irn%d", index);
    // Body before name, as the icons do: the name is what makes a slot taken at
    // boot, so a write that dies between the two leaves a free slot.
    const bool ok = nvs_set_blob(handle, bkey, body.data(), body.size()) == ESP_OK &&
                    nvs_set_str(handle, nkey, name.c_str()) == ESP_OK && nvs_commit(handle) == ESP_OK;
    nvs_close(handle);
    if (!ok) {
        ESP_LOGW(TAG, "Could not save IR code \"%s\": NVS write failed", name.c_str());
        return IrSave::WRITE_FAILED;
    }
    {
        LockGuard guard(shared_lock_);
        snprintf(ir_names_[index], sizeof(ir_names_[index]), "%s", name.c_str());
        ir_sizes_[index] = (uint16_t) body.size();
    }
    ESP_LOGI(TAG, "Saved IR code \"%s\" (%u characters)", name.c_str(), (unsigned) body.size());
    return IrSave::OK;
}

bool EspidfBleKeyboard::stage_ir_chunk(uint16_t seq, const std::string &data) {
    return stage_chunk_(seq, data, MAX_IR_LEN, STAGED_IR);
}

EspidfBleKeyboard::IrSave EspidfBleKeyboard::commit_ir_code(const std::string &name) {
    if (staging_kind_ != STAGED_IR || tpl_staging_.empty()) return IrSave::NOTHING_STAGED;
    const IrSave result = save_ir_code_(name, tpl_staging_);
    clear_staging_();
    return result;
}

bool EspidfBleKeyboard::delete_ir_code(const std::string &name) {
    const int index = find_ir_code_(name);
    if (index < 0) return false;
    nvs_handle_t handle;
    if (nvs_open("espidf_ble_kb", NVS_READWRITE, &handle) != ESP_OK) return false;
    char bkey[12], nkey[12];
    snprintf(bkey, sizeof(bkey), "irc%d", index);
    snprintf(nkey, sizeof(nkey), "irn%d", index);
    // Name first, for the same reason the save writes it last.
    nvs_erase_key(handle, nkey);
    nvs_erase_key(handle, bkey);
    nvs_commit(handle);
    nvs_close(handle);
    LockGuard guard(shared_lock_);
    ir_names_[index][0] = '\0';
    ir_sizes_[index] = 0;
    return true;
}

// From the web task. The name goes in with the state that says waiting, and the
// loop copies it out only while that is still the state: a second Learn can come
// in as the first one's code arrives.
bool EspidfBleKeyboard::ir_learn(const std::string &name) {
    if (ir_rx_ == nullptr) return false;
    if (name.empty()) {
        uint8_t waiting = IR_WAITING;
        ir_learn_state_.compare_exchange_strong(waiting, IR_IDLE);
        return true;
    }
    if (!valid_style_id(name)) return false;
    {
        LockGuard guard(shared_lock_);
        snprintf(ir_learn_name_, sizeof(ir_learn_name_), "%s", name.c_str());
        ir_learn_until_ms_.store(millis() + IR_LEARN_MS);
        ir_learn_state_.store(IR_WAITING);
    }
    ESP_LOGI(TAG, "Learning \"%s\": press the button on the remote", name.c_str());
    return true;
}

void EspidfBleKeyboard::append_ir_learn_json(std::string &json) const {
    static const char *const STATES[] = {"idle", "waiting", "done", "timeout", "full", "failed"};
    const uint8_t state = ir_learn_state_.load();
    json += "{\"state\":\"";
    json += STATES[state < 6 ? state : 0];
    json += "\",\"name\":\"";
    json += ir_learn_name_;  // a-z, 0-9 and _ by the time it is here
    json += "\",\"left\":";
    const int32_t left = (int32_t) (ir_learn_until_ms_.load() - millis());
    json += std::to_string(state == IR_WAITING && left > 0 ? (left + 999) / 1000 : 0);
    json += "}";
}

// On the loop, for every frame the receiver hears. Never consumes one: the
// receiver's other listeners, Home Assistant's infrared proxy among them, still
// get it.
bool EspidfBleKeyboard::ir_on_receive_(remote_base::RemoteReceiveData data) {
    if (ir_learn_state_.load() != IR_WAITING) return false;
    // Marks and spaces taking turns from the first mark: what the store accepts.
    // A receiver's filter can leave two of a kind side by side; they are one.
    std::vector<int32_t> clean;
    for (const int32_t v : data.get_raw_data()) {
        if (v == 0) break;
        if (clean.empty() && v < 0) continue;  // a frame starts with a mark
        if (!clean.empty() && (v > 0) == (clean.back() > 0)) {
            clean.back() += v;
        } else {
            if (clean.size() >= IR_MAX_TIMINGS) break;
            clean.push_back(v);
        }
    }
    if (clean.size() < IR_MIN_TIMINGS) return false;
    std::string body = std::to_string(ir_carrier_hz_) + ":";
    for (size_t i = 0; i < clean.size(); i++) {
        const int32_t v = clean[i] > IR_MAX_US ? IR_MAX_US : clean[i] < -IR_MAX_US ? -IR_MAX_US : clean[i];
        if (i) body += ',';
        body += std::to_string(v);
    }
    const size_t count = clean.size();
    char name[sizeof(ir_learn_name_)];
    {
        LockGuard guard(shared_lock_);
        if (ir_learn_state_.load() != IR_WAITING) return false;
        memcpy(name, ir_learn_name_, sizeof(name));
    }
    if (body.size() > MAX_IR_LEN) {
        ESP_LOGW(TAG, "Learning \"%s\": the code is longer than %u characters", name,
                 (unsigned) MAX_IR_LEN);
        ir_learn_state_.store(IR_FAILED);
        return false;
    }
    const IrSave result = save_ir_code_(name, body);
    ir_learn_state_.store(result == IrSave::OK ? IR_DONE : result == IrSave::FULL ? IR_FULL : IR_FAILED);
    if (result == IrSave::OK)
        ESP_LOGI(TAG, "Learned \"%s\": %u timings", name, (unsigned) count);
    return false;
}

void EspidfBleKeyboard::ir_loop_() {
    if (ir_learn_state_.load() != IR_WAITING) return;
    uint8_t waiting = IR_WAITING;
    char name[sizeof(ir_learn_name_)];
    {
        LockGuard guard(shared_lock_);
        if ((int32_t) (millis() - ir_learn_until_ms_.load()) < 0 ||
            !ir_learn_state_.compare_exchange_strong(waiting, IR_TIMEOUT))
            return;
        memcpy(name, ir_learn_name_, sizeof(name));
    }
    ESP_LOGI(TAG, "Learning \"%s\": nothing heard", name);
}

// The `ir:` action, from whichever task runs the chain. The transmitter fills one
// buffer it shares with everything else that sends through it, so the send itself
// happens on the loop.
void EspidfBleKeyboard::run_ir_(const std::string &rest) {
    std::string name = rest;
    uint32_t times = 1, gap_ms = IR_DEFAULT_GAP_MS;
    const size_t colon = rest.find(':');
    if (colon != std::string::npos) {
        name = rest.substr(0, colon);
        const char *p = rest.c_str() + colon + 1;
        char *end = nullptr;
        times = (uint32_t) strtoul(p, &end, 10);
        if (end != p && *end == ':') gap_ms = (uint32_t) strtoul(end + 1, nullptr, 10);
        if (times < 1) times = 1;
        if (times > IR_MAX_TIMES) times = IR_MAX_TIMES;
        if (gap_ms > 1000) gap_ms = 1000;
    }
    if (ir_tx_ == nullptr) {
        ESP_LOGW(TAG, "ir:%s needs ir_transmitter: in the YAML", name.c_str());
        return;
    }
    if (find_ir_code_(name) < 0) {
        ESP_LOGW(TAG, "No IR code named \"%s\"", name.c_str());
        return;
    }
    this->defer([this, name, times, gap_ms]() { this->send_ir_now_(name, times, gap_ms); });
}

void EspidfBleKeyboard::send_ir_now_(const std::string &name, uint32_t times, uint32_t gap_ms) {
    std::string body;
    uint32_t carrier = 0;
    std::vector<int32_t> timings;
    if (!read_ir_code(name, body) || !parse_ir_body(body, carrier, &timings)) {
        ESP_LOGW(TAG, "IR code \"%s\" could not be read", name.c_str());
        return;
    }
    auto call = ir_tx_->transmit();
    auto *data = call.get_data();
    data->reset();
    data->set_carrier_frequency(carrier);
    data->set_data(timings);
    call.set_send_times(times);
    call.set_send_wait(times > 1 ? gap_ms * 1000 : 0);
    call.perform();
    ESP_LOGD(TAG, "Sent \"%s\" x%u", name.c_str(), (unsigned) times);
}

}  // namespace espidf_ble_keyboard
}  // namespace esphome

#else  // USE_BLE_KB_IR

#include "esphome/core/log.h"

namespace esphome {
namespace espidf_ble_keyboard {

static const char *const TAG = "espidf_ble_keyboard.ir";

void EspidfBleKeyboard::run_ir_(const std::string &rest) {
    ESP_LOGW(TAG, "ir:%s needs ir_transmitter: in the YAML", rest.c_str());
}

}  // namespace espidf_ble_keyboard
}  // namespace esphome

#endif  // USE_BLE_KB_IR
