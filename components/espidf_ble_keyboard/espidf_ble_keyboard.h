#pragma once
#include "esphome/core/defines.h"
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/components/button/button.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/text_sensor/text_sensor.h"
#ifdef USE_API
#include "esphome/components/api/custom_api_device.h"
#endif
#ifdef USE_TEXT
#include "esphome/components/text/text.h"
#endif
#ifdef USE_BLE_KB_WAKE
#include <array>
#endif
#ifdef USE_BLE_KB_REMOTE_LEARN
#include "esp_gattc_api.h"
#endif
#ifdef USE_BLE_KB_REMOTE_CODES
#include "hid_report.h"
#endif
#include <atomic>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "esp_bt.h"
#include "esp_bt_main.h"
#include "esp_gap_ble_api.h"
#include "esp_gatts_api.h"
#include "nvs_flash.h"
#ifdef USE_BLE_KB_IR
#include "esphome/components/remote_base/remote_base.h"
#endif
#ifdef USE_BLE_KB_PC_HELPER
#include "pc_helper_msg.h"
struct sockaddr_in;
#endif

#ifdef USE_BLE_KEYBOARD_WEB_CONTROL
#include "esphome/components/web_server_base/web_server_base.h"
#include "web_control.h"
#endif
#include "once_gate.h"
#include "stop_book.h"

#ifdef USE_BLE_KB_PEERS
struct mdns_search_once_s;  // a linked keyboard's .local lookup, from mdns.h
#endif


namespace esphome {
namespace espidf_ble_keyboard {

// Maximum number of host slots for multi-host switching
static const uint8_t MAX_HOST_SLOTS = 10;

// The Bluetooth appearance a slot advertises unless its hosts: entry names
// another (HID keyboard). Keep in sync with APPEARANCES in __init__.py.
static const uint16_t APPEARANCE_KEYBOARD = 0x03C1;

/// Render a BLE address as AA:BB:CC:DD:EE:FF. `out` must hold 18 bytes.
void format_bd_addr(const esp_bd_addr_t addr, char out[18]);

// ── Bond-loss recorder ───────────────────────────────────────────────────────
// A bond can disappear days before anyone notices, and by then the log that
// would have explained it is long gone. So every removal is written to NVS with
// its cause, and read back later from /bondlog.

enum BondLossCause : uint8_t {
  BOND_LOSS_NONE = 0,
  BOND_LOSS_DISCONNECT = 1,  ///< stale-bond heuristic acted on an encryption-related disconnect
  BOND_LOSS_REJECT = 2,      ///< reject_host_(): a peer was refused because the slot was taken
  BOND_LOSS_FORGET = 3,      ///< forget_host(): deliberate, from the UI or an action
  BOND_LOSS_CONFIG = 4,      ///< passkey config changed, so every bond was cleared
  BOND_LOSS_MISSING = 5,     ///< an occupied slot had no bond at boot; nothing here removed it
  BOND_LOSS_KEPT = 6,        ///< no longer recorded — a peer could repeat it without limit.
                             ///< The value stays reserved so older records still decode.
  BOND_LOSS_STACK = 7,       ///< pairing failed and Bluedroid itself dropped the bond from flash
};

struct BondLossRecord {
  uint8_t cause{BOND_LOSS_NONE};
  uint8_t reason{0};    ///< HCI disconnect reason for DISCONNECT/KEPT, otherwise 0
  uint8_t slot{0xFF};   ///< 0xFF when the event cannot be attributed to a slot
  esp_bd_addr_t addr{};
  uint32_t uptime_s{0};  ///< seconds since boot, so same-boot events can be ordered
  uint32_t boot_seq{0};  ///< which boot this happened on
};

static const uint8_t BOND_LOG_SLOTS = 8;

/// The whole recorder, stored as one NVS blob. Small enough to keep in RAM and
/// rewrite whole, which keeps the write path free of partial-update states.
struct BondLogBlob {
  uint32_t boot_seq{0};
  uint8_t head{0};   ///< next slot to write
  uint8_t count{0};  ///< valid records, saturating at BOND_LOG_SLOTS
  BondLossRecord rec[BOND_LOG_SLOTS]{};
};

#ifdef USE_BLE_KB_WAKE
// ── Wake packets ─────────────────────────────────────────────────────────────
// The advert a TV in standby turns on for, sent with `wake:<name>` (wake_packets.cpp).
// Written by _wake_to_code in __init__.py, from the bytes in the YAML.
enum WakeSource : uint8_t {
  WAKE_FROM_SLOT,    ///< a host slot's own address
  WAKE_FROM_PUBLIC,  ///< the chip's public address, made that of the TV's remote
  WAKE_FROM_RANDOM,  ///< the remote's address, being a random one
};

struct WakePacket {
  const char *name;
  uint8_t data[ESP_BLE_ADV_DATA_LEN_MAX];
  uint8_t len;
  uint8_t own_at;      ///< where the address it is sent from goes; 0 = nowhere
  bool own_reversed;   ///< that address last byte first
  int8_t slot;         ///< WAKE_FROM_SLOT: whose address; -1 = the host active at the press
  WakeSource source;
  esp_bd_addr_t remote;  ///< the other two: the remote's address
  uint16_t interval;     ///< between two adverts, in 0.625 ms
  uint32_t duration_ms;
};

/// One as it goes out: do_start_advertising() sends it in place of its own advert.
struct WakeAdvert {
  uint8_t data[ESP_BLE_ADV_DATA_LEN_MAX];
  uint8_t len{0};
  esp_bd_addr_t from{};
  bool from_public{false};
  bool connectable{false};
  uint16_t interval{0};
};

enum class WakeRadio : uint8_t { OFF, SENDING, LISTENING };

#endif
#ifdef USE_BLE_KB_REMOTE_CODES
// ── A TV remote's own codes ──────────────────────────────────────────────────
// The report a TV's own remote sends its buttons in, from a host's remote_codes:, for
// `remote:<bytes>` (remote_codes.cpp). Written by _remote_codes_to_code in __init__.py.
struct RemoteCodes {
  uint8_t slot;
  uint8_t id;    ///< the report's number
  uint8_t size;  ///< its bytes
  uint8_t len;   ///< and those of its description
  uint8_t description[REMOTE_CODES_LEN];
  uint8_t release[REMOTE_REPORT_LEN];  ///< sent as the button is let go
};

#endif
#ifdef USE_BLE_KB_REMOTE_IDENTITY
/// Who a host is told this keyboard is, from its remote_identity:: its TV's own remote, for
/// a TV that takes that remote's codes from nothing else. Written by
/// _remote_identity_to_code in __init__.py.
struct RemoteIdentity {
  uint8_t slot;
  const char *name;
  uint8_t ids[7];  ///< who made it (its PnP ID); a 0 first = the keyboard's own
  uint8_t len;     ///< of the advert it calls with; 0 = the keyboard's own
  uint8_t advert[ESP_BLE_ADV_DATA_LEN_MAX];
};

#endif
// ── Keyboard layout abstraction ──────────────────────────────────────────────
struct HidKeyMapping {
  uint8_t modifier;  // 0x00 none, 0x02 LShift, 0x40 RAlt/AltGr, etc.
  uint8_t keycode;   // USB HID usage; 0x00 = unmapped
  uint8_t followup_keycode;  // 0x00 = none; else send {followup_modifier, followup_keycode} after main stroke
  uint8_t followup_modifier; // modifier on the second stroke (e.g. Shift for uppercase accented vowels)
};

// One queued keystroke of typed text, and what is special about it (STROKE_*).
struct TypedStroke {
  uint8_t modifier;
  uint8_t keycode;
  uint8_t flags;
};
enum : uint8_t {
  // A key whose character Caps Lock changes. Decided from the character when the
  // text is queued: a keycode alone can't say, since the key that is M in the US
  // layout types a comma in the Belgian one.
  STROKE_LETTER = 1,
  // Its key-up leaves the modifier down: the digits of an Alt code, which Windows
  // reads as one number only while Alt stays held.
  STROKE_KEEP_MOD = 2,
  // Not a key of its own: Num Lock, tapped first if the host has it off, since an
  // Alt code's digits are keypad keys and those are arrows without it.
  STROKE_NUM_ON = 4,
  // Num Lock tapped again, if STROKE_NUM_ON turned it on.
  STROKE_NUM_BACK = 8,
};

// How a host gets a character its layout has no key for. Keep the values in
// sync with UNICODE_INPUTS in __init__.py.
enum : uint8_t {
  UNICODE_FOLD = 0,     // its plain equivalent, typed through the layout
  UNICODE_WINDOWS = 1,  // Alt + numpad code, for anything in Windows-1252
  UNICODE_LINUX = 2,    // Ctrl+Shift+U, the hex digits and a space (IBus)
  UNICODE_UNSET = 0xFF,
};
/// The plain form of a character no layout types, into `out` (at most 3
/// characters, possibly none). False when there is none.
bool fold_codepoint(uint32_t cp, char out[4]);
/// Its Windows-1252 byte — the number an Alt code types it with — or 0.
uint8_t cp1252_byte(uint32_t cp);

struct UnicodeKeyMapping {
  uint32_t codepoint;
  uint8_t modifier;
  uint8_t keycode;
  uint8_t followup_keycode;  // same semantics as HidKeyMapping
  uint8_t followup_modifier;
};

struct KeyboardLayout {
  const char *id;                        // "us", "uk", ...
  const char *display_name;              // "English (US)"
  const HidKeyMapping *ascii_map;        // 128 entries
  const UnicodeKeyMapping *unicode_map;  // may be nullptr if unicode_map_len == 0
  size_t unicode_map_len;
};

const KeyboardLayout *get_layout_by_id(const char *id);
const KeyboardLayout *default_layout();
size_t layout_count();
const KeyboardLayout *layout_at(size_t i);

class EspidfBleKeyboard : public Component
#ifdef USE_API
    , public api::CustomAPIDevice
#endif
{
 public:
  void setup() override;
  void loop() override;
  float get_setup_priority() const override { return -200.0f; }
#ifdef USE_BLE_KB_PEERS
  void on_shutdown() override;
#endif
  void send_string(const std::string &str);
  /// Before a send_string() that is meant even if it repeats the last: its guard
  /// against a service call delivered twice lets this one through.
  void forget_sent() { last_send_string_ms_ = millis() - 1000; }
  /// Keystrokes queued and not yet typed, counting the one that is down.
  size_t typing_left();
  /// How far the web page's paste may run ahead of the typing: past this many
  /// keystrokes still to go, /string asks it to send the next piece later. A
  /// 5000-character paste otherwise sat in RAM whole for the minutes it types.
  static const size_t MAX_TYPE_BACKLOG = 1000;
  void send_ctrl_alt_del();
  void send_key_combo(uint8_t modifiers, uint8_t keycode);
  void send_sleep();
  void send_shutdown();
  void send_hibernate();
  void send_restart();
  void send_consumer(uint16_t usage);
  void send_power();
  void send_media_play_pause();
  void send_media_next();
  void send_media_prev();
  void send_media_stop();
  void send_media_record();
  void send_volume_up();
  void send_volume_down();
  void send_mute();
  void send_do_not_disturb();
  void send_mouse_click_start(uint8_t buttons);
  void send_mouse_click_release();
  void send_mouse_click(uint8_t buttons);
  // Press-and-hold, the keyboard/consumer counterpart of send_mouse_click_start.
  // The key stays down on the host until release_held() — that is what makes
  // push-to-talk possible; every other keyboard path here taps and releases.
  void key_hold(uint8_t modifiers, uint8_t keycode);
  /// key_hold, but lifting the key first if it is somehow still down — with a
  /// gap, so the host sees the lift as its own report rather than batching it
  /// away with the press that follows.
  void key_repress(uint8_t modifiers, uint8_t keycode);
  /// Hold whatever the active layout types for the first codepoint of `utf8`.
  /// False when nothing on this layout types it, or when it needs a dead-key
  /// compose — that is two strokes, so there is no single key to leave down and
  /// the caller should type it once instead.
  bool hold_char(const std::string &utf8);
  void consumer_hold(uint16_t usage);
  /// Release everything currently held — keys, consumer usage and mouse buttons.
  void release_held();
  bool has_held() const { return held_modifiers_ != 0 || held_key_count_() > 0 ||
                                 held_consumer_ != 0 || held_mouse_buttons_ != 0; }
  /// Is this exact keycode currently down? A caller that is about to press it
  /// again needs to know: holding an already-held key is a no-op, and even a
  /// *tap* of one is dropped from the report (see send_kb_report_), so a key
  /// whose release went missing is dead until something lifts it.
  bool is_key_held(uint8_t keycode) const {
    if (keycode == 0) return false;
    for (uint8_t k : held_keys_) if (k == keycode) return true;
    return false;
  }
  /// Hold whatever `action` resolves to. False if it isn't something that can be
  /// held (text, macros, host switching…), leaving the caller to run it normally.
  bool hold_action(const std::string &action);
  void send_mouse_move(int8_t x, int8_t y);
  void send_mouse_scroll(int8_t wheel);
  // Absolute pointer: x/y in 0..32767 (host maps onto the screen). Tracks the
  // last commanded position for mouse_abs_save / mouse_abs_restore.
  void send_mouse_move_abs(uint16_t x, uint16_t y, uint8_t buttons = 0);
  // Go to a Windows virtual-desktop pixel (primary top-left = 0,0; can be
  // negative) by homing absolute to the origin then stepping relatively. Spans
  // all monitors. Needs pointer acceleration off + 1:1 speed for exactness.
  void send_mouse_goto(int32_t x, int32_t y);

  void set_passkey(uint32_t passkey) {
    passkey_ = passkey;
    has_passkey_ = true;
  }
  void set_passkey_secure_connections(bool enabled) { passkey_secure_connections_ = enabled; }
  bool has_passkey() const { return has_passkey_; }
  uint32_t passkey() const { return passkey_; }
  bool passkey_secure_connections() const { return passkey_secure_connections_; }

  void set_device_name(const std::string &name) { device_name_ = name; }
  const std::string &device_name() const { return device_name_; }

  void set_key_delay_ms(uint32_t ms) { key_delay_ms_ = ms; }
  uint32_t key_delay_ms() const { return key_delay_ms_; }
  void set_unicode_input(uint8_t method) { unicode_input_ = method; }

  // Screen keyboards: an app's own letter grid, for a host whose apps ignore a
  // keyboard's letters and take only a remote's arrows. Each belongs to a host,
  // lives in storage alone and is read when it is asked for; the one in use is
  // the only one held in RAM. See screen_keys.cpp.
  static const uint8_t MAX_SCREEN_KEYS = 6;       // per host
  static const size_t MAX_SCREEN_ROWS_LEN = 400;  // the Keys box, as typed
  static const uint8_t MAX_SCREEN_CELLS = 200;    // rows x columns
  struct ScreenKeysCfg {
    std::string name;    // a-z 0-9 _, 1-15
    std::string app;     // the spare that opens its app ("spare3", "spare3@long"), or none
    std::string open;    // the action that reaches its search screen
    std::string rows;    // the grid: a line a row, a character a key
    std::string start;   // the key highlighted when search opens, as written in rows
    uint16_t gap{250};   // ms between presses
    uint8_t wide{0};     // Up/Down from a wide key: 0 its first column, 1 its middle, 2 the column it was entered from,
                         // 3 as 2, and up from a page's bottom row back where it came down
    bool stop{false};    // spell up to the first Space and nothing after it (an app that greys keys out)
  };
  /// The grid of one in use: see screen_keys.cpp. One block, the cells and the
  /// path-finder's working room after it.
  struct ScreenGrid {
    char name[16];
    uint8_t rows, cols, wide, r, c;   // r,c: where the highlight is taken to be
    uint8_t prow;                     // rows a page; its pages lie one under another
    uint8_t mem;                      // wide 3: the column it last came down onto the bottom row from
    uint8_t stop;                     // 1: stops after a Space; 2: has, and spells nothing more
    uint16_t gap;
    uint16_t *cell;                   // rows x cols
    uint8_t *work;                    // 5 x rows x cols
  };
  /// The host's screen keyboard in place `index` (0 to MAX_SCREEN_KEYS-1). False
  /// when there is none there. Each is a blob of its own, sk<slot>_<index>.
  bool get_screen_keys(uint8_t slot, uint8_t index, ScreenKeysCfg &out) const;
  /// How much of storage the host's take, for sizing a reply that lists them.
  size_t screen_keys_size(uint8_t slot) const;
  /// Saves one, replacing `was` (its name before an edit) or one of its own
  /// name. nullptr when saved, else what is wrong with it.
  const char *set_screen_keys(uint8_t slot, const std::string &was, const ScreenKeysCfg &cfg);
  bool delete_screen_keys(uint8_t slot, const std::string &name);
  /// The one typed text is being spelled on for the active host, or "".
  std::string screen_keys_armed() const;
  /// The spare last pressed for a host — the app it is on, as far as this keyboard knows.
  std::string station(uint8_t slot) const {
    LockGuard guard(shared_lock_);
    return slot < MAX_HOST_SLOTS ? station_[slot] : "";
  }
  /// A key from a typing box while one is in use: Backspace presses the grid's,
  /// Enter is dropped (it would press the highlighted letter again). True when taken.
  bool screen_keys_take_key(uint8_t modifiers, uint8_t keycode);
  /// Text waits its turn to be spelled, and only so much of it: true when `more`
  /// characters would not fit behind what is already waiting. A caller that can
  /// send again later should.
  bool screen_keys_busy(size_t more);
  static const size_t MAX_SPELL_BACKLOG = 256;

  // Typing per host: its pace, and how it gets characters its layout lacks.
  // YAML gives defaults — the top level, then the slot's hosts: entry — and Host
  // Actions saves a host's own in NVS, which wins. 0 and UNICODE_UNSET are "not
  // set at this level".
  struct TypingCfg {
    uint16_t delay{0};
    uint8_t method{UNICODE_UNSET};
  };
  void set_host_slot_typing(uint8_t slot, uint16_t delay_ms, uint8_t method) {
    if (slot < MAX_HOST_SLOTS) {
      host_slot_configs_[slot].key_delay_ms = delay_ms;
      host_slot_configs_[slot].unicode_input = method;
    }
  }
  /// What Host Actions saved for the slot.
  TypingCfg get_slot_typing(uint8_t slot) const {
    return slot < MAX_HOST_SLOTS ? typing_[slot] : TypingCfg{};
  }
  /// What applies when Host Actions saved nothing: the slot's YAML, else the top level's.
  TypingCfg get_slot_typing_default(uint8_t slot) const;
  bool set_slot_typing(uint8_t slot, uint16_t delay_ms, uint8_t method);
  static const char *unicode_input_name(uint8_t method);
  /// UNICODE_UNSET for anything that isn't one of the names.
  static uint8_t unicode_input_from(const std::string &name);

  // Safety net for a hold whose release never arrives (browser closed mid-press,
  // a lost on_release). 0 = off: a held key then stays down until something
  // releases it, the host disconnects, or the slot changes.
  void set_max_key_hold_ms(uint32_t ms) { max_key_hold_ms_ = ms; }
  uint32_t max_key_hold_ms() const { return max_key_hold_ms_; }

  void set_web_control(bool enabled) { web_control_enabled_ = enabled; }
  void set_api_services(bool enabled) { api_services_enabled_ = enabled; }
  void set_ha_action(bool enabled) { ha_action_enabled_ = enabled; }
  bool ha_action_enabled() const { return ha_action_enabled_; }
  void set_host_slots(uint8_t slots) { host_slots_ = slots > MAX_HOST_SLOTS ? MAX_HOST_SLOTS : slots; }

  // Keyboard layout, per host. A host's own — picked on the web page, saved in
  // NVS "lay<slot>" — wins; without one it gets its hosts: entry's layout:, then
  // the keyboard-wide pick older firmware saved (kept until keyboard_layout
  // changes), then keyboard_layout.
  void set_keyboard_layout(const std::string &id);      // YAML default
  /// "" goes back to the default. False for an unknown id or a failed save.
  bool set_slot_layout(uint8_t slot, const std::string &id);
  /// The host's own, or nullptr.
  const KeyboardLayout *get_slot_layout(uint8_t slot) const {
    return slot < MAX_HOST_SLOTS ? slot_layout_pick_[slot] : nullptr;
  }
  /// What the host gets without one of its own.
  const KeyboardLayout *get_slot_layout_default(uint8_t slot) const;
  const KeyboardLayout *active_layout() const { return active_layout_; }
  const char *active_layout_id() const { return active_layout_ != nullptr ? active_layout_->id : "us"; }

  // Web mouse sensitivity
  void set_mouse_sensitivity(float s) { mouse_sensitivity_ = s; }
  void set_mouse_accel(float a) { mouse_accel_ = a; }
  void set_mouse_max_speed(float m) { mouse_max_speed_ = m; }
  void set_scroll_sensitivity(float s) { scroll_sensitivity_ = s; }

  // Absolute-pointer screen geometry (for pixel + multi-monitor addressing).
  // screen size = the pixel space the host maps 0..32767 onto (a single
  // resolution, or the whole virtual desktop for a spanned multi-monitor setup).
  struct MonitorRect { int32_t x, y; uint32_t width, height; bool primary; };
  void set_screen_size(uint32_t w, uint32_t h) { screen_w_ = w; screen_h_ = h; }
  void add_monitor(int32_t x, int32_t y, uint32_t w, uint32_t h, bool primary = false) {
    monitors_.push_back({x, y, w, h, primary});
  }
  // Calibration multipliers for mouse_goto's relative step (compensate the host's
  // pointer-speed / DPI scaling so a count maps 1:1 to a pixel). 1.0 = no scaling.
  // X and Y are independent because some hosts scale the axes differently.
  void set_mouse_goto_scale(float s) { goto_scale_x_ = s; goto_scale_y_ = s; }  // both
  void set_mouse_goto_scale_x(float s) { goto_scale_x_ = s; }
  void set_mouse_goto_scale_y(float s) { goto_scale_y_ = s; }
  float mouse_goto_scale_x() const { return goto_scale_x_; }
  float mouse_goto_scale_y() const { return goto_scale_y_; }
  // Last mouse_goto target (Windows virtual-desktop coords) — for the web Finder
  // to mark where the cursor was last sent, from any source.
  int32_t last_goto_x() const { return last_goto_x_; }
  int32_t last_goto_y() const { return last_goto_y_; }
  // Per-host calibration: persist/restore the goto scale per host slot in NVS, so
  // each paired host (different DPI / pointer settings) keeps its own values.
  bool save_goto_scale_for_host();   // false: storage refused it, and it holds until the next switch
  void load_goto_scale_for_host(uint8_t slot);
  // Backup/restore accessors: read or write any slot's stored calibration
  // without disturbing the live values (load_goto_scale_for_host applies what it
  // reads, and save_goto_scale_for_host only ever writes the active slot).
  bool get_saved_goto_scale(uint8_t slot, float &x, float &y) const;
  bool set_saved_goto_scale(uint8_t slot, float x, float y);
  // Reset the goto scale back to the YAML-configured defaults and save to host.
  bool reset_goto_scale_for_host() {
    goto_scale_x_ = yaml_goto_scale_x_;
    goto_scale_y_ = yaml_goto_scale_y_;
    return save_goto_scale_for_host();
  }
  uint32_t screen_width() const { return screen_w_; }
  uint32_t screen_height() const { return screen_h_; }
  const std::vector<MonitorRect> &get_monitors() const { return monitors_; }
  // Device-space coords of the primary monitor's top-left = the Windows (0,0)
  // origin that mouse_goto homes to. Used by the web Position Finder to emit
  // mouse_goto values. Defaults to (0,0) if no monitor is marked primary.
  int32_t primary_origin_x() const {
    for (const auto &m : monitors_) if (m.primary) return m.x;
    return 0;
  }
  int32_t primary_origin_y() const {
    for (const auto &m : monitors_) if (m.primary) return m.y;
    return 0;
  }
#ifdef USE_BLE_KB_HOST_MONITORS
  // A host's own desktop, from monitors / screen_width / screen_height in its
  // hosts: entry. While that host is active the Position Finder, mouse_abs_px,
  // mouse_abs_mon and mouse_goto's corner route use it in place of the values
  // above; a host without one uses those, as before. Filled in from the YAML
  // before setup() and never changed after, so any task may read it.
  struct HostScreen { uint8_t slot; uint32_t w, h; std::vector<MonitorRect> mons; };
  // A second hosts: entry for the same slot replaces the first, monitors and all.
  void set_host_slot_screen(uint8_t slot, uint32_t w, uint32_t h) {
    host_screen_for_(slot) = HostScreen{slot, w, h, {}};
  }
  void add_host_slot_monitor(uint8_t slot, int32_t x, int32_t y, uint32_t w, uint32_t h, bool primary) {
    host_screen_for_(slot).mons.push_back({x, y, w, h, primary});
  }
  // The active host's own desktop; nullptr for a host that uses the top-level one.
  const HostScreen *active_host_screen() const {
    const uint8_t slot = active_slot_;
    for (const auto &s : host_screens_) if (s.slot == slot) return &s;
    return nullptr;
  }
#endif
  float mouse_sensitivity() const { return mouse_sensitivity_; }
  float mouse_accel() const { return mouse_accel_; }
  float mouse_max_speed() const { return mouse_max_speed_; }
  float scroll_sensitivity() const { return scroll_sensitivity_; }

  struct ButtonInfo {
    std::string name;
    std::string action;
  };
  void register_button(const std::string &name, const std::string &action) {
    buttons_.push_back({name, action});
  }
  const std::vector<ButtonInfo> &get_buttons() const { return buttons_; }

  // User-editable macros (NVS-persisted, web-editable)
  // 32 since v1.17.0; 16 before. They live in RAM, so the count and the text are
  // both capped: a full set of 32 at the old 255-character limit took ~9 KB, on
  // a device whose free heap can dip to a few KB — the reason neither is higher.
  static const uint8_t MAX_MACROS = 32;
  // The longest macro action, in bytes. 1000 since v1.24.0, 255 before; older
  // firmware skips a longer one when it loads the macros.
  static const uint16_t MAX_MACRO_LEN = 1000;
  // Every macro's name and action together, in bytes: what 32 macros at the old
  // limit (31 + 255 each) could already take, so a few long ones fit where many
  // short ones did and the heap goes no lower than it could before.
  static const uint16_t MAX_MACRO_TEXT = 9216;
  /// Name and action bytes of every stored macro.
  size_t macro_text() const;
  /// Whether a macro this long fits MAX_MACRO_TEXT in place of the one at
  /// `skip_index` (-1 when adding). One that doesn't grow always fits.
  bool macro_text_fits(int skip_index, size_t name_len, size_t action_len) const;
  const std::vector<ButtonInfo> &get_macros() const { return macros_; }
  /// Goes up each time Host Actions, an on-connect action or the macros are
  /// saved, whoever saved them. /status carries it, so an open page reads those
  /// lists again when another tab, Home Assistant or a linked keyboard changed
  /// them, instead of showing them as they were until a refresh.
  uint32_t edits() const { return edits_.load(); }
  /// False, with nothing changed, when it is over a limit, or when storage refuses it,
  /// which only the log tells apart.
  bool add_macro(const std::string &name, const std::string &action);
  bool update_macro(uint8_t index, const std::string &name, const std::string &action);
  bool delete_macro(uint8_t index);
  /// True if `name` is usable as a macro name: no '|' (it would split a
  /// `macro:<name>` reference into steps or alternate: branches) and not
  /// already taken. `skip_index` excludes the row being edited; pass -1 when
  /// adding. Public so the web handlers can report *why* a save was refused.
  bool macro_name_available(const std::string &name, int skip_index) const;

  // Per-host action overrides: remap a named action for one host slot, so the
  // same button does the right thing on whichever host is active. Motivating
  // case: "record" sends HID Record (0x00B2), which Windows ignores entirely —
  // a Windows slot can remap it to Game Bar's Win+Alt+R while a TV slot keeps
  // the HID usage. YAML sets defaults; the web UI persists overrides to NVS.
  // Resolution order: NVS override, then YAML override, then built-in.
  // 48 a slot: a No BLE slot sends no HID, so an IR page needs one on every key
  // it uses — Style 6 alone has 26 — and a tablet page can program all 32 spares
  // with room left for the keys around them. Eight was sized for remapping
  // Record. Raising it costs nothing held: the lists grow only as overrides are
  // added, and MAX_OVERRIDE_TEXT below is what bounds the memory.
  static const uint8_t MAX_OVERRIDES = 48;  // per slot
  // Overrides live in RAM, a typical ha_action: one about 130 bytes of heap, so
  // the name and action text of every override — saved and YAML, all slots — is
  // capped as well. 8000 is about a hundred typical ones, three full IR pages,
  // for roughly 13 KB: enough to use, and not enough to take the ~25 KB
  // free-heap trough down to where an allocation fails.
  static const uint16_t MAX_OVERRIDE_TEXT = 8000;
  // The longest action string a slot stores: an override's, or its on-connect action.
  static const size_t MAX_ACTION_LEN = 255;
  /// What a host slot runs each time its host connects and is ready for keys;
  /// empty for nothing. Stored in NVS, so it is set from the page, not YAML.
  const std::string &get_on_connect(uint8_t slot) const;
  bool set_on_connect(uint8_t slot, const std::string &action);
  void set_host_slot_override(uint8_t slot, const std::string &name, const std::string &action);
  enum class OverrideSave : uint8_t { OK, BAD, HOST_FULL, TEXT_FULL, WRITE_FAILED };
  OverrideSave set_override(uint8_t slot, const std::string &name, const std::string &action);
  /// Name and action characters of every override held, saved and YAML.
  size_t override_text() const;
  OverrideSave clear_override(uint8_t slot, const std::string &name);   // BAD: none of that name
  /// What a slot's Host Actions are called (host_labels.h): its NVS blob of
  /// "name=label\n" lines, "" for none. Read each time and never held — names are
  /// for people, and nothing that runs a key needs one.
  std::string override_labels(uint8_t slot) const;
  /// Calls a slot's `name` `label`, or takes its name away when `label` is empty.
  /// False for a bad name or label, a full blob, or NVS refusing the write.
  bool set_override_label(uint8_t slot, const std::string &name, const std::string &label);
  const std::vector<ButtonInfo> &get_yaml_overrides(uint8_t slot) const { return yaml_overrides_[slot]; }
  const std::vector<ButtonInfo> &get_nvs_overrides(uint8_t slot) const { return nvs_overrides_[slot]; }
  /// True if `name` is usable as an override name (no separator characters that
  /// would corrupt the NVS blob, and within the length cap).
  static bool valid_override_name(const std::string &name);

  // Per-host hidden remote buttons. Presentation only — the actions still run
  // from macros, YAML and the API; this just removes the buttons from the
  // remote for hosts that have no use for them. Stored separately from the
  // overrides above so it doesn't eat into MAX_OVERRIDES.
  // Spare remote buttons: `spare1`..`spare<MAX_SPARES>`. They send nothing on
  // their own and exist purely as names to hang a per-host override on, for the
  // keys a remote layout needs that have no standard HID usage worth guessing.
  // 32: a real remote's app-launcher row alone wants four to ten of them on top
  // of the keys that have no standard usage (Input, Settings, Replay…), and a
  // tablet page of programmed keys wants a grid of them. Eight ran out on the
  // fuller layouts, sixteen on the grids. The count costs nothing here — this is
  // a bound, not a table — and is_spare_action's two-digit parse covers it.
  static const uint8_t MAX_SPARES = 32;
  static bool is_spare_action(const std::string &action);
  // A Host Action that only reaches a screen keyboard (screen_search, by name or
  // not, or screen_keys:): a spare given one is a search key, not a station.
  static bool is_screen_keys_action(const std::string &body);

  /// What saving one of a slot's settings came to. Only OK changes anything: BAD is a
  /// slot or a value it can't take, WRITE_FAILED one that storage refused.
  enum class SlotSave : uint8_t { OK, BAD, WRITE_FAILED };

  // 64, not the button count: "None" in the Remote Buttons panel saves *every*
  // action as hidden, so this ceiling has to clear the whole catalogue with room
  // for the ones added after it. The NVS blob stays well inside its 4000-byte
  // limit at this size (see load_hidden_'s length guard).
  static const uint8_t MAX_HIDDEN = 96;
  const std::vector<std::string> &get_hidden(uint8_t slot) const { return hidden_[slot]; }
  SlotSave set_hidden(uint8_t slot, const std::vector<std::string> &names);  // replaces the set
  /// The active slot's hidden list as a comma-separated string, for the text sensor.
  std::string hidden_csv(uint8_t slot) const;

  // Per-host hold-to-repeat for the web remote. Like the hidden list above this
  // is presentation only: the browser does the timing and just sends the same
  // press again, so nothing here touches execute_action(). Stored per slot
  // because a TV wants a fast volume ramp while a PC may want only the D-pad.
  static const uint8_t MAX_REPEAT_BUTTONS = 96;  // clears the whole button catalogue, as MAX_HIDDEN does
  // Bounds. `rate` cannot go below the 30ms dedup guard in send_consumer() /
  // send_key_combo() — a faster repeat of the same action would be silently
  // dropped there, so a too-low rate must be clamped, not honoured.
  static const uint16_t REPEAT_DELAY_MIN = 100, REPEAT_DELAY_MAX = 2000;
  static const uint16_t REPEAT_RATE_MIN = 50, REPEAT_RATE_MAX = 2000;
  struct RepeatCfg {
    /// False = this slot was never configured, so the browser falls back to the
    /// page's own `data-repeat` defaults. Distinct from a configured-but-empty
    /// list, which means "nothing repeats on this host".
    bool set{false};
    uint16_t delay{400};  // held this long before repeating starts
    uint16_t rate{180};   // and once per this long after that
    std::vector<std::string> names;
  };
  const RepeatCfg &get_repeat(uint8_t slot) const { return repeat_[slot]; }
  SlotSave set_repeat(uint8_t slot, uint16_t delay, uint16_t rate,
                      const std::vector<std::string> &names);  // replaces the set
  SlotSave clear_repeat(uint8_t slot);  // back to the page defaults

  // Per-host press-and-hold (push-to-talk) for the web remote. Unlike the repeat
  // list above this one does reach the device: the browser sends a hold on
  // pointerdown and a release on pointerup, so the key stays down on the host
  // for exactly as long as the button is held.
  static const uint8_t MAX_HOLD = 96;  // clears the whole button catalogue, as MAX_HIDDEN does
  const std::vector<std::string> &get_hold(uint8_t slot) const { return hold_[slot]; }
  SlotSave set_hold(uint8_t slot, const std::vector<std::string> &names);  // replaces the set
  /// The button in `names` that is already in the other per-host list for this
  /// slot, or an empty string. Hold-while-held and repeat-while-held are the
  /// same gesture, so one button cannot be in both.
  std::string hold_repeat_conflict(uint8_t slot, const std::vector<std::string> &names,
                                   bool checking_hold) const;
  /// The active slot's hold list as a comma-separated string, for the text sensor.
  std::string hold_csv(uint8_t slot) const;
  /// A long press sends `<key>@long`, and a Host Action of that name is the
  /// key's second action. The keys that have one on this slot, saved or YAML,
  /// without the suffix — what the page and the card time a long press for.
  static bool is_long_name(const std::string &name) {
    return name.size() > 5 && name.compare(name.size() - 5, 5, "@long") == 0;
  }
  std::vector<std::string> long_keys(uint8_t slot) const;

  // Per-host remote style: which template the web remote is drawn from for this
  // host, so a media-box slot gets a compact remote shaped for it while a PC
  // slot keeps the full one. Deliberately opaque here — the device stores an id and hands it
  // out with /hosts, and the page decides what it looks like. That way a new
  // built-in style is a page change alone, and an id this firmware has never
  // heard of (a custom one, or a newer page) still round-trips.
  // A slot that never advertises: a remote page whose keys drive Home Assistant
  // (an IR blaster, say) with no host on the other end. Everything else about a
  // slot still applies — its style, overrides, hidden/hold/repeat lists and its
  // place in the switcher — only the radio stays quiet. HID actions on such a
  // slot go nowhere, because there is nothing connected to send them to. The
  // YAML's advertise: sets it, and the device's own choice wins over that.
  bool slot_broadcasts(uint8_t slot) const {
#ifdef USE_BLE_KB_USB
    if (slot == usb_slot_) return false;  // the USB port: a cable, never a radio
#endif
    return slot >= MAX_HOST_SLOTS || (broadcast_mask_ & (uint16_t) (1u << slot)) != 0;
  }
  /// Persist the choice, and act on it now when it is the active slot — the tick
  /// would otherwise do nothing until the next host switch. The YAML's own value
  /// is stored as no choice, so the YAML has the slot back. With must_save false, as
  /// from a key or an automation, one that storage refuses still holds until a restart.
  SlotSave set_slot_broadcast(uint8_t slot, bool on, bool must_save = true);
#ifdef USE_BLE_KB_USB
  // The USB port (usb_hid.cpp): the host slot that is the PC an ESP32-S3 is
  // plugged into. _usb_host in __init__.py has the YAML's rules.
  void set_usb_slot(uint8_t slot) { usb_slot_ = slot; }
  void set_usb_vbus_pin(int pin) { usb_vbus_pin_ = (int8_t) pin; }
  uint8_t usb_slot() const { return usb_slot_; }
  static constexpr uint8_t USB_UNPLUGGED = 0, USB_READY = 1, USB_ASLEEP = 2;
  /// USB_UNPLUGGED (or not set up yet), USB_READY or USB_ASLEEP.
  uint8_t usb_state() const { return usb_state_.load(); }
  /// Whether the keyboard's link is the USB port rather than a Bluetooth host.
  bool usb_linked() const { return usb_linked_.load(); }
  bool usb_slot_active() const { return active_slot_ == usb_slot_; }
#endif

  static const uint8_t MAX_STYLE_LEN = 15;
  const std::string &get_remote_style(uint8_t slot) const;
  /// Empty clears the slot back to the default style.
  SlotSave set_remote_style(uint8_t slot, const std::string &id);
  static bool valid_style_id(const std::string &id);

  // User-authored styles, stored whole as the compact JSON the page uploads.
  // Opaque too: the browser validates the structure (it is the only thing that
  // can — it owns the button catalogue), the device guards size and character
  // range. Uploaded in chunks because the web server takes 512 bytes of URL.
  // Kept in NVS only, as icons are: the device never needs the bytes itself, so
  // a style is read when a page asks for the list and dropped once it is sent,
  // and the list goes out one style at a time rather than built in one block.
  // That is what lets a style run to 5000 characters — a style with groups of
  // keys takes room — when eight of them held in RAM, at 1500 each, already
  // stood against the ~23 KB free-heap trough. What a read needs is one block
  // the size of the largest style.
  static const uint8_t MAX_CUSTOM_TEMPLATES = 8;
  static const uint16_t MAX_TEMPLATE_LEN = 5000;
  /// Stored length of the style in slot `index`; 0 when that slot is free.
  uint16_t get_custom_template_size(uint8_t index) const;
  /// One style's JSON, straight from NVS. False = a free slot, or a read failure.
  bool read_custom_template(uint8_t index, std::string &out) const;
  /// Append one chunk of an upload; seq 0 starts a new one. False = out of
  /// order, too long, or contains characters that can't survive the JSON trip.
  bool stage_template_chunk(uint16_t seq, const std::string &data);
  enum class TplSave : uint8_t { OK, NOTHING_STAGED, WRITE_FAILED };
  TplSave commit_template(uint8_t index);   // staged bytes -> storage slot
  bool delete_template(uint8_t index);

  // Imported button artwork: a logo pasted into the web page and converted there
  // into a small JSON record of path data. Opaque here for the same reason
  // styles are — the browser owns the validator, and re-applies it on every
  // draw. The bodies are not kept in RAM either. A logo runs to a few KB,
  // sixteen of them would sit against the ~23 KB free-heap trough, and the
  // device never needs the bytes itself; only a browser does. So the names live
  // here and a body is read from NVS when one is asked for, then dropped.
  static const uint8_t MAX_ICONS = 16;
  static const uint16_t MAX_ICON_LEN = 4200;
  /// Name of the icon in storage slot `index`; empty when that slot is free.
  const std::string &get_icon_name(uint8_t index) const;
  uint16_t get_icon_size(uint8_t index) const;
  /// One body, straight from NVS. False = no icon by that name, or a read failure.
  bool read_icon(const std::string &name, std::string &out) const;
  /// As stage_template_chunk, into the same buffer, capped at MAX_ICON_LEN.
  bool stage_icon_chunk(uint16_t seq, const std::string &data);
  enum class IconSave : uint8_t { OK, BAD_NAME, NOTHING_STAGED, FULL, WRITE_FAILED };
  /// Staged bytes -> the slot already holding `name`, else the first free one.
  IconSave commit_icon(const std::string &name);
  bool delete_icon(const std::string &name);
#ifdef USE_BLE_KB_IR

  // IR codes (ir_codes.cpp): learned through `ir_receiver`, pasted on the page or
  // restored from a backup, and sent with `ir:<name>` through `ir_transmitter`.
  // Stored like the icons, a body to a slot and only the names and sizes in RAM.
  // A body is text, "<carrier Hz>:<µs>,-<µs>,…", marks positive: ESPHome's own
  // raw form, so a code pastes in straight from a receiver's log line.
  static const uint8_t MAX_IR_CODES = 32;
  static const uint16_t MAX_IR_LEN = 4000;
  void set_ir_transmitter(remote_base::RemoteTransmitterBase *transmitter) { ir_tx_ = transmitter; }
  void set_ir_receiver(remote_base::RemoteReceiverBase *receiver) { ir_rx_ = receiver; }
  remote_base::RemoteReceiverListener *get_ir_listener() { return &ir_listener_; }
  void set_ir_carrier(uint32_t hz) { ir_carrier_hz_ = hz; }
  bool has_ir_transmitter() const { return ir_tx_ != nullptr; }
  bool has_ir_receiver() const { return ir_rx_ != nullptr; }
  uint32_t ir_carrier() const { return ir_carrier_hz_; }
  /// Name of the code in slot `index`; empty when the slot is free.
  const char *ir_code_name(uint8_t index) const { return index < MAX_IR_CODES ? ir_names_[index] : ""; }
  uint16_t ir_code_size(uint8_t index) const { return index < MAX_IR_CODES ? ir_sizes_[index] : 0; }
  bool read_ir_code(const std::string &name, std::string &out) const;
  /// As stage_template_chunk, into the same buffer, capped at MAX_IR_LEN.
  bool stage_ir_chunk(uint16_t seq, const std::string &data);
  enum class IrSave : uint8_t { OK, BAD_NAME, BAD_CODE, NOTHING_STAGED, FULL, WRITE_FAILED };
  /// Staged text -> the slot already holding `name`, else the first free one.
  IrSave commit_ir_code(const std::string &name);
  bool delete_ir_code(const std::string &name);
  /// Arm the receiver: the next frame it hears is stored as `name`. An empty
  /// name cancels. False for a bad name, or with no receiver.
  bool ir_learn(const std::string &name);
  /// {"state":"idle|waiting|done|timeout|full|failed","name":"…","left":s}
  void append_ir_learn_json(std::string &json) const;
  /// From the receiver, on the loop.
  bool ir_on_receive_(remote_base::RemoteReceiveData data);
#endif
#ifdef USE_BLE_KB_PC_HELPER

  // PC Helper (pc_helper.cpp, docs/pc_helper.bat): the real cursor, monitor
  // layout, volume and app in front of the PC that is the active host.
  void set_pc_helper(const std::string &key, uint16_t port) {
    pc_helper_key_ = key;
    pc_helper_port_ = port;
  }
  /// Every helper heard since boot, as /pc gives them to the page.
  void append_pc_helper_json(std::string &json);
#ifdef USE_BLE_KB_PC_SENSORS
  /// The PC on one host slot, whichever host is active: its free memory with `mem`, else
  /// its CPU load, both in %.
  void add_pc_sensor(uint8_t slot, bool mem, sensor::Sensor *s);
#endif
#endif
#ifdef USE_BLE_KB_WAKE

  // Wake packets (wake_packets.cpp): the Bluetooth advert that turns a TV on.
  void add_wake_packet(const WakePacket &packet) {
    wake_packets_.reserve(wake_packets_.size() + 1);  // no room for more than there are
    wake_packets_.push_back(packet);
  }
  /// The chip's one public address, set before Bluetooth starts: the TV remote's, to
  /// send as it, or the TV's, to listen as it. No host slot uses it.
  void set_wake_public_address(const std::array<uint8_t, 6> &address) {
    wake_public_ = address;
    wake_public_set_ = true;
  }
  /// What has the radio in place of the usual advertising, and the packet when it
  /// is one. From do_start_advertising(), so on any task.
  WakeRadio wake_advert_(WakeAdvert &out);
  /// Whether an advert that comes on now is one too many: since it was asked for, its host
  /// has connected, its slot was told not to advertise, or listening or learning began.
  bool wake_stray_advert_() const {
    const uint32_t now = wake_now_.load();
    if (now != 0) return (now & (WAKE_LISTEN | WAKE_LEARN)) != 0;
    return wake_host_in_() || !slot_broadcasts(active_slot_);
  }
#ifdef USE_BLE_KB_WAKE_LISTEN
  void set_wake_listen_as_tv(bool as_tv) { wake_listen_as_tv_ = as_tv; }
  /// A Bluetooth event, on the stack's task. True when it was the listener's.
  bool wake_heard_(esp_gap_ble_cb_event_t event, const esp_ble_gap_cb_param_t *param);
#endif
#ifdef USE_BLE_KB_REMOTE_LEARN
  /// Learning a remote's buttons (remote_learn.cpp): the address of the one to learn, when
  /// it isn't to be whichever is in pairing mode.
  void set_learn_only(const std::array<uint8_t, 6> &address) {
    learn_only_ = address;
    learn_only_set_ = true;
  }
  /// Bluetooth events, on the stack's task. True when it was the remote's and no host's.
  bool learn_gap_(esp_gap_ble_cb_event_t event, const esp_ble_gap_cb_param_t *param);
  bool learn_server_(esp_gatts_cb_event_t event, const esp_ble_gatts_cb_param_t *param);
  void learn_client_(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if, const esp_ble_gattc_cb_param_t *param);
#endif
#endif
#ifdef USE_BLE_KB_REMOTE_CODES

  // A TV remote's own codes (remote_codes.cpp).
  void add_remote_codes(const RemoteCodes &codes) {
    remote_codes_.reserve(remote_codes_.size() + 1);  // no room for more than there are
    remote_codes_.push_back(codes);
  }
  /// The ones of a host slot; null for one without.
  const RemoteCodes *remote_codes_of(int slot) const {
    for (const auto &codes : remote_codes_)
      if (codes.slot == slot) return &codes;
    return nullptr;
  }
  /// The connected host reads which reports this keyboard has. On the stack's task.
  void remote_codes_read_();
  /// ... and asks to be sent the one with the codes, or no longer. On the stack's task.
  void remote_codes_wanted_(bool wanted);
#endif
#ifdef USE_BLE_KB_REMOTE_IDENTITY
  /// A host slot that says it is its TV's remote.
  void add_remote_identity(const RemoteIdentity &who) {
    remote_identities_.reserve(remote_identities_.size() + 1);
    remote_identities_.push_back(who);
  }
  /// Who that slot says it is; null for one that says it is this keyboard.
  const RemoteIdentity *remote_identity_of(int slot) const {
    for (const auto &who : remote_identities_)
      if (who.slot == slot) return &who;
    return nullptr;
  }
  /// The connected host reads who made this keyboard: the ids, or the name, which stays the
  /// keyboard's own. On the stack's task.
  void remote_identity_read_(bool ids);
#endif

  /// Run an action string on the component's own action task instead of the
  /// caller's. The web server's task has 4352 bytes, and a chain measured on
  /// device went seven execute_action frames deep with 52 bytes left — one more
  /// frame overflowed it and rebooted the device. The main loop is not an
  /// option either: `delay:` blocks with vTaskDelay, so a chain with delays in
  /// it would stall ESPHome for its whole duration. Returns immediately; the
  /// caller does not learn whether the action ran.
  /// False when the queue was full and the action was dropped (and logged).
  bool queue_action(const std::string &action);

  /// Execute an action string (combo:, consumer:, named actions, or literal text).
  /// Used by buttons, macros, web API, and YAML automations.
  void execute_action(const std::string &action);
  /// Execute a macro by index. Returns false if index is out of range.
  /// Indices shift when an earlier macro is deleted — prefer the name overload
  /// below, which survives that.
  bool execute_macro(uint8_t index);
  /// Execute a macro by name — the stable identifier, and the same one
  /// `macro:<name>` uses. Returns false (and logs) if no macro has that name.
  /// Overload resolution keeps `execute_macro(0)` on the index form above: an
  /// integral conversion beats the user-defined const char* -> std::string.
  bool execute_macro(const std::string &name);

#ifdef USE_BLE_KEYBOARD_WEB_CONTROL
  void set_web_server_base(web_server_base::WebServerBase *base) { web_server_base_ = base; }

  /// The control page, gzip-compressed at codegen from web_page.html. It points
  /// at a progmem array in main.cpp, so the handler can serve it straight out of
  /// flash without copying it to the heap.
  void set_web_page(const uint8_t *data, size_t size) {
    web_page_ = data;
    web_page_size_ = size;
  }
  const uint8_t *web_page() const { return web_page_; }
  size_t web_page_size() const { return web_page_size_; }

  /// Whether the handler checks that Host names this device — the part of the
  /// cross-origin defence a rebinding attack would otherwise walk through.
  /// Off for setups the check cannot anticipate, a reverse proxy above all.
  void set_web_host_check(bool on) { web_host_check_ = on; }
  bool web_host_check() const { return web_host_check_; }
  /// Extra names this device answers to, beyond an address literal and .local.
  void add_web_allowed_host(const std::string &host) { web_allowed_hosts_.push_back(host); }
  const std::vector<std::string> &web_allowed_hosts() const { return web_allowed_hosts_; }

  /// Whether another site may embed the page in a frame. Off by default (the
  /// page is sent with SAMEORIGIN): a framed page is still on its own origin,
  /// so a click on the framing site reaches this keyboard with every
  /// same-origin check satisfied.
  void set_web_allow_framing(bool on) { web_allow_framing_ = on; }
  bool web_allow_framing() const { return web_allow_framing_; }
#endif

#ifdef USE_BLE_KB_PEERS
  /// Another keyboard this one's page can drive over Wi-Fi, through `peer:`.
  /// `url` is http://host[:port] with no path; user/pass are its web_server login.
  void add_peer(const std::string &name, const std::string &url, const std::string &user,
                const std::string &pass);
  size_t peer_count() const { return peers_.size(); }
  /// A page is looking at the peers. The cache is only refreshed while one is.
  void note_peer_interest();
  /// The web server just took a request that is not one of the page's steady
  /// polls — a page loading, most likely. Peer reads wait until it has settled.
  void note_web_busy();
  /// The page itself was just served: a load is starting. On top of what
  /// note_web_busy() does, the cached peer state is let go for the duration.
  void note_page_load();
  /// Each peer as /peers reports it. `state` is shared with the cache rather than
  /// copied, and stays valid for as long as the caller holds it even if the
  /// cache moves on meanwhile.
  struct PeerSnapshot {
    const char *name;
    bool ok;
    int32_t age;  // seconds since its state was read; -1 before the first answer
    std::shared_ptr<const std::string> state;
  };
  void peer_snapshot(std::vector<PeerSnapshot> &out);
  /// Index of the peer called `name`, or -1.
  int peer_index(const std::string &name) const;
  /// One of the keyboard or mouse cards' requests, passed on to the same
  /// endpoint on a peer, on the action task in queue order. False when the
  /// queue was full.
  bool peer_forward(int index, const std::string &ep,
                    const std::vector<std::pair<std::string, std::string>> &params);
  /// Mouse movement and scrolling for a peer. Summed here and sent as one
  /// request whenever the last one has gone, so a drag never builds a backlog.
  void peer_add_motion(int index, int dx, int dy, int scroll);
  /// A peer's GET reply at `path`, for the page, fetched on the action task and
  /// never waited for here: 1 with `out` once it has arrived, 0 while it is
  /// being read (ask again), -1 when it could not be. `fresh` reads it again
  /// rather than giving a copy read moments ago.
  int peer_read(int index, const std::string &path, bool fresh, std::shared_ptr<const std::string> &out);
#endif

  void set_paired_binary_sensor(binary_sensor::BinarySensor *sensor) {
    paired_binary_sensor_ = sensor;
    if (paired_binary_sensor_ != nullptr) {
      paired_binary_sensor_->publish_state(is_paired_);
    }
  }

  /// A paired sensor tied to one slot: ON only while that slot's host holds the
  /// link. Keyed on link_slot_, not active_slot_, so a switch_host doesn't
  /// claim the new slot before the old link has actually dropped.
  void add_slot_paired_binary_sensor(uint8_t slot, binary_sensor::BinarySensor *sensor) {
    slot_paired_sensors_.emplace_back(slot, sensor);
    sensor->publish_state(is_paired_ && link_slot_.load() == (int8_t) slot);
  }

  void set_paired(bool paired) {
    is_paired_ = paired;
    // @state is one of the panel values, and nothing else would notice.
    pending_lcd_publish_.store(true);
    if (paired_binary_sensor_ != nullptr) {
      paired_binary_sensor_->publish_state(paired);
    }
    const int8_t link = link_slot_.load();
    for (auto &s : slot_paired_sensors_)
      s.second->publish_state(paired && link == (int8_t) s.first);
  }
  bool is_paired() const { return is_paired_; }

  void queue_paired_state(bool paired) {
    pending_paired_state_.store(paired);
    pending_paired_update_.store(true);
  }

  void set_num_lock_binary_sensor(binary_sensor::BinarySensor *sensor) { num_lock_binary_sensor_ = sensor; }
  void set_caps_lock_binary_sensor(binary_sensor::BinarySensor *sensor) { caps_lock_binary_sensor_ = sensor; }
  void set_scroll_lock_binary_sensor(binary_sensor::BinarySensor *sensor) { scroll_lock_binary_sensor_ = sensor; }
  void queue_led_state(uint8_t led_byte) {
    host_leds_.store(led_byte);
    pending_led_value_.store(led_byte);
    pending_led_update_.store(true);
  }
  /// The connected host's Caps Lock as it last reported it: 1 on, 0 off, -1 not
  /// reported on this connection yet — some hosts never write the LED report.
  int host_caps() const {
    const int v = host_leds_.load();
    return v < 0 ? -1 : (v & 0x02) ? 1 : 0;
  }

  // ── Battery Service ────────────────────────────────────────────────────────
  // The service is always advertised, so an unfed build reports its initial
  // 100% forever. `battery_level:` points it at a sensor; the
  // set_battery_level action and HA service cover values that don't come from
  // one. Levels outside 0..100 are clamped rather than refused.
  void set_battery_level(uint8_t percent);
  uint8_t battery_level() const;
  /// Follow an existing sensor (a battery voltage-to-percent template, an ADC).
  void set_battery_sensor(sensor::Sensor *battery);
  /// Called from the GATTS task when a host subscribes — the send itself has to
  /// happen on the ESPHome loop, like every other queued BLE update here.
  void queue_battery_notify() { pending_battery_notify_.store(true); }

  /// slot is the one the link was made to (slot_called_), -1 for the active one.
  void set_connected(bool connected, uint16_t conn_id, int8_t slot = -1) {
    is_connected_ = connected;
    conn_id_ = conn_id;
    // Which slot this link was made for. Advertising only ever runs for the
    // active slot, but a switch may have come in between.
    link_slot_.store(!connected ? (int8_t) -1 : slot >= 0 ? slot : (int8_t) active_slot_);
#ifdef USE_BLE_KB_HOST_EVENTS
    if (connected) link_seq_.fetch_add(1);
#endif
    link_secure_.store(false);
    tx_room_max_ = 0;   // each link has a room of its own (tx_clear_)
    drop_mouse_motion_();   // motion meant for a link that has gone
    pending_lcd_publish_.store(true);   // @state
    // Lock states belong to the host: unknown until this one reports them, and
    // the LED sensors go dark on a disconnect rather than showing the last
    // host's Caps Lock against the next one.
    host_leds_.store(-1);
    if (!connected) {
      pending_led_value_.store(0);
      pending_led_update_.store(true);
    }
    // Drop held state rather than releasing it: the link is already gone, so no
    // report would reach the host anyway, and a host releases everything itself
    // when a HID device disconnects.
    if (!connected) {
      held_mouse_buttons_ = 0;
      held_modifiers_ = 0;
      memset(held_keys_, 0, sizeof(held_keys_));
      held_consumer_ = 0;
    }
  }
  bool is_connected() const { return is_connected_; }
  /// Whether the radio is out there waiting to be found. Defined in the .cpp,
  /// where the advertising state lives: "Disconnected" cannot tell a keyboard
  /// that is calling from one that has gone quiet, and that is the difference
  /// between waiting and going to look at the host's Bluetooth settings.
  bool is_advertising() const;
  uint16_t conn_id() const { return conn_id_; }
  /// Called from the GAP task once the current link is encrypted.
  void mark_link_secure() { link_secure_.store(true); }

  // Multi-host switching
  /// `from_action` marks a switch made by an action string, whose style change
  /// waits for the whole action to finish — see switch_host() and style_slot() —
  /// and which keeps the link when that host is already the one connected.
  void switch_host(uint8_t slot, bool from_action = false);
  /// The slot a switch is waiting to be made for, or -1: see switch_has_room_().
  int8_t pending_switch() const { return pending_switch_.load(); }
#ifdef USE_BLE_KB_RELEASE_CLASSIC_BT
  /// Bytes of Classic Bluetooth memory given to the heap at start-up; 0 where the
  /// chip has none, -1 if the controller refused (see setup()).
  int32_t classic_bt_freed() const { return classic_bt_freed_; }
#endif
  void forget_host(uint8_t slot);
  uint8_t active_host_slot() const { return active_slot_; }
  /// The slot whose style, hidden, hold and repeat lists the remote is drawn
  /// from. The active one, except while an action that switched host is still
  /// running: a macro that visits another host and comes back must not re-skin
  /// the remote twice on its way through.
  uint8_t style_slot() const {
    const int8_t held = style_hold_.load();
    return held >= 0 ? (uint8_t) held : active_slot_;
  }
  uint8_t host_slots() const { return host_slots_; }

  struct HostSlotConfig {
    bool has_passkey{false};
    uint32_t passkey{0};
    bool secure_connections{false};  // true = secure_connections, false = legacy
    uint16_t appearance{APPEARANCE_KEYBOARD};  // advertised only; GATT stays a keyboard
    uint16_t key_delay_ms{0};                  // 0 = the top-level key_delay_ms
    uint8_t unicode_input{UNICODE_UNSET};      // unset = the top-level unicode_input
    const char *name{nullptr};                 // YAML name:; null = the switch_host button's
  };

  struct HostSlot {
    bool occupied{false};
    esp_bd_addr_t addr{};
    esp_ble_addr_type_t addr_type{BLE_ADDR_TYPE_PUBLIC};
    /// The host's stable identity, remembered the first time it can be resolved.
    /// `addr` is only the address it happened to connect with: a phone rotates
    /// that, and once it has, the bond table no longer holds an entry under the
    /// old value, so it can never be resolved again. Recording it while the host
    /// is connected is the only way the identity survives that rotation.
    /// Display and slot matching use this; advertising still uses `addr`.
    esp_bd_addr_t identity{};
    bool has_identity{false};
    std::string name;  // friendly label
  };
  const HostSlot &get_host_slot(uint8_t slot) const { return hosts_[slot]; }
  const uint8_t *get_slot_addr(uint8_t slot) const { return slot_addrs_[slot]; }
  void assign_host_slot_(uint8_t slot, const esp_bd_addr_t addr, esp_ble_addr_type_t addr_type);
  void clear_moved_host_(uint8_t slot, uint8_t to);
  bool slot_certain_() const;
  uint8_t slot_called_(const esp_bd_addr_t peer) const;
  uint8_t slot_linked_(const esp_bd_addr_t peer) const;
  bool may_pair_(const esp_bd_addr_t peer);
  bool save_host_slots_(bool or_nothing = false);
  bool restore_host_slot(uint8_t slot, const esp_bd_addr_t addr, esp_ble_addr_type_t addr_type);
  void remove_host_bonds_(uint8_t slot, const esp_bd_addr_t addr, bool keep_shared);
  /// True if the BLE stack still holds a bond for this slot's address. A slot can
  /// hold an address with no bond (e.g. after a restore) — it will advertise at a
  /// host that then refuses encryption, so the UI must surface the difference.
  bool host_slot_bonded(uint8_t slot) const;

  /// True if the stack holds a bond for this exact address, matching both the
  /// address a record was filed under and the identity inside its ID key.
  bool peer_is_bonded(const esp_bd_addr_t addr) const;

  /// Record that a bond went away, and why. Called from every site that removes
  /// one, plus the boot census for bonds that vanished on their own. Writes NVS,
  /// so it is for real events only — never per poll.
  void bond_log_record(uint8_t cause, uint8_t reason, uint8_t slot, const esp_bd_addr_t addr);
  /// The recorder as JSON, newest record first. Served by /bondlog.
  std::string bond_log_json() const;

  /// Resolve a peer's stable identity address. Android connects with a resolvable
  /// private address that rotates every ~15 minutes; the identity address it hands
  /// over at bonding does not. Matches `addr` against both the bonded connection
  /// address and the stored identity, so it works whichever one the caller holds.
  /// False when the peer is not bonded or sent no ID key — `out` is left alone.
  bool peer_identity_addr(const esp_bd_addr_t addr, esp_bd_addr_t &out) const;

  /// The peer's Identity Resolving Key, 16 bytes, from the same ID key the identity
  /// address above comes from. It is what lets something else — Home Assistant, a
  /// second ESP32 — recognise this host from the rotating address it advertises,
  /// which is the one thing the identity address cannot do: that address is only
  /// ever sent over an encrypted link at bonding, never broadcast.
  ///
  /// Treat what comes out of here as a secret. It de-anonymises that device's random
  /// address for as long as the bond lives, so it must not go anywhere the identity
  /// address freely goes (the /hosts poll, backups, logs).
  ///
  /// Handed back most-significant byte first, which is not how the stack stores it
  /// — see the definition. That is the order every consumer of an IRK as text
  /// expects, so this is the form to print; the reversed one silently matches
  /// nothing.
  ///
  /// False when the peer is not bonded or sent no ID key — `out` is left alone.
  bool peer_irk(const esp_bd_addr_t addr, uint8_t out[16]) const;

  /// Slot holding this peer, compared by identity so a rotated address still
  /// matches, falling back to the raw address when no identity is available.
  /// -1 when no slot holds it.
  int8_t find_slot_for_peer(const esp_bd_addr_t peer) const;

  /// True when this slot's owner can be told apart from any other device. False
  /// means its stored address rotated beyond what we can resolve, so a returning
  /// owner would be indistinguishable from a stranger — such a slot must not be
  /// defended, or the owner gets locked out of it.
  bool host_slot_identifiable(uint8_t slot) const;

#ifdef USE_BLE_KB_PRESENCE
  /// How many times this slot's host has been heard advertising since boot — the
  /// presence test. The stack matches a phone's rotating address to its bond with
  /// the IRK the phone gave at pairing before the report gets here. A count, so
  /// the page can mark each sighting rather than a flag that stays up.
  uint32_t presence_seen(uint8_t slot) const {
    return slot < MAX_HOST_SLOTS ? presence_seen_[slot].load(std::memory_order_relaxed) : 0;
  }
  /// Presence entities for one slot. The binary sensor is ON while that host has
  /// been heard within `timeout_ms`; the sensor counts its sightings since boot,
  /// the same number the page's dot follows. Both publish from loop().
  void add_presence_binary_sensor(uint8_t slot, binary_sensor::BinarySensor *s, uint32_t timeout_ms);
  void add_presence_count_sensor(uint8_t slot, sensor::Sensor *s);
  /// The signal strength each sighting arrived at, in dBm — one reading per scan.
  void add_presence_rssi_sensor(uint8_t slot, sensor::Sensor *s);
  /// What a heard address may be matched to a host by — the page's IRK and MAC tick
  /// boxes, as a mask of PRESENCE_BY_*. One setting for every host for now; kept in
  /// NVS. IRK alone until changed.
  enum : uint8_t { PRESENCE_BY_IRK = 1, PRESENCE_BY_MAC = 2 };
  uint8_t presence_by() const { return presence_by_.load(); }
  bool set_presence_by(uint8_t by);   // false: storage refused it, and nothing changed
#endif

  void set_host_slot_passkey(uint8_t slot, uint32_t passkey, bool secure_connections) {
    if (slot < MAX_HOST_SLOTS) {
      host_slot_configs_[slot].has_passkey = true;
      host_slot_configs_[slot].passkey = passkey;
      host_slot_configs_[slot].secure_connections = secure_connections;
    }
  }
  bool get_active_slot_passkey(bool &has_passkey, uint32_t &passkey, bool &secure_connections) const;
  const HostSlotConfig &get_host_slot_config(uint8_t slot) const { return host_slot_configs_[slot]; }

  void set_host_slot_layout(uint8_t slot, const std::string &id) {
    if (slot < MAX_HOST_SLOTS) slot_layout_id_[slot] = id;
  }
  const std::string &get_host_slot_layout(uint8_t slot) const { return slot_layout_id_[slot]; }

  void set_host_slot_appearance(uint8_t slot, uint16_t appearance) {
    if (slot < MAX_HOST_SLOTS) host_slot_configs_[slot].appearance = appearance;
  }
  /// Codegen passes a string literal, so the pointer lives as long as the
  /// program; a pointer rather than a std::string keeps the ten slots at 40 bytes
  /// for the builds that name none. Set once at setup, so any task may read it.
  void set_host_slot_name(uint8_t slot, const char *name) {
    if (slot < MAX_HOST_SLOTS) host_slot_configs_[slot].name = (name != nullptr && *name) ? name : nullptr;
  }
  /// The hosts: entry's advertise:, the slot's default until the device is told
  /// otherwise. Codegen runs it before setup() reads NVS.
  void set_host_slot_advertise(uint8_t slot, bool on) {
    if (slot >= MAX_HOST_SLOTS) return;
    const uint16_t bit = (uint16_t) (1u << slot);
    yaml_advertise_ = on ? (uint16_t) (yaml_advertise_ | bit) : (uint16_t) (yaml_advertise_ & ~bit);
  }

  // Custom text entities
#ifdef USE_TEXT
  void add_custom_text(text::Text *t);
#endif

  // Buttons defined by other ESPHome platforms (wake_on_lan, template, …) are
  // listed on the web page alongside this component's own, so the page can
  // reach things BLE can't — e.g. WOL to power a monitor back on.
  void set_expose_buttons(bool v) { expose_buttons_ = v; }
  void add_hidden_button(button::Button *b) { hidden_buttons_.push_back(b); }
  // Called by EspidfBleKeyboardButton::set_parent so the scan can tell this
  // component's own buttons apart without RTTI (ESPHome builds -fno-rtti).
  void add_own_button(button::Button *b) { own_buttons_.push_back(b); }
  // Not const: fills the list on first call. Scanning lazily rather than in
  // setup() avoids depending on cross-component registration order.
  const std::vector<ButtonInfo> &get_external_buttons();

  // Active host sensor
  void set_active_host_sensor(sensor::Sensor *sensor) { active_host_sensor_ = sensor; }

  // Hidden-buttons text sensor — lets the Home Assistant card mirror the web
  // remote's per-host hiding. Optional; without it the card shows everything.
  void set_hidden_sensor(text_sensor::TextSensor *sensor) {
    hidden_sensor_ = sensor;
    publish_hidden_();
  }

  // Which remote style the active host uses, so the Lovelace card can draw the
  // same one the web page does. Same reason as the lists below — the id is
  // already on the /hosts response, but a dashboard on https can't fetch it.
  // Empty state means the host is on the default style.
  void set_remote_style_sensor(text_sensor::TextSensor *sensor) {
    remote_style_sensor_ = sensor;
    publish_remote_style_();
  }

  // ── LCD panels ───────────────────────────────────────────────────────────
  // An ["lcd",…] section in a remote style shows live values. Which entities
  // are worth reading is declared in YAML rather than discovered from the
  // style, because the device never parses a style — it stores the JSON
  // opaquely, on purpose, so a new section kind stays a page change alone.
  // That leaves this list as the only statement of what to format and publish,
  // and it is what bounds both the /status payload and the 255-character state
  // Home Assistant will carry.
  static const uint8_t MAX_SOURCES = 8;
  /// Longest text an `lcd:` action may put on a panel. Generous against a
  /// 16-character line, mean against the 255 a Home Assistant state holds.
  static const uint8_t MAX_LCD_MSG_LEN = 64;
  void add_source_sensor(const std::string &key, sensor::Sensor *s,
                      const std::string &unit, int8_t decimals);
  void add_source_text_sensor(const std::string &key, text_sensor::TextSensor *s);
  /// A boolean source, published as the literal "on"/"off". This is the one the
  /// `if:` action branches on and a button's `lit:` token colours from — point
  /// it at a `homeassistant` platform binary sensor to follow Home Assistant.
  void add_source_binary_sensor(const std::string &key, binary_sensor::BinarySensor *s);
  /// True/false for a boolean source, or no value when it has none yet — which
  /// is what makes `if:` sit still rather than guess before HA has connected.
  bool source_bool(const std::string &key, bool &out) const;
#ifdef USE_TEXT
  void add_source_text(const std::string &key, text::Text *t);
#endif
  /// Every value a panel can name, already formatted — unit, decimals and all —
  /// so neither the web page nor the card has to know what kind of entity is
  /// behind a key. Includes the @-prefixed built-ins even with no sources
  /// declared. Built fresh per call; it is asked for at most every 3 s.
  std::vector<std::pair<std::string, std::string>> lcd_values() const;
  /// The unclamped map as a JSON object, rebuilt on the main loop. /status
  /// serves this rather than building it per request: the web task has 4352
  /// bytes of stack and about 860 spare, and walking every source there meant a
  /// call chain of string-building frames on the thinnest stack in the system.
  void append_lcd_status(std::string &json) const {
    LockGuard guard(shared_lock_);
    json += lcd_status_json_;
  }
  size_t lcd_status_size() const {
    LockGuard guard(shared_lock_);
    return lcd_status_json_.size();
  }
  /// Pending timers for /status, `[["name",seconds,slot],…]`, soonest first.
  void append_timers_json(std::string &out);
  uint8_t timer_count() const { return timer_count_; }
  /// What a stop:all would stop, for /status: chains running, presses queued,
  /// and 1 while text is still being typed.
  uint32_t busy() const;
  /// Optional text sensor carrying the panel values to the Lovelace card, cut
  /// to what a Home Assistant state holds — the same reason the hidden, hold and
  /// repeat lists travel as sensors: a dashboard on https cannot fetch this
  /// device's API at all.
  void set_lcd_sensor(text_sensor::TextSensor *sensor) {
    lcd_sensor_ = sensor;
    publish_lcd_();
  }
  /// What a host slot is called — its YAML name, else its switch_host button's
  /// name, otherwise "Host N", counting from 1 as every other display of it does.
  std::string host_label(uint8_t slot) const;

  // Press-and-hold buttons for the active host, published the same way — the
  // Lovelace remote card reads it to know which of its buttons should hold
  // rather than tap. The card can't read the device's REST API reliably (HA
  // over https blocks the mixed-content fetch), so this is how the Host Actions
  // choice reaches it.
  void set_hold_sensor(text_sensor::TextSensor *sensor) {
    hold_sensor_ = sensor;
    publish_hold_();
  }

  // Same idea for the repeat set, in the NVS format "<delay>,<rate>,name,name".
  // Empty means this host was never configured, so the card keeps its own
  // defaults. Without this the card can only repeat its four hardcoded buttons
  // and silently ignores whatever Host Actions says.
  void set_repeat_sensor(text_sensor::TextSensor *sensor) {
    repeat_sensor_ = sensor;
    publish_repeat_();
  }
#ifdef USE_BLE_KB_KEY_NAMES
  // The drawn host's spare-key names, for the remote card's bare spare keys. The
  // first publish waits for setup(), which reads NVS.
  void set_key_names_sensor(text_sensor::TextSensor *sensor) { key_names_sensor_ = sensor; }
#endif

  // Connected-host address text sensor — lets an automation tell *which* host it
  // is talking to, which the active-host slot number cannot do on its own.
  void set_host_mac_sensor(text_sensor::TextSensor *sensor) {
    host_mac_sensor_ = sensor;
    publish_host_mac_();
  }
  void queue_host_mac_update() { pending_host_mac_update_.store(true); }

  // RSSI sensor
  void set_rssi_sensor(sensor::Sensor *sensor) { rssi_sensor_ = sensor; }
  /// The last reading, for the @rssi panel value. has_rssi_ stays false until
  /// one arrives, so a panel shows dashes rather than a plausible-looking 0.
  bool has_rssi() const { return has_rssi_; }
  int8_t last_rssi() const { return last_rssi_; }
  void set_rssi_update_interval(uint32_t ms) { rssi_update_interval_ms_ = ms; }
  void update_rssi(int8_t rssi);
  void add_rssi_above_callback(std::function<void(int8_t)> cb) { rssi_above_callbacks_.push_back(std::move(cb)); }
  void add_rssi_below_callback(std::function<void(int8_t)> cb) { rssi_below_callbacks_.push_back(std::move(cb)); }
#ifdef USE_BLE_KB_HOST_EVENTS
  // Host events for the YAML triggers and the host select, built only when a
  // config uses one of them. All fire from loop().
  void add_connect_callback(std::function<void(uint8_t, const std::string &)> cb) {
    connect_callbacks_.push_back(std::move(cb));
  }
  void add_disconnect_callback(std::function<void(uint8_t)> cb) { disconnect_callbacks_.push_back(std::move(cb)); }
  void add_host_switch_callback(std::function<void(uint8_t, uint8_t)> cb) {
    host_switch_callbacks_.push_back(std::move(cb));
  }
  void add_pair_refused_callback(std::function<void(const std::string &)> cb) {
    pair_refused_callbacks_.push_back(std::move(cb));
  }
#endif

  /// Turn away a peer that bonded on a slot already taken, or one about to pair
  /// that is paired on another slot (elsewhere), which keeps its bond. Called
  /// from the GAP handler; the disconnect and bond removal happen in loop().
  void queue_host_reject(const esp_bd_addr_t addr, uint8_t slot, bool elsewhere) {
    memcpy(reject_addr_, addr, sizeof(esp_bd_addr_t));
    reject_slot_ = slot;
    reject_elsewhere_ = elsewhere;
    pending_host_reject_.store(true);
  }

  /// Record a bond loss seen from a BLE callback. Same reason as the reject above:
  /// bond_log_record() commits to NVS, which has no business running on
  /// Bluedroid's task, so loop() does the write.
  void queue_bond_log(uint8_t cause, uint8_t reason, uint8_t slot, const esp_bd_addr_t addr) {
    uint8_t n = pending_bond_log_count_.load();
    // These events are rare by definition; a full queue would mean something is
    // wrong that the records already there describe.
    if (n >= PENDING_BOND_LOG) return;
    pending_bond_log_[n].cause = cause;
    pending_bond_log_[n].reason = reason;
    pending_bond_log_[n].slot = slot;
    memcpy(pending_bond_log_[n].addr, addr, sizeof(esp_bd_addr_t));
    pending_bond_log_count_.store((uint8_t) (n + 1));
  }

  // Peer address and RSSI state — public so static GAP/GATTS handlers can access them directly
  esp_bd_addr_t peer_addr_{};
  sensor::Sensor *active_host_sensor_{nullptr};
  text_sensor::TextSensor *hidden_sensor_{nullptr};
  text_sensor::TextSensor *remote_style_sensor_{nullptr};
  text_sensor::TextSensor *hold_sensor_{nullptr};
  text_sensor::TextSensor *repeat_sensor_{nullptr};
  text_sensor::TextSensor *host_mac_sensor_{nullptr};
  sensor::Sensor *rssi_sensor_{nullptr};
  text_sensor::TextSensor *lcd_sensor_{nullptr};
#ifdef USE_BLE_KB_KEY_NAMES
  text_sensor::TextSensor *key_names_sensor_{nullptr};
#endif
  bool rssi_pending_{false};
  std::atomic<bool> pending_rssi_nan_{false};
  std::atomic<bool> pending_rssi_update_{false};
  std::atomic<int8_t> pending_rssi_value_{0};
  int8_t last_rssi_{0};
  bool has_rssi_{false};

 protected:
  /// The ID key a bonded peer distributed, looked up by either the address it
  /// connected with or the identity inside that key — callers hold one or the
  /// other depending on whether the slot has been matched up yet. Backs both
  /// peer_identity_addr() and peer_irk(), which each want a different field of it.
  /// False when the peer is not bonded or distributed no ID key.
  bool peer_id_keys_(const esp_bd_addr_t addr, esp_ble_pid_keys_t &out) const;

#if defined(USE_API) && defined(USE_API_CUSTOM_SERVICES)
  // Auto-registered HA services (api_services: true). Names and arg names must
  // stay in sync with the HA cards (docs/*-card.js) and the README yaml snippets.
  // register_service() static-asserts without USE_API_CUSTOM_SERVICES (the python
  // side force-enables `api: custom_services: true` whenever api_services is on).
  void register_api_services_();
  // int32_t (not int) — the api component only specializes service args for
  // int32_t, and on xtensa int32_t is a distinct type from int (link error).
  // Queued, not run here. These arrive on the API task, and an action string
  // is allowed to take seconds: `delay:` blocks with vTaskDelay, and a chain of
  // them blocked the loop long enough for the task watchdog to reboot the
  // device — an HA card press of a power button that fires Wake-on-LAN ten
  // times is about ten seconds of it. The action task exists for exactly this.
  void on_api_run_action_(std::string action) { queue_action(action); }
  void on_api_run_macro_(int32_t index) { queue_macro_index_(index); }
  void on_api_run_macro_name_(std::string name) { queue_action("macro:" + name); }
  void on_api_send_string_(std::string keys) { send_string(keys); }
  void on_api_send_key_(int32_t modifier, int32_t keycode) {
    if (!screen_keys_take_key((uint8_t) modifier, (uint8_t) keycode))
      send_key_combo((uint8_t) modifier, (uint8_t) keycode);
  }
  void on_api_send_consumer_(int32_t code) { send_consumer((uint16_t) code); }
  void on_api_mouse_move_(int32_t x, int32_t y) { send_mouse_move((int8_t) x, (int8_t) y); }
  void on_api_mouse_scroll_(int32_t amount) { send_mouse_scroll((int8_t) amount); }
  void on_api_mouse_click_(int32_t btn) { send_mouse_click((uint8_t) btn); }
  void on_api_mouse_hold_(int32_t btn) { send_mouse_click_start((uint8_t) btn); }
  void on_api_mouse_release_() { send_mouse_click_release(); }
  void on_api_mouse_abs_(float x, float y) {  // percent of the mapped space (0..100)
    x = x < 0 ? 0 : (x > 100 ? 100 : x);
    y = y < 0 ? 0 : (y > 100 ? 100 : y);
    send_mouse_move_abs((uint16_t)(x / 100.0f * 32767.0f), (uint16_t)(y / 100.0f * 32767.0f));
  }
  void on_api_set_battery_level_(int32_t percent) {
    set_battery_level((uint8_t) (percent < 0 ? 0 : (percent > 100 ? 100 : percent)));
  }
  void on_api_switch_host_(int32_t slot) { switch_host((uint8_t) slot); }
  void on_api_forget_host_(int32_t slot) { forget_host((uint8_t) slot); }
#endif
  bool api_services_enabled_{false};
  bool ha_action_enabled_{false};
  bool is_connected_{false};
  uint16_t conn_id_{0};
  bool is_paired_{false};
  std::atomic<bool> pending_paired_update_{false};
  std::atomic<bool> pending_paired_state_{false};
  // Host address publish + intruder rejection, both deferred out of the GAP
  // handler into loop() like every other state change here.
  std::atomic<bool> pending_host_mac_update_{false};
  std::atomic<bool> pending_host_reject_{false};
  esp_bd_addr_t reject_addr_{};
  uint8_t reject_slot_{0};
  bool reject_elsewhere_{false};
  void publish_host_mac_();
  void remember_host_identity_();
  void reject_host_();
#ifdef USE_BLE_KB_HOST_EVENTS
  /// The connected host as the host_mac sensor shows it: its identity address,
  /// else the address it connected with.
  void format_host_mac_(char out[18]) const;
  void announce_connect_(uint8_t slot);
  void host_events_loop_(bool switched);

  // YAML host triggers. announced_slot_ is the slot whose on_connect fired, until
  // its link goes, and announced_seq_ that link's number (link_seq_ counts every
  // connect), so a link is announced once and a quick reconnect is still seen
  // to have left; reported_slot_ is the active slot on_host_switch last announced.
  std::vector<std::function<void(uint8_t, const std::string &)>> connect_callbacks_;
  std::vector<std::function<void(uint8_t)>> disconnect_callbacks_;
  std::vector<std::function<void(uint8_t, uint8_t)>> host_switch_callbacks_;
  std::vector<std::function<void(const std::string &)>> pair_refused_callbacks_;
  std::atomic<uint32_t> link_seq_{0};
  uint32_t announced_seq_{0};
  int8_t announced_slot_{-1};
  uint8_t reported_slot_{0};
#endif
  binary_sensor::BinarySensor *paired_binary_sensor_{nullptr};
  std::vector<std::pair<uint8_t, binary_sensor::BinarySensor *>> slot_paired_sensors_;
  std::atomic<bool> pending_led_update_{false};
  std::atomic<uint8_t> pending_led_value_{0};
  std::atomic<int16_t> host_leds_{-1};  // written on the Bluetooth task, so a waiter sees it at once
  std::atomic<bool> pending_battery_notify_{false};
  binary_sensor::BinarySensor *num_lock_binary_sensor_{nullptr};
  binary_sensor::BinarySensor *caps_lock_binary_sensor_{nullptr};
  binary_sensor::BinarySensor *scroll_lock_binary_sensor_{nullptr};
  uint32_t passkey_{0};
  bool has_passkey_{false};
  bool passkey_secure_connections_{false};
  std::string device_name_{"ESP32 BLE KB"};
  uint32_t key_delay_ms_{80};
  uint8_t unicode_input_{UNICODE_FOLD};
  TypingCfg typing_[MAX_HOST_SLOTS]{};  // Host Actions' own, per slot (NVS "typ<slot>")
  // The active host's typing, resolved from the levels above. Atomic: the loop
  // types with them while a switch or a Host Actions save sets them from another
  // task.
  std::atomic<uint32_t> cur_key_delay_{80};
  std::atomic<uint8_t> cur_unicode_{UNICODE_FOLD};
  void load_typing_();
  void apply_typing_(uint8_t slot);

  bool web_control_enabled_{false};
  float mouse_sensitivity_{1.0f};
  float mouse_accel_{0.15f};
  float mouse_max_speed_{4.0f};
  float scroll_sensitivity_{2.0f};

  // Absolute-pointer geometry + position tracking
  uint32_t screen_w_{1920}, screen_h_{1080};   // pixel space mapped to 0..32767
  std::vector<MonitorRect> monitors_;          // optional per-monitor regions
#ifdef USE_BLE_KB_HOST_MONITORS
  std::vector<HostScreen> host_screens_;       // the hosts with a desktop of their own
  HostScreen &host_screen_for_(uint8_t slot) {
    for (auto &s : host_screens_) if (s.slot == slot) return s;
    host_screens_.push_back(HostScreen{slot, 0, 0, {}});
    return host_screens_.back();
  }
  bool host_screen_move_(const std::string &action);
#endif
  float goto_scale_x_{1.0f}, goto_scale_y_{1.0f};  // mouse_goto per-axis calibration
  float yaml_goto_scale_x_{1.0f}, yaml_goto_scale_y_{1.0f};  // YAML defaults (for Reset)
  int32_t last_goto_x_{0}, last_goto_y_{0};        // last mouse_goto target (Windows coords)
  uint16_t cur_abs_x_{16384}, cur_abs_y_{16384};  // last position WE set (center default)
  uint16_t saved_abs_x_{0}, saved_abs_y_{0};
  bool has_saved_abs_{false};
  // The texts and lists one task may be changing while another reads them. The
  // lists the page saves are changed on the web server's task alone: macros_,
  // nvs_overrides_, hidden_, hold_, repeat_, remote_style_, on_connect_ and the IR
  // codes' names. So a change is made under this lock, and so is every read on
  // another task; the web server's own reads need none. What a running chain or
  // the loop leaves behind is always touched under it: last_action_, station_,
  // lcd_msg_, lcd_status_json_, alternate_index_, once_ran_, custom_texts_.
  // It can never be waited on for ever, because it is held only to copy a text out
  // or put one in: nothing under it logs, waits, sends, writes to flash, runs an
  // action or takes a lock, this one included. local/shared-text-check.py goes
  // through every use.
  mutable Mutex shared_lock_;
  std::vector<ButtonInfo> buttons_;
  std::vector<ButtonInfo> macros_;   // user-editable, NVS-persisted
  std::atomic<uint32_t> edits_{0};   // see edits()
  uint8_t macro_at_[MAX_MACROS]{};   // the place in storage of each
  void load_macros_();
  esp_err_t close_macro_places_(uint32_t handle);

  // Per-host action overrides. NVS wins over YAML; empty = no override.
  std::vector<ButtonInfo> yaml_overrides_[MAX_HOST_SLOTS];
  std::vector<ButtonInfo> nvs_overrides_[MAX_HOST_SLOTS];
  // Depth guard: overrides only apply at depth 0, so an override body naming
  // itself runs the built-in action instead of recursing forever. This and the
  // other chain counters are thread_local, one set per task: a Host Action
  // waiting in a delay: on one task must not switch Host Actions off on another,
  // use up its depth caps or lend it its page slot.
  static inline thread_local uint8_t override_depth_{0};
  // The spares are the exception: with no built-in action to run, one named in a
  // Host Action runs its own (key_here_), up to this many inside each other, and
  // never one that is running already.
  static const uint8_t MAX_KEY_DEPTH = 4;
  // A Host Action that is running, and the one it was named in. Per task.
  struct KeyRun {
    const std::string *name{nullptr};
    int8_t slot{-1};    // whose Host Action it is
    bool page{false};   // from the page of host_action:<slot>:, whose spares come first in it
    const KeyRun *up{nullptr};
  };
  static inline thread_local const KeyRun *key_run_{nullptr};
  /// Table-driven remote button actions (D-pad, Power, Channel, colour, apps).
  /// Returns false if the name isn't one of them, so the caller falls through.
  bool execute_remote_action_(const std::string &action);
  /// Behind switch_host:next|prev|back and the next_host / prev_host /
  /// last_host remote keys.
  void cycle_host_(int delta);
  void return_to_last_host_();

  /// Backs the `press_button:<object_id>` action — presses another ESPHome
  /// button. Honours hide_buttons and refuses to nest.
  void press_external_button_(const std::string &object_id);

  /// Backs the `macro:<name>` action — runs a stored macro by name, so an
  /// override references it rather than copying its text. Depth-capped.
  /// False if the name doesn't resolve or the depth cap stopped it.
  bool run_macro_by_name_(const std::string &name);
  /// A copy of a macro's action. False when there is none of that name.
  bool find_macro_(const std::string &name, std::string &out) const;

  /// Backs the `ha_action:<domain>.<service>;k=v;…` action — fires a Home
  /// Assistant action over the native API. Declared unconditionally; the
  /// implementation degrades to a warning without api support.
  void do_ha_action_(const std::string &payload);

  /// A copy of a slot's Host Action for a key. False when it has none.
  bool find_override_(uint8_t slot, const std::string &name, std::string &out) const;
  /// The Host Action a key takes when it is pressed: the active host's, or its own
  /// page's first in a timer set there (timer_page_ctx_). The slot it is from, -1
  /// for none.
  int8_t key_override_(const std::string &name, std::string &out) const;
  /// The one a spare named in a Host Action takes: from the page that Host Action
  /// is on (-1: none), else as when it is pressed.
  int8_t spare_override_(int8_t page, const std::string &name, std::string &out) const;
  /// The one `name` takes at this point of a chain, of `slot` or (-1) as a press
  /// of it: any key's outside a Host Action, only a spare's inside one. False for
  /// none. Refused, for being one too many or running already, is an empty `body`.
  bool key_here_(int slot, const std::string &name, std::string &body, KeyRun &run) const;
  /// Runs what key_here_ found. Here, so that it is part of each caller: another
  /// frame for every Host Action would come off the chain's stack.
  __attribute__((always_inline)) inline void run_key_(KeyRun &run, const std::string &body) {
    if (body.empty()) return;   // refused, and it said why
    key_run_ = &run;
    override_depth_++;
    execute_action(body);
    override_depth_--;
    key_run_ = run.up;
  }
  /// key_here_ for a hold: a Host Action that is only a spare's name is that spare's.
  bool held_body_(int slot, const std::string &name, std::string &body) const;
  static bool is_spare_key_(const std::string &name);   // spare5, or its long press, spare5@long
  bool run_override_(const std::string &action);      // a key with a Host Action; false when it has none
  void run_host_action_(const std::string &action);   // host_action:<slot>:<name>
  void load_overrides_();
  bool save_overrides_(uint8_t slot);

  // Per-host hidden buttons (NVS key "hid<slot>", comma-separated names).
  std::vector<std::string> hidden_[MAX_HOST_SLOTS];
  void load_hidden_();
  void publish_hidden_();  // push the shown slot's list to the text sensor
  void publish_remote_style_();  // push the shown slot's style id to the text sensor

  // One bit per slot, set = that slot advertises: what it does now. A slot with
  // its bit in broadcast_pick_ follows a choice made on the device (the Host
  // Actions tick, the advertise: verb); the rest follow yaml_advertise_, the
  // hosts: entries' advertise:. Bitmasks in single NVS keys rather than ten
  // keys each: one boolean per slot and one write. See load_broadcast_().
  uint16_t broadcast_mask_{0xFFFF};
  uint16_t yaml_advertise_{0xFFFF};
  uint16_t broadcast_pick_{0};
  void load_broadcast_();
  bool save_broadcast_(uint16_t mask, uint16_t pick);

  // LCD panel sources, and the last payload published for them. Every declared
  // source raises a flag on change rather than publishing from whatever task
  // updated it; loop() coalesces those into at most one publish a second, so a
  // fast sensor cannot flood the API connection.
  struct Source {
    std::string key;
    sensor::Sensor *num{nullptr};
    text_sensor::TextSensor *txt{nullptr};
    binary_sensor::BinarySensor *flag{nullptr};
#ifdef USE_TEXT
    text::Text *fld{nullptr};
#endif
    std::string unit;       // empty = whatever the sensor declares
    int8_t decimals{-1};    // <0 = whatever the sensor declares
    // A binary sensor's last state (-1 before the first) and how many times it
    // has gone from off to on since boot, for once: steps.
    int8_t last{-1};
    uint32_t ons{0};
  };
  std::vector<Source> sources_;
  const Source *flag_source_(const std::string &key) const;   // a binary-sensor source by key
  // What a panel can say about what was just pressed. Held in RAM only: a
  // station key gets pressed many times an hour and none of this is worth a
  // flash write. last_action_ is every outermost press, station_ only the
  // spares — so a volume tap cannot wipe the station you are on — and lcd_msg_
  // is whatever an `lcd:` action put there. The station is kept for each host:
  // it is also how screen_search knows which app's search to open.
  std::string last_action_, lcd_msg_;
  char station_[MAX_HOST_SLOTS][14]{};   // "spare32@long" and its NUL
  void note_press_(const std::string &action);
  void set_lcd_msg_(const std::string &action);

  // The screen keyboard in use: its grid, and where the highlight is taken to
  // be. Made when one is armed and freed when it is let go; skb_slot_ is all
  // that the tasks deciding where text goes have to read.
  ScreenGrid *skb_{nullptr};
  SemaphoreHandle_t skb_mutex_{nullptr};
  std::atomic<int8_t> skb_slot_{-1};   // the host it is armed for; -1 for none
  uint32_t skb_used_ms_{0};
  std::atomic<bool> skb_spelling_{false};   // a spell is pressing keys
  std::atomic<bool> skb_opening_{false};    // an Open search is pressing its way there
  std::atomic<bool> skb_moved_{false};      // the highlight moved by hand since the last spell
  // Text to spell is spelled on the action task: a word is seconds of presses,
  // and no caller's task can wait that long. It waits in skb_text_ (under
  // skb_mutex_) and one "\x1D" job on the action queue spells whatever has
  // gathered there, so a word typed a letter at a time is one job, not ten.
  static const char SPELL_JOB = '\x1D';
  std::string skb_text_;
  std::atomic<bool> skb_job_{false};
  void skb_queue_(const std::string &text);
  void skb_spell_queued_();
  bool skb_live_();                       // armed for the active host, and not gone stale
  void skb_arm_(uint8_t slot, ScreenGrid *grid);   // takes the grid
  void skb_disarm_(const char *why);
  void skb_note_press_(const std::string &pressed);   // a key pressed by hand while armed
  void skb_spell_(const std::string &text);
  void skb_press_(const std::string &action);
  bool skb_backspace_();                  // the grid's own Backspace, if it has one
  void run_screen_keys_(const std::string &arg);     // screen_keys:<name>|off
  void run_screen_search_(const std::string &name, bool open = true);  // screen_search[:<name>]
  int find_screen_keys_(uint8_t slot, const std::string &name, int *spare) const;
  std::string last_lcd_json_;
  // Which keys the sensor string had no room for last time — the ones worth
  // reporting, not @host/@slot/@mac — so the warning is one line per change
  // rather than one per rebuild.
  std::string last_lcd_drop_;
  std::string lcd_status_json_{"{}"};
  std::string lcd_sensor_json_{"{}"};
  UBaseType_t lcd_stack_low_{0};
  void rebuild_lcd_status_();
  uint32_t lcd_last_publish_ms_{0};
  // True at boot so the /status cache is built on the first loop.
  std::atomic<bool> pending_lcd_publish_{true};
  void publish_lcd_();

  // The two branch-running verbs, kept out of execute_action's own frame. That
  // function recurses, and a frame reserves every branch's locals whether or not
  // it takes them — which is what ran the 4352-byte web task down to 484 bytes.
  void run_alternate_(const std::string &body);
  void run_if_(const std::string &action);
  void run_once_(const std::string &step);   // once:<time>:[<source>:]<action>
  void run_steps_(const std::string &action);
  /// "<key>=<number>": `key`'s Host Action on `slot` (-1: the one a press of it
  /// takes, key_override_), with each {value} in it replaced by the number. False
  /// when `action` is not of that form; true once handled, dropped included — the
  /// typed-text fallback must never see one.
  bool run_valued_(int slot, const std::string &action);
  // Timers — after:[<name>:]<time>:<action>. RAM only: a restart forgets them, as
  // a TV forgets its sleep timer. An after: runs on whichever task its action came
  // in on and loop() takes the due ones out, so the table has a lock — never held
  // across queue_action(), which can run an action inline and land back here.
  struct Timer {
    char name[16];  // empty for an unnamed one
    uint32_t due_ms;
    int8_t slot;    // the host it was set on; -1 for none, a to: run's
    std::string action;
    bool again{false};  // set by again: — a macro's repeat, which stop: ends
  };
  static const uint8_t MAX_TIMERS = 8;
  Timer timers_[MAX_TIMERS]{};
  uint8_t timer_count_{0};
  SemaphoreHandle_t timer_mutex_{nullptr};
  std::atomic<bool> timers_changed_{false};
  std::string timer_lcd_;      // @timer as the panel last had it; loop()'s alone
  uint32_t timer_lcd_ms_{0};   // when loop() last worked it out
  // Fired timers ride the action queue as "\x1E<slot>:<action>" — a control
  // character no action string starts with, as PEER_JOB is.
  static const char TIMER_JOB = '\x1E';
  // A press whose first step was a stop already run when it was queued
  // (queue_action): the chain skips that one stop: step (StopTask::skip).
  static const char STOP_DONE_JOB = '\x1C';
  // The host whose Host Action is running under host_action:N: — the page a key
  // was pressed on, when that is not the active host. -1 otherwise. Per task.
  static inline thread_local int8_t page_slot_ctx_{-1};
  // The host its steps left to visit another one, as timer_left_ctx_ is for a timer.
  static inline thread_local int8_t page_left_ctx_{-1};
  // While a timer set on a slot that never advertises runs: that slot, else -1.
  // Each key in it, a macro's too, takes that slot's Host Action first, as on its
  // page. timer_left_ctx_ is the host its own steps left to visit another one, -1
  // while they haven't: on a visit a key is the visited host's, until
  // switch_host:back. Per task, as page_slot_ctx_ is.
  static inline thread_local int8_t timer_page_ctx_{-1};
  static inline thread_local int8_t timer_left_ctx_{-1};
  int8_t timer_page_() const { return timer_left_ctx_ < 0 ? timer_page_ctx_ : (int8_t) -1; }
  /// Whether the slot has a host: over Bluetooth, or the USB port's PC. One that
  /// never advertises is a page and nothing more.
  bool slot_has_host_(int slot) const {
#ifdef USE_BLE_KB_USB
    if (slot == usb_slot_) return true;
#endif
    return slot_broadcasts((uint8_t) slot);
  }
  // What again: runs: the macro the step is in (its name, while it runs), else
  // the press its chain started from. Per task, as page_slot_ctx_ is.
  static inline thread_local const std::string *again_macro_{nullptr};
  static inline thread_local const std::string *again_press_{nullptr};
  void run_again_(const std::string &step);   // again:[<name>:]<time>
  void run_after_(const std::string &action);
  void drop_timer_(uint8_t i);
  void timers_loop_();
  void run_timer_job_(const std::string &job);
  // Stack accounting for a whole action chain — see report_action_stack_().
  void report_action_stack_();
  /// Resolve a macro index to its action string and queue that.
  void queue_macro_index_(int32_t index);

  // The action task and its work queue. Sized from the measurement above:
  // ~240 bytes a frame, seven frames on the deepest real chain, so 6 KB leaves
  // room for roughly twice that depth.
  static const uint32_t ACTION_TASK_STACK = 6144;
  // For switch_host:back and wait:connected. previous_slot_ is the slot active
  // before the last switch; link_slot_ and link_secure_ are written from the
  // Bluetooth task and read by whichever task runs the macro.
  int8_t previous_slot_{-1};
  // Set when an action switches to the slot already active, so its back stays.
  bool back_stays_{false};
  // One switch at a time (switch_has_room_). switch_started_ms_ is when the last
  // switch began (0 for none). A switch asked for before that one has finished,
  // or while free memory is short, is left in pending_switch_ for loop() to make
  // once there is room; -1 for none, and a later ask replaces it.
  // pending_switch_ms_ is when the wait began. switch_now_ is set on the loop task
  // while it makes that switch, so the switch is not held a second time.
  std::atomic<int8_t> pending_switch_{-1};
  std::atomic<uint32_t> pending_switch_ms_{0};
  std::atomic<uint32_t> switch_started_ms_{0};
#ifdef USE_BLE_KB_RELEASE_CLASSIC_BT
  int32_t classic_bt_freed_{0};
#endif
  bool switch_now_{false};
  bool switch_has_room_(uint8_t slot, bool from_action);
  bool switch_settled_() const;
  bool switch_room_() const;
  std::atomic<int8_t> link_slot_{-1};
  std::atomic<bool> link_secure_{false};
  bool wait_host_ready_(uint32_t timeout_ms);
  void set_caps_lock_(const std::string &how);
  // The slot the remote stays drawn for while an action that switched host is
  // still running; -1 when it simply follows the active slot. Written by the
  // task running the action, read by the web task serving /hosts.
  std::atomic<int8_t> style_hold_{-1};
  void release_style_hold_();
  // Chains running, on any task. The hold above is let go when the last one ends.
  std::atomic<uint8_t> chains_running_{0};
  void publish_remote_lists_();
#ifdef USE_BLE_KB_KEY_NAMES
  void publish_key_names_();
#endif
  // Entity states the web task and the action task want sent. They set a bit and
  // loop() publishes: ESPHome's API is only safe to feed from the main loop, which
  // is also why press_button: and ha_action: defer to it.
  enum : uint8_t {
    PUB_ACTIVE_HOST = 1,
    PUB_HIDDEN = 2,
    PUB_HOLD = 4,
    PUB_REPEAT = 8,
    PUB_STYLE = 16,
    PUB_LISTS = PUB_HIDDEN | PUB_HOLD | PUB_REPEAT | PUB_STYLE,
#ifdef USE_BLE_KB_KEY_NAMES
    PUB_KEY_NAMES = 32,  // also sent with PUB_STYLE, which every change of drawn host brings
#endif
  };
  std::atomic<uint8_t> pending_publish_{0};
  void request_publish_(uint8_t what) { pending_publish_.fetch_or(what); }
  static const uint8_t ACTION_QUEUE_DEPTH = 8;
  QueueHandle_t action_queue_{nullptr};
  TaskHandle_t action_task_{nullptr};
  // The task running setup() and loop() — ESPHome's main loop. A chain there
  // must type its own text and feed the watchdog while it waits.
  TaskHandle_t loop_task_{nullptr};
  /// vTaskDelay, fed to the task watchdog in slices when the main loop is the
  /// one waiting.
  void sleep_ms_(uint32_t ms);
  static void action_task_entry_(void *arg);
  // The stack probe's readings for the chain this task is running.
  static inline thread_local UBaseType_t act_low_{(UBaseType_t) -1};
  static inline thread_local uint8_t act_deepest_{0};

#ifdef USE_BLE_KB_PRESENCE
  // Presence test (presence_scan:). loop() starts and stops the scans and matches
  // what they heard; everything but the atomics is the loop's alone.
  void presence_loop_();
  void presence_refresh_();
  void presence_heard_(const uint8_t *bda, int8_t rssi, uint32_t now);
  struct PresenceBinary {
    uint8_t slot;
    binary_sensor::BinarySensor *sensor;
    uint32_t timeout_ms;
  };
  std::vector<PresenceBinary> presence_binaries_;
  std::vector<std::pair<uint8_t, sensor::Sensor *>> presence_counts_;
  std::vector<std::pair<uint8_t, sensor::Sensor *>> presence_rssis_;
  std::atomic<uint8_t> presence_by_{PRESENCE_BY_IRK};  // set from the web task
  uint8_t presence_by_logged_{0xFF};                    // the setting the listening line last described
  void load_presence_by_();
  std::atomic<uint32_t> presence_seen_[MAX_HOST_SLOTS]{};
  uint32_t presence_last_ms_[MAX_HOST_SLOTS]{};  // last heard; 0 = not yet this boot
  uint16_t presence_gone_logged_{0};             // slots logged as gone since last heard
  // The address each slot's bond is filed under: what a scan reports for a host
  // whose private address the stack resolved. Re-read before every scan.
  esp_bd_addr_t presence_bond_addr_[MAX_HOST_SLOTS]{};
  uint16_t presence_bond_mask_{0};
  uint16_t presence_irk_mask_{0};  // slots whose bond holds an IRK
  bool presence_listed_{false};
  uint32_t presence_pause_ms_{0};  // before the next scan, counted from the last stop
#endif

  // Per-host hold-to-repeat (NVS key "rpt<slot>", "<delay>,<rate>,name,name").
  RepeatCfg repeat_[MAX_HOST_SLOTS];
  void load_repeat_();
  void publish_repeat_();  // push the active slot's config to the text sensor

  // Per-host press-and-hold (NVS key "hld<slot>", comma-separated names).
  std::vector<std::string> hold_[MAX_HOST_SLOTS];
  void load_hold_();
  void publish_hold_();  // push the active slot's list to the text sensor

  // Per-host remote style id (NVS key "rst<slot>"); empty = the default style.
  std::string remote_style_[MAX_HOST_SLOTS];
  void load_remote_style_();

  // Per-host on-connect action (NVS key "onc<slot>"). loop() watches the link
  // become ready: ready_since_ms_ is when it did (0 while it isn't), and
  // on_connect_ran_ms_ when each slot last ran its action, to space runs out.
  std::string on_connect_[MAX_HOST_SLOTS];
  void load_on_connect_();
  bool host_ready_() const;
  void check_on_connect_();
  uint32_t ready_since_ms_{0};
  bool on_connect_checked_{false};
  uint32_t on_connect_ran_ms_[MAX_HOST_SLOTS]{};

  // Custom remote styles: their sizes only, the bodies staying in NVS (blobs
  // "cst<index>", or strings "ctpl<index>" as older firmware saved them) — and
  // the buffer a chunked upload fills before commit_template() writes it there.
  uint16_t custom_template_sizes_[MAX_CUSTOM_TEMPLATES]{};
  std::string tpl_staging_;
  uint16_t tpl_next_seq_{0};
  // What tpl_staging_ holds. Styles and icons share the buffer, and an upload of
  // one kind must never be committed as the other — a style import cut short by
  // an icon import would otherwise save a logo into a style slot.
  enum : uint8_t { STAGED_NONE, STAGED_STYLE, STAGED_ICON };
  uint8_t staging_kind_{STAGED_NONE};
  bool stage_chunk_(uint16_t seq, const std::string &data, uint16_t cap, uint8_t kind);
  void clear_staging_();
  void load_templates_();

  // Imported icons (NVS keys "icn<index>" for the body, "icnm<index>" for the
  // name). Names and sizes only — see MAX_ICONS for why the bodies stay in flash.
  std::string icon_names_[MAX_ICONS];
  uint16_t icon_sizes_[MAX_ICONS]{};
  void load_icon_names_();
  int find_icon_(const std::string &name) const;
#ifdef USE_BLE_KB_IR
  // IR codes (NVS "irc<index>" for the body, "irn<index>" for the name), and the
  // listener the receiver calls on the loop for every frame it hears.
  static const uint8_t STAGED_IR = STAGED_ICON + 1;
  class IrListener : public remote_base::RemoteReceiverListener {
   public:
    explicit IrListener(EspidfBleKeyboard *kb) : kb_(kb) {}
    bool on_receive(remote_base::RemoteReceiveData data) override { return kb_->ir_on_receive_(data); }

   protected:
    EspidfBleKeyboard *kb_;
  };
  IrListener ir_listener_{this};
  remote_base::RemoteTransmitterBase *ir_tx_{nullptr};
  remote_base::RemoteReceiverBase *ir_rx_{nullptr};
  uint32_t ir_carrier_hz_{38000};
  char ir_names_[MAX_IR_CODES][16]{};
  uint16_t ir_sizes_[MAX_IR_CODES]{};
  // Learning, armed from the web task and finished on the loop.
  enum : uint8_t { IR_IDLE, IR_WAITING, IR_DONE, IR_TIMEOUT, IR_FULL, IR_FAILED };
  std::atomic<uint8_t> ir_learn_state_{IR_IDLE};
  char ir_learn_name_[16]{};
  std::atomic<uint32_t> ir_learn_until_ms_{0};
  void load_ir_names_();
  void ir_loop_();
  int find_ir_code_(const std::string &name) const;
  IrSave save_ir_code_(const std::string &name, const std::string &body);
  void send_ir_now_(const std::string &name, uint32_t times, uint32_t gap_ms);
#endif
  /// The `ir:` action, "<name>[:<times>[:<gap ms>]]" (ir_codes.cpp). In a build
  /// without IR it only says so, so the step is never typed to the host.
  void run_ir_(const std::string &rest);
  /// `pc_click:<x>:<y>[:look][:<slot>][:<app>]`: a PC Helper clicks at that spot
  /// with window messages (pc_helper.cpp). Without pc_helper: it only says so, as run_ir_ does.
  void run_pc_click_(const std::string &args);
  /// The `wake:` action, "<name>" or "listen[:<seconds>[:<dBm>]]" (wake_packets.cpp).
  /// Without wake_packets: it only says so, as run_ir_ does.
  void run_wake_(const std::string &rest);
  /// The `remote:` action (remote_codes.cpp): a button's bytes, or "learn[:<seconds>]"
  /// (remote_learn.cpp). Without remote_codes: or remote_learn: it only says so, too.
  void run_remote_(const std::string &rest);
#ifdef USE_BLE_KB_REMOTE_CODES
  std::vector<RemoteCodes> remote_codes_;             // set once, before setup()
  std::atomic<uint16_t> remote_codes_known_{0};       // a bit for each slot: its host has read of them, or it was said
  void send_remote_code_(const std::string &code);
  void new_slot_addr_(uint8_t slot);                  // for a slot with these codes, as it is forgotten
  esp_err_t send_remote_report_(const uint8_t *data, uint8_t len);  // in espidf_ble_keyboard.cpp, with the handles
  bool no_abs_mouse_() const;                         // on this host; says so
#endif
#ifdef USE_BLE_KB_REMOTE_IDENTITY
  std::vector<RemoteIdentity> remote_identities_;     // set once, before setup()
#endif
#ifdef USE_BLE_KB_WAKE
  std::vector<WakePacket> wake_packets_;
  std::array<uint8_t, 6> wake_public_{};
  bool wake_public_set_{false};
  // What was asked for, by any task, and what has the radio, which only loop()
  // changes. One word each, so whoever reads it gets the packet and the slot of the
  // same press: WAKE_ON | slot << 8 | packet, or WAKE_ON | WAKE_LISTEN | dBm below
  // zero << 16 | seconds, or for remote:learn WAKE_ON | WAKE_LEARN | seconds. 0 = nothing.
  static constexpr uint32_t WAKE_ON = 1u << 31, WAKE_LISTEN = 1u << 30, WAKE_LEARN = 1u << 29;
  std::atomic<uint32_t> wake_ask_{0};
  std::atomic<uint32_t> wake_now_{0};
  std::atomic<bool> wake_connectable_{false};  // the packet going out invites the TV to connect
  uint32_t wake_until_ms_{0};
  void wake_setup_();  // before Bluetooth starts
  void wake_poll_();   // this and wake_apply_ are in espidf_ble_keyboard.cpp, with the advertising
  void wake_apply_();
  bool wake_host_in_() const;
  bool wake_loop_();   // true while it listens or learns
  void wake_send_(uint8_t index, uint8_t slot);
#ifdef USE_BLE_KB_WAKE_LISTEN
  struct WakeEar;
  std::atomic<WakeEar *> wake_ear_{nullptr};  // there only while it listens
  std::atomic<bool> wake_ear_used_{false};    // by the stack's task, so not to be freed
  bool wake_listen_as_tv_{false};
  void wake_listen_(uint32_t seconds, int8_t weakest);
  void wake_listen_end_();
#endif
#ifdef USE_BLE_KB_REMOTE_LEARN
  struct Learner;
  std::atomic<Learner *> learner_{nullptr};  // there only while it runs
  std::atomic<bool> learner_used_{false};    // by the stack's task, so not to be freed
  std::array<uint8_t, 6> learn_only_{};
  bool learn_only_set_{false};
  esp_bd_addr_t learn_addr_{};  // the remote's
  esp_bd_addr_t learn_link_{};  // and as it is connected: for the stack's task alone
  std::atomic<bool> learn_linked_{false};
  void run_learn_(const std::string &rest);  // "learn[:<seconds>]"
  void learn_begin_(uint32_t seconds);
  bool learn_loop_();  // true while it runs
  void learn_security_(bool learning);  // in espidf_ble_keyboard.cpp, with the pairing's settings
  bool learn_is_remote_(const esp_bd_addr_t addr) const;
#endif
#endif
#ifdef USE_BLE_KB_GOTO_ROUTE
  /// mouse_goto from the primary's top-left over the monitors the YAML lists, where its
  /// usual runs (`mid` pixels down first) would leave them; false when they don't.
  bool goto_by_monitors_(int32_t x, int32_t y, int32_t mid);
#endif
#ifdef USE_BLE_KB_PC_HELPER
  // One helper per host slot, up to four PCs. Written by pc_helper_poll_ under
  // the mutex, read under it from the loop, the action task and the web task.
  struct PcHelper {
    int8_t slot{-1};
    uint32_t heard_ms{0};
    uint32_t ip{0};
    uint16_t port{0};      // its UDP port, network order: where a mark goes
    bool answers{false};   // a pc_helper.bat that reads q= and answers marks
    bool has_cursor{false};
    int32_t cx{0}, cy{0};  // Windows virtual-desktop pixels
    uint32_t cursor_ms{0};
    uint8_t monitors{0};
    PcHelperMonitor mon[PC_HELPER_MAX_MONITORS]{};
    int16_t volume{-1};
    int8_t mute{-1};
    int8_t cpu{-1};        // CPU load and free memory in %, -1 while its $Stats is off
    int8_t mem{-1};
    char app[PC_HELPER_APP_LEN + 1]{};
    bool presses{false};   // its pc_helper.bat has $Clicks on (pr=1)
    uint32_t acked_ms{0};  // when it was last told ok
    // Its answer to the last mark: where the cursor was and how long it had been still.
    uint32_t mark{0};
    uint32_t mark_quiet{0};
    int32_t mark_cx{0}, mark_cy{0};
  };
  static const uint8_t MAX_PC_HELPERS = 4;
  PcHelper pc_helpers_[MAX_PC_HELPERS];
  std::string pc_helper_key_;
  uint16_t pc_helper_port_{6123};
  int pc_helper_fd_{-1};
  SemaphoreHandle_t pc_helper_mutex_{nullptr};
  bool pc_helper_was_fresh_{false};
  uint32_t pc_helper_bad_logged_ms_{0};
  // Each slot's last counter, which the next datagram must beat. Kept apart from
  // the four entries, so a slot whose entry was reused doesn't start again at 0.
  uint64_t pc_helper_last_n_[10]{};
  uint32_t pc_helper_scale_saved_ms_{0};
  PcHelperPace::Short pc_helper_near_[2]{};  // what a goto's shorter runs came to, and on which host
  int8_t pc_helper_near_slot_{-1};
  uint32_t pc_helper_mark_{0};  // the last mark asked for
  int32_t saved_pc_x_{0}, saved_pc_y_{0};  // mouse_abs_save's real cursor
  int8_t saved_pc_slot_{-1};
  // The last pc_click: which press it was, where, and the helper's answer to it.
  uint32_t pc_press_seq_{0};
  uint32_t pc_press_done_{0};
  int8_t pc_press_slot_{-1};
  int32_t pc_press_x_{0}, pc_press_y_{0};
  char pc_press_text_[72]{};
  void pc_helper_setup_();
  void pc_helper_poll_();
  void pc_helper_take_(const char *buf, size_t len, const sockaddr_in &from);
  /// A copy of the slot's helper, when it has been heard within 10 s.
  bool pc_helper_fresh_(uint8_t slot, PcHelper &out) const;
  void pc_helper_lcd_values_(std::vector<std::pair<std::string, std::string>> &out) const;
  bool pc_helper_bool_(const std::string &key, bool &out) const;
  void pc_helper_leg_(int32_t cx, int32_t cy);
  bool pc_helper_run_(const PcHelper &c, int32_t x, int32_t y, const PcHelperPace &pace, bool first, bool direct,
                      int32_t most, PcHelperRun &run);
  void pc_helper_ask_(const PcHelper &c, uint32_t mark);
  bool pc_helper_settled_(uint8_t slot, PcHelper &c, int32_t x, int32_t y, bool &rest);
  /// The cursor to (x, y), run by run; `moved` when it has just been sent somewhere.
  bool pc_helper_move_(int32_t x, int32_t y, bool moved);
  void pc_helper_learn_(const PcHelperPace &pace);
  bool pc_helper_goto_(int32_t x, int32_t y);
  void pc_helper_finish_goto_(int32_t x, int32_t y);
  bool pc_helper_save_cursor_();
  bool pc_helper_restore_cursor_();
#ifdef USE_BLE_KB_PC_SENSORS
  struct PcSensor {
    uint8_t slot;
    bool mem;      // free memory, else the CPU load
    int8_t shown;  // the last reading published, -1 for unknown
    sensor::Sensor *sensor;
  };
  std::vector<PcSensor> pc_sensors_;
  uint32_t pc_sensors_ms_{0};
  void pc_helper_sensors_();
#endif
#endif
#ifdef USE_BLE_KB_USB
  // The USB port (usb_hid.cpp). Which of its interfaces a report goes to.
  enum UsbDev : uint8_t { USB_KEYS = 0, USB_POINTER = 1, USB_EXTRA = 2 };
  // The connection id of a USB link: never one Bluedroid hands out, so a
  // Bluetooth call given it by mistake fails instead of reaching a host.
  static constexpr uint16_t USB_CONN_ID = 0xFFFE;
  // How long a key waits for a sleeping PC to wake before it is dropped.
  static constexpr uint32_t USB_WAKE_WAIT_MS = 5000;
  void usb_setup_();
  void usb_loop_();
  void usb_link_();
  void usb_unlink_(bool gone);
  /// Queue a report for the PC. ESP_OK once queued, or when the port has no such
  /// device (dropped, said once); ESP_FAIL when the queue is full.
  esp_err_t usb_send_(UsbDev dev, uint8_t report_id, const uint8_t *data, uint8_t len);
  /// The queues' room, as tx_room_() gives a Bluetooth link's.
  uint16_t usb_room_() const;
  const char *usb_state_text_() const;
  uint8_t usb_slot_{0xFF};
  int8_t usb_vbus_pin_{-1};
  std::atomic<bool> usb_linked_{false};
  std::atomic<uint8_t> usb_state_{USB_UNPLUGGED};
  uint32_t usb_wake_ms_{0};
  uint8_t usb_missing_logged_{0};
#endif

  // Multi-host state
  uint8_t host_slots_{MAX_HOST_SLOTS};
  uint8_t active_slot_{0};
  HostSlot hosts_[MAX_HOST_SLOTS];
  HostSlotConfig host_slot_configs_[MAX_HOST_SLOTS]{};
  std::string slot_layout_id_[MAX_HOST_SLOTS]{};  // YAML per-slot layout; empty = no override
  esp_bd_addr_t slot_addrs_[MAX_HOST_SLOTS]{};  // per-slot random BLE address
  void load_host_slots_();
  void generate_slot_addrs_();

  // Bond-loss recorder state
  static const uint8_t PENDING_BOND_LOG = 4;
  std::atomic<uint8_t> pending_bond_log_count_{0};
  BondLossRecord pending_bond_log_[PENDING_BOND_LOG]{};
  BondLogBlob bond_log_{};
  /// Load the recorder and count this boot. Must run before the boot census.
  void bond_log_init_();
  void bond_log_save_();
  /// Warn about — and record — any occupied slot the stack has no bond for. Runs
  /// once at boot, and is the only thing that can catch a bond removed by
  /// something outside this component.
  void bond_census_();

#ifdef USE_BLE_KEYBOARD_WEB_CONTROL
  web_server_base::WebServerBase *web_server_base_{nullptr};
  BleKeyboardWebControl *web_control_{nullptr};
  const uint8_t *web_page_{nullptr};
  size_t web_page_size_{0};
  bool web_host_check_{true};
  bool web_allow_framing_{false};
  std::vector<std::string> web_allowed_hosts_;
#endif

#ifdef USE_BLE_KB_PEERS
  // Linked keyboards. Every request to one runs on the action task: presses in
  // the order they were queued, and the /state cache on its quiet ticks. The
  // web task only reads the cache, under peer_mutex_.
  struct Peer {
    std::string name, host, user, pass;
    uint16_t port{80};
    uint32_t ip{0};        // network order; 0 until a .local name has been looked up
    bool by_name{false};   // a .local name, looked up again if its address stops answering
    mdns_search_once_s *lookup{nullptr};  // a lookup still running; the next request takes its answer
    // The login it last asked for, answered up front on every request after.
    enum : uint8_t { AUTH_NONE, AUTH_BASIC, AUTH_DIGEST } auth{AUTH_NONE};
    std::string realm, nonce, opaque;
    bool qop_auth{false};
    uint32_t nc{0};
    // Its last /state reply; null when nobody is looking. Shared so /peers can
    // send it straight from here instead of copying it into a reply.
    std::shared_ptr<const std::string> state;
    uint32_t fetched_ms{0};     // when `state` arrived
    uint32_t next_due_ms{0};    // next /state read
    uint32_t down_until_ms{0};  // after it can't be reached, presses are dropped until this
    bool ok{false};             // whether it is answering; what greys its bar
    uint8_t read_fails{0};      // /state reads failed in a row
    // A read the page asked for through peer_read (one host's Host Actions): its
    // path while it waits, then which path the reply answers, and the reply.
    std::string read_want, read_have;
    std::shared_ptr<const std::string> read_reply;
    uint32_t read_at{0};
    bool read_failed{false};
    bool read_held{false};  // the wait for memory has been logged for this one
  };
  std::vector<Peer> peers_;
  SemaphoreHandle_t peer_mutex_{nullptr};
  // ESPHome frees mDNS as the keyboard restarts, and a lookup still running
  // goes with it. Every call into a lookup is made holding this, and
  // on_shutdown() takes it to close them off before that happens.
  SemaphoreHandle_t peer_mdns_mutex_{nullptr};
  std::atomic<bool> peer_mdns_closed_{false};
  std::atomic<uint32_t> peer_interest_ms_{0};
  std::atomic<uint32_t> web_busy_ms_{0};
  std::atomic<uint32_t> page_load_ms_{0};
  bool peer_cache_live_{false};
  bool peer_starved_{false};  // reads paused for want of memory; logged on each change
  static const uint32_t PEER_QUIET_MS = 1500;          // no reads this soon after a page-load request
  static const size_t PEER_READ_MIN_BLOCK = 8192;      // a read holds a client, a socket and the reply
  static const size_t PEER_READ_MIN_FREE = 16384;
  static const size_t PEER_PRESS_MIN_BLOCK = 4096;
  static const uint32_t PEER_TIMEOUT_MS = 1500;       // a press
  static const uint32_t PEER_READ_TIMEOUT_MS = 3000;  // a /state read, which can wait behind its own page
  static const uint32_t PEER_POLL_MS = 4000;
  static const uint32_t PEER_RETRY_MS = 15000;
  static const uint32_t PEER_INTEREST_MS = 15000;
  static const uint32_t PEER_READ_KEEP_MS = 15000;  // a peer_read reply is given again for this long
  static const uint32_t PEER_SLOW_MS = 700;
  static const uint32_t PEER_YIELD_CHECK_MS = 25;  // how often a read looks for a press to give way to
  static const size_t PEER_MAX_REPLY = 6144;
  static const size_t PEER_MAX_CHAIN = 240;
  // BUSY is its 409: short of memory for the reply just now, not gone. YIELDED
  // is a read that stopped for a queued press before sending anything: no
  // answer either way.
  enum PeerResult : uint8_t { PEER_OK, PEER_BUSY, PEER_NO_REPLY, PEER_UNREACHABLE, PEER_YIELDED };
  PeerResult peer_request_(Peer &p, bool post, const char *path, const std::string &body, std::string *out);
  PeerResult peer_exchange_(Peer &p, bool post, const char *path, const std::string &body, std::string *out,
                            int &status, std::string &challenge);
  PeerResult peer_resolve_(Peer &p, bool yield);
  bool action_waiting_() const { return action_queue_ != nullptr && uxQueueMessagesWaiting(action_queue_) > 0; }
  void peer_auth_append_(Peer &p, const char *method, const char *path, std::string &out);
  bool peer_take_challenge_(Peer &p, const std::string &challenge);
  void run_peer_action_(const std::string &action);
  bool coalesce_peer_presses_(std::string &job);
  void refresh_peers_();
  // Keyboard and mouse requests for a peer ride the action queue as
  // "\x1F<index>\x1F<endpoint>\x1F<payload>" — a control character no action
  // string starts with. The payload is the text for "string", nothing for
  // "motion", and the form-encoded body for the rest.
  static const char PEER_JOB = '\x1F';
  static const size_t MAX_PEERS = 4;          // keep in sync with MAX_PEERS in __init__.py
  static const size_t PEER_MAX_TEXT_BODY = 800;  // typed text or to: steps merged into one request, encoded
  std::atomic<int32_t> peer_dx_[MAX_PEERS]{}, peer_dy_[MAX_PEERS]{}, peer_scroll_[MAX_PEERS]{};
  std::atomic<bool> peer_motion_queued_[MAX_PEERS]{};
  PeerResult peer_post_(Peer &p, const std::string &path, const std::string &body, const char *what);
  void run_peer_forward_(const std::string &job);
  void flush_peer_motion_(int index);
  // A to:<name>:<action> run: the action is worked out here, and each step it
  // would send to a host is gathered, in order, into one chain for that peer's
  // /press — except while the run visits one of this keyboard's own hosts
  // (switch_host:N, until switch_host:back). Only the action task runs one, so
  // only it touches these.
  int8_t out_peer_{-1};      // the peer this run's keys go to; -1 outside a run or on a visit
  int8_t out_away_{-1};      // on a visit: the peer its keys go back to after it
  bool out_sent_{false};     // this run has sent that peer something already
  std::string out_body_;     // the request being gathered, form-encoded
  size_t out_head_{0};       // out_body_'s length before its first step
  size_t out_tail_{0};       // ... and before the delays it ends with
  uint32_t out_tail_ms_{0};  // what those delays add up to
  // The task first: any other task never reads out_peer_ at all.
  bool redirecting_() const { return xTaskGetCurrentTaskHandle() == action_task_ && out_peer_ >= 0; }
  // In a to: run at all: gathering for its peer, or on a visit here.
  bool in_to_run_() const { return xTaskGetCurrentTaskHandle() == action_task_ && (out_peer_ >= 0 || out_away_ >= 0); }
  void run_to_peer_(const std::string &action);
  bool gather_for_peer_(const std::string &step);
  void flush_for_peer_(bool before_local);
#else
  bool redirecting_() const { return false; }
#endif

  // RSSI state (interval/timing/callbacks stay protected — only touched by member functions)
  uint32_t rssi_update_interval_ms_{10000};
  uint32_t rssi_last_poll_ms_{0};
  std::vector<std::function<void(int8_t)>> rssi_above_callbacks_;
  std::vector<std::function<void(int8_t)>> rssi_below_callbacks_;

  // Keyboard layout state
  const KeyboardLayout *active_layout_{nullptr};
  std::string yaml_layout_id_{"us"};
  const KeyboardLayout *slot_layout_pick_[MAX_HOST_SLOTS]{};  // each host's own (NVS "lay<slot>")
  const KeyboardLayout *legacy_layout_{nullptr};  // the keyboard-wide pick older firmware saved
  void load_layout_();
  void apply_layout_(uint8_t slot);
  void update_led_state_(uint8_t led_byte);
  uint8_t caps_corrected_(uint8_t modifier, bool letter) const;
  void send_battery_notify_();
  esp_err_t send_mouse_report_(uint8_t buttons, int8_t x, int8_t y, int8_t wheel);
  // Relative motion and scrolling not yet sent. A move goes straight out while
  // the link keeps up; while it is behind, moves add up here instead of queuing,
  // and whichever call or loop pass finds room sends the sum (flush_mouse_).
  std::atomic<int32_t> pend_dx_{0}, pend_dy_{0}, pend_wheel_{0};
  uint32_t mouse_wait_ms_{0};  // since when motion has waited for room
  /// What motion is waiting, as far as the link has room — all of it if `force`.
  void flush_mouse_(bool force = false);
  bool mouse_room_ok_(uint32_t now);
  void drop_mouse_motion_() { pend_dx_.store(0); pend_dy_.store(0); pend_wheel_.store(0); }
  /// mouse_goto's steps: `ms` as before, then on until the link has room, at most half a second.
  void wait_tx_room_(uint32_t ms);
  /// The stack's room for reports on this link, and the most it has had (tx_room_max_).
  uint16_t tx_room_();
  void send_system_(uint8_t usage);
  void run_dialog_(const char *command);  // Win+R, then the command typed

  // Non-blocking string typing state machine (driven from loop())
  // Keystrokes are pre-resolved (UTF-8 decoded + layout-mapped) at enqueue time,
  // so a mid-type layout switch can't garble already-queued text.
  //
  // A deque, not a vector: it grows in 512-byte blocks and hands each back as it
  // is typed. A vector wanted the whole paste in one block — 20 KB for 5000
  // characters, doubled on the way up — and a refresh-squeezed heap aborted there.
  SemaphoreHandle_t type_mutex_{nullptr};
  std::deque<TypedStroke> type_queue_;
  bool type_key_up_pending_{false};
  uint32_t type_next_ms_{0};
  // Something is waiting to be typed — what a timer's visit waits on.
  std::atomic<bool> type_busy_{false};
  uint8_t type_mod_held_{0};  // what a STROKE_KEEP_MOD key-up left down
  // The link's room for reports, as the stack counts it: the most it has had
  // free on this connection, and since when a key has waited for it (tx_clear_).
  uint16_t tx_room_max_{0};
  uint32_t tx_wait_ms_{0};
  bool tx_wait_logged_{false};
  /// Whether a key can go down now, its key-up free to follow straight after.
  bool tx_clear_(uint32_t now);
  // One more key-up once the text is typed, release_at_ms_ after the last.
  bool release_after_{false};
  uint32_t release_at_ms_{0};
  bool num_tapped_{false};    // STROKE_NUM_ON turned the host's Num Lock on
  uint32_t num_wait_ms_{0};   // since when STROKE_NUM_ON has waited for the host's LEDs
  /// One character onto the queue (under type_mutex_), by whichever route this
  /// host has for it. `num` is set when it queued an Alt code. False if nothing types it.
  bool queue_codepoint_(uint32_t cp, uint8_t method, bool &num);
  /// The layout's own strokes for a character; false when the layout has none.
  bool queue_layout_char_(uint32_t cp, bool caps_aware = true);
  void num_lock_step_(uint32_t now, uint32_t next);
  /// One step of typing when one is due: the next key down, or its key up.
  void type_step_();
  /// Forget whatever is still to be typed, and the memory it held.
  void drop_typing_(const char *why);
  /// Hold a chain's next step until the text an earlier one queued is typed.
  void wait_typed_();

  // Dedup guard — ESPHome API can deliver service calls twice. The text is kept
  // as a hash: a copy of it kept the last paste, up to 5000 characters, in RAM.
  uint32_t last_send_string_ms_{0};
  size_t last_send_string_hash_{0};
  uint32_t last_send_key_ms_{0};
  uint16_t last_send_key_id_{0};  // (modifier << 8) | keycode
  uint32_t last_consumer_ms_{0};
  uint16_t last_consumer_usage_{0};
  uint32_t last_mouse_click_ms_{0};
  uint8_t last_mouse_click_{0};
  uint8_t held_mouse_buttons_{0};

  // Held-key state. Every keyboard report is built from this plus the transient
  // key being tapped (send_kb_report_), so typing or pressing another key while
  // something is held doesn't knock the held key back up.
  uint8_t held_modifiers_{0};
  uint8_t held_keys_[6]{};       // the boot report carries at most 6 keycodes
  uint16_t held_consumer_{0};    // only one: the consumer report has one usage field
  uint32_t hold_start_ms_{0};    // when the first of the current holds went down
  uint32_t max_key_hold_ms_{0};  // 0 = no auto-release
  uint8_t held_key_count_() const {
    uint8_t n = 0;
    for (uint8_t k : held_keys_) if (k != 0) n++;
    return n;
  }
  /// Send an 8-byte keyboard report holding everything in held_* plus one
  /// transient modifier/keycode. (0, 0) is the "key up" of a tap: it drops the
  /// transient key and leaves the held ones down. Returns what the BLE stack
  /// said, so the typing state machine can retry a full queue next loop().
  esp_err_t send_kb_report_(uint8_t extra_mod, uint8_t extra_key);
#ifdef USE_TEXT
  std::vector<std::string> custom_texts_;   // what each custom_text_id entity holds
  void send_custom_text_(const std::string &action);
#endif
  bool expose_buttons_{true};
  bool external_scanned_{false};
  // Which button is mid-press, so a button can't trigger itself. Null when
  // idle. A pointer rather than a flag: chaining one button to a different one
  // is legitimate, only self-reference isn't.
  button::Button *pressing_button_{nullptr};
  std::vector<button::Button *> hidden_buttons_;
  std::vector<button::Button *> own_buttons_;
  std::vector<ButtonInfo> external_buttons_;
  // Per-sequence position for `alternate:` actions, keyed on the action body.
  // RAM only — after a reboot the device can't know what it last toggled, so
  // persisting the guess would add no accuracy.
  static const size_t MAX_ALTERNATE_COUNTERS = 16;
  std::map<std::string, uint8_t> alternate_index_;
  // When each once: step last ran, keyed on the step's own text as alternate:
  // keys its position. RAM only: a restart counts as a run (OnceRec).
  static const size_t MAX_ONCE_GATES = 16;
  std::map<std::string, OnceRec> once_ran_;
  // Nesting depth for `macro:<name>`; macros run inline, so this bounds the
  // stack when macros reference each other. Per task, as override_depth_ is.
  static const uint8_t MAX_MACRO_DEPTH = 4;
  static inline thread_local uint8_t macro_depth_{0};
  // Nesting depth for action strings themselves. repeat:, alternate: and the
  // '|' split all call back into execute_action(), and nothing bounded that:
  // the per-level repeat cap multiplies through nesting rather than limiting
  // it, so a string short enough to fit in one request could recurse far deeper
  // than the web server task's stack — measured at ~860 bytes free — and run
  // off the end of it before typing a single key. Eight is past anything
  // written by hand and well short of what the stack can carry. Per task: each
  // task's stack is its own.
  static const uint8_t MAX_ACTION_DEPTH = 8;
  static inline thread_local uint8_t action_depth_{0};
  // stop:<macro> and stop:all (run_stop_, stop_book.h). The book is shared, under
  // stop_mutex_; stop_gen_ follows its count, so a chain's check is one load.
  StopBook stop_book_;
  SemaphoreHandle_t stop_mutex_{nullptr};
  std::atomic<uint32_t> stop_gen_{0};
  // Per task that runs chains: the running chain's frames — its own, and one for
  // each macro inside it — each with the count it began at; the one being
  // unwound once a stop has reached it; the stop step to skip once, run already
  // when its press was queued; and the count it last looked at. Kept here, one
  // set for the action task, one for the main loop and one for any other (the
  // web task, only when the action task could not start), rather than
  // thread_local: every task's stack carries the thread-locals, and these would
  // take some 60 bytes from each.
  struct StopFrame {
    const std::string *name;   // nullptr: the chain's own frame
    const std::string *press;  // the chain's own frame: what was pressed
    uint32_t gen;
  };
  static const uint8_t MAX_STOP_FRAMES = MAX_MACRO_DEPTH + 2;
  struct StopTask {
    StopFrame frames[MAX_STOP_FRAMES]{};
    uint8_t depth{0};
    int8_t cut{-1};
    bool skip{false};
    uint32_t seen{0};
  };
  StopTask stop_tasks_[3];
  StopTask &stop_task_() {
    const TaskHandle_t t = xTaskGetCurrentTaskHandle();
    return stop_tasks_[t == action_task_ ? 0 : t == loop_task_ ? 1 : 2];
  }
  /// True from when a stop reaches a frame of this task's chain until that frame
  /// has unwound; lets go of held keys and drops untyped text as it does.
  bool stopping_();
  uint8_t stop_push_(const std::string *name, const std::string *press = nullptr);
  void stop_pop_(uint8_t frame);
  void run_stop_(const std::string &step);
  /// The stop: step a press runs first, or "": leading_stop with this keyboard's
  /// macros and Host Actions, a fired timer's action included. `own` is the host
  /// that timer was set on, -1 for none.
  std::string stop_lead_(const std::string &action, int own = -1);
  /// delay:, woken by a stop: on a task notification on the action task, in
  /// slices elsewhere.
  void stop_sleep_(uint32_t ms);
};

class EspidfBleKeyboardButton : public button::Button, public Component {
 public:
  void set_parent(EspidfBleKeyboard *parent) {
    parent_ = parent;
    if (parent_ != nullptr) parent_->add_own_button(this);
  }
  void press_action() override;
  void set_action(const std::string &action) { action_ = action; }
  float get_setup_priority() const override { return -200.0f; }
 protected:
  EspidfBleKeyboard *parent_{nullptr};
  std::string action_;
};

}  // namespace espidf_ble_keyboard
}  // namespace esphome
