// The `remote:` action: `remote:<bytes>` sends a button of a TV's own remote, and
// `remote:learn` finds out which bytes those are (remote_learn.cpp).
//
// Some remotes send their buttons as numbers of the maker's own, in a report no keyboard
// has. A host with remote_codes: in the YAML (USE_BLE_KB_REMOTE_CODES) gets to read of that
// report in place of the absolute mouse's (describe_reports in espidf_ble_keyboard.cpp).
// With remote_identity: (USE_BLE_KB_REMOTE_IDENTITY) it is told that this is that remote, for
// a TV that takes its codes from nothing else (describe_maker and call_as_remote there).
#include "espidf_ble_keyboard.h"

#include "esphome/core/log.h"

namespace esphome {
namespace espidf_ble_keyboard {

static const char *const TAG = "espidf_ble_keyboard.remote";

#ifdef USE_BLE_KB_REMOTE_CODES

// A short press: long enough for any TV, and none takes it for a button held down.
static const uint32_t PRESS_MS = 150;

void EspidfBleKeyboard::remote_codes_read_() {
    const uint8_t slot = active_slot_;
    if (remote_codes_of(slot) == nullptr) return;
    remote_codes_known_.fetch_or((uint16_t) (1u << slot));
    ESP_LOGI(TAG, "The TV on slot %u has read what this keyboard sends, its own remote's codes included", slot);
}

void EspidfBleKeyboard::remote_codes_wanted_(bool wanted) {
    const uint8_t slot = active_slot_;
    if (remote_codes_of(slot) == nullptr) return;
    ESP_LOGI(TAG, "The TV on slot %u %s its remote's codes", slot, wanted ? "asks for" : "no longer wants");
}

#ifdef USE_BLE_KB_REMOTE_IDENTITY
void EspidfBleKeyboard::remote_identity_read_(bool ids) {
    const uint8_t slot = active_slot_;
    const RemoteIdentity *who = remote_identity_of(slot);
    if (who == nullptr) return;
    ESP_LOGI(TAG, "The TV on slot %u has read the maker's %s: %s", slot, ids ? "ids" : "name",
             ids && who->ids[0] != 0 ? "the remote's" : "this keyboard's own");
}

#endif
void EspidfBleKeyboard::send_remote_code_(const std::string &code) {
    uint8_t press[REMOTE_REPORT_LEN] = {};
    const int len = hid_bytes(code.c_str(), press, sizeof(press));
    if (len < 1) {
        ESP_LOGW(TAG, "remote:%s: takes learn, or a button's bytes in hex, such as remote:02", code.c_str());
        return;
    }
    const uint8_t slot = active_slot_;
    const RemoteCodes *codes = remote_codes_of(slot);
    if (codes == nullptr) {
        ESP_LOGW(TAG, "remote:%s not sent: slot %u has no remote_codes: in the YAML", code.c_str(), slot);
        return;
    }
    if (len > codes->size) {
        ESP_LOGW(TAG, "remote:%s not sent: this TV's codes have up to %u byte(s)", code.c_str(), codes->size);
        return;
    }
    // Only over that host's own link: for another it would be the absolute mouse.
    auto linked = [this, slot]() { return is_connected_ && link_slot_.load() == (int8_t) slot; };
    if (!linked()) {
        ESP_LOGW(TAG, "remote:%s not sent: the TV isn't connected", code.c_str());
        return;
    }
    // A TV keeps what it has read, some until they lose power and some until they are
    // paired again. Said once, as one that read it before the keyboard's restart is fine.
    const uint16_t bit = (uint16_t) (1u << slot);
    if ((remote_codes_known_.fetch_or(bit) & bit) == 0)
        ESP_LOGI(TAG, "The TV hasn't read what this keyboard sends since the keyboard started, so it may not know these "
                      "codes yet. If nothing happens, unplug it for a moment, or unpair this keyboard on the TV and pair it again");
    const esp_err_t err = send_remote_report_(press, codes->size);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "remote:%s not sent: %s", code.c_str(), esp_err_to_name(err));
        return;
    }
    sleep_ms_(PRESS_MS);
    if (linked()) send_remote_report_(codes->release, codes->size);
    ESP_LOGI(TAG, "Remote code sent: %s", code.c_str());
}

#endif

// From whichever task runs the chain. Here in a build without either option too, so that a
// macro copied from a keyboard that has them never types "remote:…" into the host.
void EspidfBleKeyboard::run_remote_(const std::string &rest) {
    if (rest == "learn" || rest.rfind("learn:", 0) == 0) {
#ifdef USE_BLE_KB_REMOTE_LEARN
        run_learn_(rest);
#else
        ESP_LOGW(TAG, "remote:%s needs remote_learn: true in the YAML", rest.c_str());
#endif
        return;
    }
#ifdef USE_BLE_KB_REMOTE_CODES
    send_remote_code_(rest);
#else
    ESP_LOGW(TAG, "remote:%s needs remote_codes: in the TV's hosts: entry in the YAML", rest.c_str());
#endif
}

}  // namespace espidf_ble_keyboard
}  // namespace esphome
