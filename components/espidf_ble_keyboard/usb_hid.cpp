// The USB port (ESP32-S3 or S31): one host slot is the PC the board is plugged
// into with a cable, instead of a Bluetooth host. Built only when a hosts: entry
// has usb: (USE_BLE_KB_USB).
//
// The port shows the PC up to three HID interfaces, chosen by usb::
//  - a boot keyboard (BLE_KB_USB_KEYBOARD): the BLE keyboard's report 1 without
//    its ID, 8 bytes, which a BIOS or UEFI screen reads too;
//  - a boot mouse (BLE_KB_USB_MOUSE): the BLE mouse's report 4 without its ID;
//  - one more with report IDs: media keys (2) and power/sleep (3) come with the
//    keyboard, the absolute pointer (5) with the mouse.
// Every report keeps its BLE layout, so the code that builds them is shared.
//
// Reports are made on the loop, the action task and the web task. Each
// interface has a queue, so they leave in the order they were made: an endpoint
// holds one report until the PC collects it, every millisecond, and TinyUSB's
// completion callback sends the next. A full queue is "no room" to the typing
// and mouse pacing, as a busy Bluetooth link is.
#include "espidf_ble_keyboard.h"

#ifdef USE_BLE_KB_USB

#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "tusb.h"
#include "class/hid/hid_device.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>

namespace esphome {
namespace espidf_ble_keyboard {

static const char *const TAG = "espidf_ble_keyboard";

// TinyUSB's HID instance for each device, in the order of the configuration
// descriptor. -1: the port doesn't have it.
#ifdef BLE_KB_USB_KEYBOARD
static constexpr int INST_KEYS = 0;
#ifdef BLE_KB_USB_MOUSE
static constexpr int INST_POINTER = 1;
static constexpr int INST_EXTRA = 2;
#else
static constexpr int INST_POINTER = -1;
static constexpr int INST_EXTRA = 1;
#endif
#else
static constexpr int INST_KEYS = -1;
static constexpr int INST_POINTER = 0;
static constexpr int INST_EXTRA = 1;
#endif
static constexpr int INST_COUNT = INST_EXTRA + 1;
static_assert(INST_COUNT <= CFG_TUD_HID, "CONFIG_TINYUSB_HID_COUNT is below the interfaces usb: asks for");

// ── Report descriptors: the BLE map's, split by interface ──────────────────
#ifdef BLE_KB_USB_KEYBOARD
static const uint8_t KEYS_REPORT_DESC[] = {
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01,                     // Generic Desktop, Keyboard
    0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7,                     // modifiers
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
    0x95, 0x01, 0x75, 0x08, 0x81, 0x01,                     // reserved byte
    0x95, 0x05, 0x75, 0x01, 0x05, 0x08, 0x19, 0x01, 0x29, 0x05, 0x91, 0x02,  // lock LEDs
    0x95, 0x01, 0x75, 0x03, 0x91, 0x01,
    0x95, 0x06, 0x75, 0x08, 0x15, 0x00, 0x25, 0x73,         // six keys, up to F24
    0x05, 0x07, 0x19, 0x00, 0x29, 0x73, 0x81, 0x00,
    0xC0,
};
#endif
#ifdef BLE_KB_USB_MOUSE
static const uint8_t POINTER_REPORT_DESC[] = {
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x09, 0x01, 0xA1, 0x00,  // Mouse, Pointer
    0x05, 0x09, 0x19, 0x01, 0x29, 0x03, 0x15, 0x00, 0x25, 0x01,  // three buttons
    0x75, 0x01, 0x95, 0x03, 0x81, 0x02, 0x75, 0x05, 0x95, 0x01, 0x81, 0x01,
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x09, 0x38,              // X, Y, wheel
    0x15, 0x81, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x03, 0x81, 0x06,
    0xC0, 0xC0,
};
#endif
static const uint8_t EXTRA_REPORT_DESC[] = {
#ifdef BLE_KB_USB_KEYBOARD
    // Report 2: media keys, one consumer usage up to 0x3FF
    0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0x85, 0x02,
    0x15, 0x00, 0x26, 0xFF, 0x03, 0x19, 0x00, 0x2A, 0xFF, 0x03,
    0x75, 0x10, 0x95, 0x01, 0x81, 0x00, 0xC0,
    // Report 3: System Control, power and sleep
    0x05, 0x01, 0x09, 0x80, 0xA1, 0x01, 0x85, 0x03,
    0x15, 0x00, 0x26, 0xFF, 0x00, 0x19, 0x00, 0x29, 0xFF,
    0x75, 0x08, 0x95, 0x01, 0x81, 0x00, 0xC0,
#endif
#ifdef BLE_KB_USB_MOUSE
    // Report 5: the absolute pointer, X and Y from 0 to 32767
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x85, 0x05, 0x09, 0x01, 0xA1, 0x00,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x03, 0x15, 0x00, 0x25, 0x01,
    0x75, 0x01, 0x95, 0x03, 0x81, 0x02, 0x75, 0x05, 0x95, 0x01, 0x81, 0x01,
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x16, 0x00, 0x00, 0x26, 0xFF, 0x7F,
    0x75, 0x10, 0x95, 0x02, 0x81, 0x02, 0xC0, 0xC0,
#endif
};

// ── Configuration, device and string descriptors ───────────────────────────
// 8 bytes is what a boot keyboard sends, and every other report fits in it.
static constexpr uint8_t EP_SIZE = 8;
static constexpr uint8_t POLL_MS = 1;
static constexpr uint16_t CONFIG_LEN = TUD_CONFIG_DESC_LEN + INST_COUNT * TUD_HID_DESC_LEN;
// Not const: a board on its own power says so in bmAttributes (byte 7).
static uint8_t s_config_desc[] = {
    TUD_CONFIG_DESCRIPTOR(1, INST_COUNT, 0, CONFIG_LEN, TUSB_DESC_CONFIG_ATT_REMOTE_WAKEUP, 100),
#ifdef BLE_KB_USB_KEYBOARD
    TUD_HID_DESCRIPTOR(INST_KEYS, 0, HID_ITF_PROTOCOL_KEYBOARD, sizeof(KEYS_REPORT_DESC), 0x81 + INST_KEYS, EP_SIZE,
                       POLL_MS),
#endif
#ifdef BLE_KB_USB_MOUSE
    TUD_HID_DESCRIPTOR(INST_POINTER, 0, HID_ITF_PROTOCOL_MOUSE, sizeof(POINTER_REPORT_DESC), 0x81 + INST_POINTER,
                       EP_SIZE, POLL_MS),
#endif
    TUD_HID_DESCRIPTOR(INST_EXTRA, 0, HID_ITF_PROTOCOL_NONE, sizeof(EXTRA_REPORT_DESC), 0x81 + INST_EXTRA, EP_SIZE,
                       POLL_MS),
};
static_assert(sizeof(s_config_desc) == CONFIG_LEN, "configuration descriptor length");

// bcdDevice tells the choices apart, so Windows reads the descriptors afresh
// after a reflash that changed usb:, rather than the ones it kept for the old.
static tusb_desc_device_t s_device_desc = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200,
    .bDeviceClass = 0x00,
    .bDeviceSubClass = 0x00,
    .bDeviceProtocol = 0x00,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = 0x303A,
    .idProduct = 0x4001,
    .bcdDevice = (uint16_t) (0x0100 | (INST_KEYS >= 0 ? 0x01 : 0) | (INST_POINTER >= 0 ? 0x02 : 0)),
    .iManufacturer = 1,
    .iProduct = 2,
    .iSerialNumber = 3,
    .bNumConfigurations = 1,
};
static char s_lang_id[2] = {0x09, 0x04};  // English
static char s_serial[13];                 // the MAC, as ESPHome's own USB devices do
static const char *s_strings[4] = {s_lang_id, "ESPHome", "ESP32 BLE KB", s_serial};

// ── The queues ──────────────────────────────────────────────────────────────
struct UsbReport {
    uint8_t id;   // 0 on the two boot interfaces, which have none
    uint8_t len;
    uint8_t data[8];
};
static constexpr UBaseType_t QUEUE_DEPTH = 32;
static QueueHandle_t s_queue[INST_COUNT]{};
static StaticQueue_t s_queue_buf[INST_COUNT];
static uint8_t s_queue_store[INST_COUNT][QUEUE_DEPTH * sizeof(UsbReport)];
// Held from the peek to the send, so two tasks never send the same report.
static SemaphoreHandle_t s_send_lock = nullptr;
static StaticSemaphore_t s_send_lock_buf;
static EspidfBleKeyboard *s_usb_kb = nullptr;
static bool s_usb_ok = false;
// The PC's lock LEDs as it last wrote them, -1 before it has. It writes them as
// it sets the port up, before the slot links, so they are kept for then.
static std::atomic<int> s_usb_leds{-1};
static std::atomic<bool> s_wake_wanted{false};

// The next report for that interface, if its endpoint is free. From any task.
static void usb_drain(int inst) {
    if (inst < 0 || inst >= INST_COUNT || s_queue[inst] == nullptr) return;
    xSemaphoreTake(s_send_lock, portMAX_DELAY);
    UsbReport r;
    if (tud_hid_n_ready((uint8_t) inst) && xQueuePeek(s_queue[inst], &r, 0) == pdTRUE) {
        uint8_t len = r.len;
        // A BIOS that asked the mouse for the boot protocol reads buttons, X and Y.
        if (inst == INST_POINTER && len > 3 && tud_hid_n_get_protocol((uint8_t) inst) == HID_PROTOCOL_BOOT) len = 3;
        if (tud_hid_n_report((uint8_t) inst, r.id, r.data, len)) xQueueReceive(s_queue[inst], &r, 0);
    }
    xSemaphoreGive(s_send_lock);
}

static size_t usb_queued() {
    size_t n = 0;
    for (int i = 0; i < INST_COUNT; i++)
        if (s_queue[i] != nullptr) n += uxQueueMessagesWaiting(s_queue[i]);
    return n;
}

static void usb_drop_queued() {
    for (int i = 0; i < INST_COUNT; i++)
        if (s_queue[i] != nullptr) xQueueReset(s_queue[i]);
}

// ── The component's side ────────────────────────────────────────────────────
void EspidfBleKeyboard::usb_setup_() {
    s_usb_kb = this;
    s_send_lock = xSemaphoreCreateMutexStatic(&s_send_lock_buf);
    for (int i = 0; i < INST_COUNT; i++)
        s_queue[i] = xQueueCreateStatic(QUEUE_DEPTH, sizeof(UsbReport), s_queue_store[i], &s_queue_buf[i]);
    uint8_t mac[6];
    get_mac_address_raw(mac);
    snprintf(s_serial, sizeof(s_serial), "%02X%02X%02X%02X%02X%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    // The PC lists the port under the keyboard's own name.
    s_strings[2] = device_name_.c_str();
    if (usb_vbus_pin_ >= 0) s_config_desc[7] |= TUSB_DESC_CONFIG_ATT_SELF_POWERED;

    tinyusb_config_t cfg = TINYUSB_DEFAULT_CONFIG();
    cfg.port = TINYUSB_PORT_FULL_SPEED_0;
    cfg.phy.skip_setup = false;
    // Without the pin, a board on its own power only sees a pulled cable as the
    // bus going quiet, which is also what a sleeping PC looks like.
    if (usb_vbus_pin_ >= 0) {
        cfg.phy.self_powered = true;
        cfg.phy.vbus_monitor_io = usb_vbus_pin_;
    }
    cfg.descriptor.device = &s_device_desc;
    cfg.descriptor.string = s_strings;
    cfg.descriptor.string_count = sizeof(s_strings) / sizeof(s_strings[0]);
    cfg.descriptor.full_speed_config = s_config_desc;
    const esp_err_t err = tinyusb_driver_install(&cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "USB port failed to start: %s", esp_err_to_name(err));
        return;
    }
    s_usb_ok = true;
    ESP_LOGI(TAG, "USB port is host slot %u: %s%s%s", (unsigned) usb_slot_, INST_KEYS >= 0 ? "keyboard" : "",
             INST_KEYS >= 0 && INST_POINTER >= 0 ? " and " : "", INST_POINTER >= 0 ? "mouse" : "");
}

void EspidfBleKeyboard::usb_loop_() {
    if (!s_usb_ok) return;
    const bool mounted = tud_mounted();
    const bool asleep = mounted && tud_suspended();
    const uint8_t state = !mounted ? USB_UNPLUGGED : asleep ? USB_ASLEEP : USB_READY;
    if (usb_state_.exchange(state) != state && active_slot_ == usb_slot_) pending_lcd_publish_.store(true);  // @state
    // Nothing left over is for whichever PC is plugged in next.
    if (!mounted && usb_queued() > 0) usb_drop_queued();
    if (!mounted) s_usb_leds.store(-1);  // nor are the last one's lock keys

    const bool active = active_slot_ == usb_slot_;
    if (usb_linked_.load()) {
        if (!mounted || !active) usb_unlink_(!mounted);
    } else if (active && mounted && !is_connected_) {
        // Only once the Bluetooth host the switch dropped has gone.
        usb_link_();
    }

    if (asleep) {
        // A key for a sleeping PC wakes it, as a wired keyboard does; it waits
        // in the queue until the PC has resumed the port.
        if (s_wake_wanted.exchange(false) && usb_wake_ms_ == 0) {
            usb_wake_ms_ = millis() | 1;
            if (tud_remote_wakeup())
                ESP_LOGI(TAG, "USB: waking the PC");
            else
                ESP_LOGW(TAG, "USB: the PC hasn't let its USB devices wake it");
        }
        if (usb_wake_ms_ != 0 && millis() - usb_wake_ms_ > USB_WAKE_WAIT_MS) {
            const size_t n = usb_queued();
            usb_drop_queued();
            usb_wake_ms_ = 0;
            if (n > 0) ESP_LOGW(TAG, "USB: the PC didn't wake; %u report(s) dropped", (unsigned) n);
        }
    } else {
        usb_wake_ms_ = 0;
        s_wake_wanted.store(false);
        // Anything that waited for the PC to wake, or that an endpoint refused.
        if (mounted)
            for (int i = 0; i < INST_COUNT; i++)
                if (uxQueueMessagesWaiting(s_queue[i]) > 0) usb_drain(i);
    }
}

void EspidfBleKeyboard::usb_link_() {
    usb_linked_.store(true);
    set_connected(true, USB_CONN_ID);
    queue_paired_state(true);
    pending_host_mac_update_.store(true);
    // set_connected() forgot the last host's lock keys; these are this PC's.
    const int leds = s_usb_leds.load();
    if (leds >= 0) queue_led_state((uint8_t) leds);
    ESP_LOGI(TAG, "USB: the PC on host slot %u is connected", (unsigned) usb_slot_);
}

// `gone`: the PC has left the port, so what it hasn't collected goes too. A
// switch to another host keeps the queue, whose last reports are the releases
// switch_host() sent this PC before leaving it. Runs on whichever task switched
// host, so the paired sensors are left to loop(), as the Bluetooth events leave them.
void EspidfBleKeyboard::usb_unlink_(bool gone) {
    // loop() and a switch on another task can both get here; one does it.
    if (!usb_linked_.exchange(false)) return;
    if (gone) usb_drop_queued();
    set_connected(false, 0);
    queue_paired_state(false);
    pending_host_mac_update_.store(true);
    ESP_LOGI(TAG, gone ? "USB: the PC on host slot %u is gone" : "USB: left host slot %u", (unsigned) usb_slot_);
}

esp_err_t EspidfBleKeyboard::usb_send_(UsbDev dev, uint8_t report_id, const uint8_t *data, uint8_t len) {
    static const int INST[3] = {INST_KEYS, INST_POINTER, INST_EXTRA};
    int inst = INST[dev];
    // What the port leaves out: each kind is said once, and dropped after that.
    // Saying ESP_OK keeps a typing queue from waiting for a key that has nowhere to go.
    uint8_t missing = 0;  // 1 keyboard, 2 mouse, 3 media keys, 4 absolute pointer
    if (inst < 0) missing = dev == USB_KEYS ? 1 : 2;
#ifndef BLE_KB_USB_KEYBOARD
    else if (dev == USB_EXTRA && report_id != 5) missing = 3;
#endif
#ifndef BLE_KB_USB_MOUSE
    else if (dev == USB_EXTRA && report_id == 5) missing = 4;
#endif
    if (missing != 0) {
        if (!(usb_missing_logged_ & (1u << missing))) {
            usb_missing_logged_ |= (uint8_t) (1u << missing);
            static const char *const WHAT[] = {"", "keyboard", "mouse", "media keys", "absolute pointer"};
            ESP_LOGW(TAG, "USB: the port has no %s (usb: in the YAML), so it is left out", WHAT[missing]);
        }
        return ESP_OK;
    }
    if (!s_usb_ok) return ESP_OK;
    UsbReport r{};
    r.id = report_id;
    r.len = len > sizeof(r.data) ? sizeof(r.data) : len;
    memcpy(r.data, data, r.len);
    if (xQueueSend(s_queue[inst], &r, 0) != pdTRUE) return ESP_FAIL;
    if (tud_suspended())
        s_wake_wanted.store(true);
    else
        usb_drain(inst);
    return ESP_OK;
}

uint16_t EspidfBleKeyboard::usb_room_() const {
    UBaseType_t room = QUEUE_DEPTH;
    for (int i = 0; i < INST_COUNT; i++)
        if (s_queue[i] != nullptr) room = std::min(room, uxQueueSpacesAvailable(s_queue[i]));
    return (uint16_t) room;
}

const char *EspidfBleKeyboard::usb_state_text_() const {
    switch (usb_state_.load()) {
        case USB_READY:
            return "USB";
        case USB_ASLEEP:
            return "USB asleep";
        default:
            return "USB unplugged";
    }
}

}  // namespace espidf_ble_keyboard
}  // namespace esphome

// ── TinyUSB's HID callbacks, which it finds at link time ───────────────────
extern "C" {

uint8_t const *tud_hid_descriptor_report_cb(uint8_t instance) {
    using namespace esphome::espidf_ble_keyboard;
#ifdef BLE_KB_USB_KEYBOARD
    if (instance == INST_KEYS) return KEYS_REPORT_DESC;
#endif
#ifdef BLE_KB_USB_MOUSE
    if (instance == INST_POINTER) return POINTER_REPORT_DESC;
#endif
    return EXTRA_REPORT_DESC;
}

uint16_t tud_hid_get_report_cb(uint8_t /*instance*/, uint8_t /*report_id*/, hid_report_type_t /*report_type*/,
                               uint8_t * /*buffer*/, uint16_t /*reqlen*/) {
    return 0;
}

// The keyboard's lock LEDs, from the PC.
void tud_hid_set_report_cb(uint8_t instance, uint8_t /*report_id*/, hid_report_type_t report_type,
                           uint8_t const *buffer, uint16_t bufsize) {
    using namespace esphome::espidf_ble_keyboard;
    if (instance != INST_KEYS || report_type != HID_REPORT_TYPE_OUTPUT || bufsize < 1) return;
    s_usb_leds.store(buffer[0]);
    // Only while this PC is the host: the lock keys shown are the active host's.
    if (s_usb_kb != nullptr && s_usb_kb->usb_linked()) s_usb_kb->queue_led_state(buffer[0]);
}

void tud_hid_report_complete_cb(uint8_t instance, uint8_t const * /*report*/, uint16_t /*len*/) {
    esphome::espidf_ble_keyboard::usb_drain(instance);
}

}  // extern "C"

#endif  // USE_BLE_KB_USB
