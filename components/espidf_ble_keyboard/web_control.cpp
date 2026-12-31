#include "esphome/core/defines.h"
#ifdef USE_BLE_KEYBOARD_WEB_CONTROL

#include "web_control.h"
#include "espidf_ble_keyboard.h"
#include "host_labels.h"
#include "esphome/core/log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_image_format.h"
#include "esp_ota_ops.h"
#include "nvs.h"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <map>
#include <span>

namespace esphome {
namespace espidf_ble_keyboard {

static const char *const TAG = "ble_kb_web";

// The running firmware's size and its partition's, and the flash chip's real size
// and the size the firmware was built for, for /memory; set once by
// read_flash_sizes() at setup.
static uint32_t fw_used = 0, fw_total = 0, flash_chip = 0, flash_set = 0;

// Free heap a page reply must leave behind for the rest of the device. In the
// seconds after a boot, Home Assistant reconnecting, a host connecting and the
// keyboard's own loop all allocate while a reloading page asks for its replies
// one after another; twice the heap ran out there (2026-12-16, 2026-12-17) and
// the device aborted. A reply that would cut into this is answered 409 instead,
// and the page asks again a moment later. Idle, about 18-25 KB of it is free
// (the 8-bit capable heap these checks read; the memory readout's 45-48 KB
// counts some 29 KB of IRAM besides). 16 KB turned away the host list while
// nothing was happening (2026-12-17), so 10.
static const size_t HEAP_RESERVE = 10 * 1024;

// ── Embedded HTML/JS page ───────────────────
// The page itself lives in web_page.html, next to this file. __init__.py reads
// it at codegen, gzips it, and emits the bytes as a progmem array that setup()
// hands to set_web_page() — so the firmware carries only the compressed copy.
// It was 243,148 bytes of flash uncompressed, 15% of the whole image; gzipped it
// is about 73 KB — the exact figure moves a little with the zlib the build host's
// Python carries. Edit the .html, not a string literal in here.


// JSON-escape `n` bytes from `p` (handles \n, \r, \t, \, ") onto the end of
// `out`, so a large value goes straight into the response instead of through a
// temporary — or a slice of one, for a reply sent in pieces.
static void json_escape_append(std::string &out, const char *p, size_t n) {
  for (const char *end = p + n; p < end; p++) {
    const char c = *p;
    switch (c) {
      case '"':  out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        // Everything else below 0x20 needs escaping too: a raw control byte
        // inside a JSON string is invalid, so one stray character in a macro
        // name made the page's JSON.parse throw and the whole buttons list fall
        // back to "Error loading" with nothing to say why.
        //
        // Compared as unsigned deliberately. char is signed here, so every
        // continuation byte of a UTF-8 sequence is negative, and a plain
        // `c < 0x20` would escape those too — mangling every name that isn't
        // pure ASCII. Bytes at 0x80 and above are valid inside a JSON string
        // and pass through untouched.
        if (static_cast<unsigned char>(c) < 0x20) {
          char esc[7];
          snprintf(esc, sizeof(esc), "\\u%04x", static_cast<unsigned char>(c));
          out += esc;
        } else {
          out += c;
        }
        break;
    }
  }
}
static void json_escape_append(std::string &out, const std::string &s) {
  json_escape_append(out, s.data(), s.size());
}

static std::string json_escape(const std::string &s) {
  std::string out;
  out.reserve(s.size() + 4);
  json_escape_append(out, s);
  return out;
}

// The exact length json_escape_append() adds for `s`, so a response can be
// reserved once at its real size rather than at a guess.
static size_t json_escaped_size(const std::string &s) {
  size_t n = 0;
  for (char c : s) {
    switch (c) {
      case '"':
      case '\\':
      case '\n':
      case '\r':
      case '\t':
        n += 2;
        break;
      default:
        n += static_cast<unsigned char>(c) < 0x20 ? 6 : 1;
        break;
    }
  }
  return n;
}

// Clamp to what a HID relative report can carry, instead of letting the cast
// wrap. ?x=200 used to arrive as -56 and move the pointer the opposite way,
// which reads as the device ignoring you rather than as a rejected value. The
// page clamps before sending, so only direct API callers ever saw it.
// A 0-255 query argument, or -1 for missing, empty, non-numeric or out of range.
// Out of line and one argument at a time. Measured with -fstack-usage this did
// not shrink handleRequest'''s frame — GCC already reuses slots across the
// endpoint branches — so it is here for readability and because it is reused,
// not as a stack saving. The frame is 688 bytes either way.
__attribute__((noinline)) static int parse_byte_arg(AsyncWebServerRequest *request, const char *name,
                                                    int missing) {
  if (!request->hasArg(name))
    return missing;
  std::string v = request->arg(name);
  if (v.empty() || v.find_first_not_of("0123456789") != std::string::npos)
    return -1;
  long n = atol(v.c_str());
  return (n >= 0 && n <= 0xFF) ? (int) n : -1;
}

static int8_t clamp_i8(int v) {
  if (v < -128) return -128;
  if (v > 127) return 127;
  return (int8_t) v;
}

// Is this request addressed to *this device*, or to a name the sender chose?
//
// Sec-Fetch-Site below cannot see a DNS rebinding attack. The attacker serves a
// page from their own domain, then re-points that domain at this device's
// address; the browser fetches again, and because the origin string has not
// changed it calls the request same-origin — which, as far as it knows, it is.
// The one thing still carrying the attacker's name is Host, because the browser
// fills it in from the URL it was handed.
//
// So an address literal or an mDNS name means the device was addressed
// directly, and anything else has to be named in the config. `web_host_check:
// false` turns the test off for setups this cannot anticipate — the obvious one
// being a reverse proxy that fronts the device under a real domain name.
static bool host_ok(AsyncWebServerRequest *request, EspidfBleKeyboard *kb) {
  if (!kb->web_host_check())
    return true;
  auto header = request->get_header("Host");
  // No Host at all is HTTP/1.0 or something hand-made, not a browser being
  // steered — the same reasoning that lets a missing Sec-Fetch-Site through.
  if (!header.has_value())
    return true;
  std::string name = header.value();
  for (auto &c : name)
    c = (char) tolower((unsigned char) c);  // host names are case-insensitive
  // Drop the port. An IPv6 literal is bracketed and full of colons, so only a
  // colon after the closing bracket separates a port.
  size_t bracket = name.rfind(']');
  size_t colon = name.rfind(':');
  if (colon != std::string::npos && (bracket == std::string::npos || colon > bracket))
    name.erase(colon);
  if (name.empty())
    return true;
  // A trailing dot is the fully-qualified spelling of the same name. Browsers
  // usually strip it before sending, but not all of them do, and someone who
  // types one should not be turned away.
  if (name.back() == '.')
    name.pop_back();
  if (name.empty())
    return true;
  if (name.front() == '[')
    return true;  // IPv6 literal
  // An IPv4 literal is digits and dots and nothing else, and a host name can
  // never be — so the character set settles it without parsing the address.
  if (name.find_first_not_of("0123456789.") == std::string::npos)
    return true;
  // No dot at all is not a name anyone can own, so it cannot be the one a
  // rebinding attack arrives under — every registered domain has a dot in it.
  // It is also how the device is reached on a network whose DHCP server
  // publishes short host names, which is common enough to be worth allowing.
  if (name.find('.') == std::string::npos)
    return true;
  if (name.size() >= 6 && name.compare(name.size() - 6, 6, ".local") == 0)
    return true;
  for (const auto &allowed : kb->web_allowed_hosts())
    if (name == allowed)
      return true;
  // Worth a line in the log: to the person running a proxy this is a refusal
  // with no visible cause, and the name they need to add is the one here.
  //
  // Once per name, not once per request. A page loaded under a refused name
  // still sends — the mouse pad alone posts on every movement event — so
  // warning each time would bury the one line that explains it under hundreds
  // saying the same thing. Same reasoning as the stack probe below.
  static std::string warned;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
  if (warned != name) {
    warned = name;
    ESP_LOGW(TAG, "Refused request for host '%s'; add it to web_allowed_hosts", name.c_str());
  }
  return false;
}

// Is this request the device's own page, rather than one some other site made
// the browser send?
//
// Every state-changing endpoint here is a *simple* POST — query-string only, no
// body, no custom headers — so a browser sends it cross-origin with no preflight
// to ask permission first. CORS then blocks the attacker from *reading* the
// reply, which is no comfort at all when the request itself is what types on the
// paired host. Any page in any tab could drive this keyboard.
//
// Sec-Fetch-Site is set by the browser itself and cannot be forged by page
// script, which is what makes it worth checking. A request carrying none is not
// a browser being turned against its owner — curl, a script, a Home Assistant
// automation — and all of those could already reach every endpoint here, so they
// keep working exactly as documented.
//
// The other way round the same-origin claim can be false is rebinding, which is
// what host_ok() above covers, and being framed — an iframe's requests really
// are same-origin — which the page response answers with X-Frame-Options.
//
// This is not access control. It closes the "a web page turns your browser
// against you" route and nothing else; `web_server:` auth is still what protects
// the device on a network you do not trust.
static bool same_origin_ok(AsyncWebServerRequest *request, EspidfBleKeyboard *kb) {
  if (!host_ok(request, kb))
    return false;
  auto site = request->get_header("Sec-Fetch-Site");
  return !site.has_value() || site.value() == "same-origin" || site.value() == "none";
}

// ── Stack headroom probe ───────────────────────────────────────────
// Everything in the handler below runs on the web server's task. Action strings
// no longer do: /press hands them to the component's own action task, because a
// chain recursing through if:, alternate:, macro: and '|' measured seven frames
// deep with 52 bytes left of this task's stack — one more and it overflows.
// That task gets ESP-IDF's default httpd stack plus 256 bytes, which is not much
// to spend on a chain like that while boot-time init is also running.
//
// An overflow there does not announce itself: it writes past the end of the
// stack and the eventual panic reports an impossible exccause with no faulting
// address, which is what a crash record from 2026-08-21 looked like. Warning as
// the low-water mark falls turns the next one into a number seen *before* the
// crash rather than a backtrace that can't be read after it.
//
// Measured on the device: ~860 bytes free across the ordinary endpoints, so the
// 768-byte warning is close enough to the real figure to mean something. If you
// need the per-request numbers back while chasing something, log `headroom`
// unconditionally in the destructor below.
//
// FreeRTOS keeps the minimum itself — in bytes on ESP-IDF, unlike stock
// FreeRTOS, which reports words.
//
// Only the warning is left. It used to log a line per request at DEBUG, and a
// new low-water mark at INFO — scaffolding for the stack hunt that answered its
// question, and which ESPHome's default DEBUG level printed for every user: a
// line for every poll of /status and /hosts, several a second with a page open.
// The measurement still runs on every request, so the warning below is as much
// of a tripwire as it ever was.
class StackHeadroomProbe {
 public:
  explicit StackHeadroomProbe(const char *url) : url_(url) {}
  ~StackHeadroomProbe() {
    // Only a new low, not every request that happens to be under the margin.
    // Once the headroom is low it is low on *every* request, so warning each
    // time buries the log in a repeat of the same fact — which is exactly what
    // the per-request DEBUG line used to do, and the reason it was removed.
    // A falling number is the news; the same number again is not.
    static UBaseType_t lowest = static_cast<UBaseType_t>(-1);  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
    UBaseType_t headroom = uxTaskGetStackHighWaterMark(nullptr);
    if (headroom >= lowest)
      return;
    lowest = headroom;
    // Below this, one deeper call chain could run off the end. Nothing else
    // warns before an overflow corrupts memory silently, so it is worth seeing
    // at the default log level rather than only when someone raises it.
    if (headroom < 768) {
      ESP_LOGW(TAG, "Web task stack down to %u B free (%s), heap %u B", (unsigned) headroom, url_,
               (unsigned) heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    }
  }

 protected:
  const char *url_;
};

// ── Read-only state ────────────────────────────────────────────────
// Shared by each one's own endpoint and by /state, which is the five of them
// side by side. Each appends exactly what its endpoint has always returned, so
// the page reads either the same way. Out of line, so their locals are never
// part of handleRequest's frame on the 4352-byte web task.

static size_t status_json_size(EspidfBleKeyboard *kb) {
  size_t n = 512 + kb->lcd_status_size() + 40 * (size_t) kb->timer_count();
#ifdef USE_BLE_KB_PRESENCE
  n += 11 * (size_t) kb->host_slots();
#endif
  return n;
}

__attribute__((noinline)) static void append_status_json(std::string &json, EspidfBleKeyboard *kb) {
  // The panel values are already built, on the main loop. This endpoint used to
  // walk every source and format each one here, which put a chain of
  // string-building frames on the web task — 4352 bytes of stack, ~860 of them
  // spare. One append is all it costs now.
  json += "{\"connected\":";
  json += kb->is_connected() ? "true" : "false";
  json += ",\"paired\":";
  json += kb->is_paired() ? "true" : "false";
  // The host's Caps Lock, for the keyboard's indicator; null until this host
  // has reported it, and some never do.
  json += ",\"caps\":";
  {
    const int caps = kb->host_caps();
    json += caps < 0 ? "null" : caps ? "true" : "false";
  }
  json += ",\"ha_action\":";
  json += kb->ha_action_enabled() ? "true" : "false";
  // Whether the active slot has a radio at all. Without it the badge reads
  // "Disconnected" on a slot that is never meant to connect.
  json += ",\"broadcast\":";
  json += kb->slot_broadcasts(kb->active_host_slot()) ? "true" : "false";
  // And whether that radio is calling. A keyboard waiting to be found and one
  // that has gone quiet both read as "Disconnected" otherwise, which is the
  // difference between waiting and going to the host's Bluetooth settings.
  json += ",\"advertising\":";
  json += kb->is_advertising() ? "true" : "false";
#ifdef USE_BLE_KB_USB
  // The USB port's PC, while it is the active host: what the badge says instead.
  if (kb->active_host_slot() == kb->usb_slot()) {
    static const char *const USB_STATES[] = {"off", "on", "asleep"};
    json += ",\"usb\":\"";
    json += USB_STATES[kb->usb_state() % 3];
    json += "\"";
  }
#endif
  // Escaped like every other endpoint's strings. ESPHome restricts device
  // names, so this is consistency rather than a live bug — but a /status
  // that cannot be parsed takes the whole page down with it.
  json += ",\"device_name\":\"";
  json_escape_append(json, kb->device_name());
  json += "\",\"layout\":\"";
  json_escape_append(json, kb->active_layout_id());
  json += "\",\"layouts\":[";
  for (size_t i = 0; i < layout_count(); i++) {
    const KeyboardLayout *lay = layout_at(i);
    if (lay == nullptr) continue;
    if (i > 0) json += ",";
    json += "{\"id\":\"";
    json_escape_append(json, lay->id);
    json += "\",\"name\":\"";
    json_escape_append(json, lay->display_name);
    json += "\"}";
  }
  json += "]";
#ifdef USE_BLE_KB_PEERS
  // How many linked keyboards there are, so the page only asks /peers on a
  // keyboard that has some.
  json += ",\"peers\":";
  json += std::to_string(kb->peer_count());
#endif
#ifdef USE_BLE_KB_PRESENCE
  // What a heard address may be matched by — the IRK and MAC tick boxes — and how
  // many times each slot's host has been heard. Present only on a build with
  // presence_scan, which is also how the page knows to offer its boxes; the page
  // marks a host whenever its count moves.
  json += ",\"by_irk\":";
  json += (kb->presence_by() & EspidfBleKeyboard::PRESENCE_BY_IRK) ? "true" : "false";
  json += ",\"by_mac\":";
  json += (kb->presence_by() & EspidfBleKeyboard::PRESENCE_BY_MAC) ? "true" : "false";
  json += ",\"seen\":[";
  for (uint8_t i = 0; i < kb->host_slots(); i++) {
    if (i > 0) json += ",";
    json += std::to_string(kb->presence_seen(i));
  }
  json += "]";
#endif
  // Counts saves of Host Actions, on-connect actions and macros, by anyone: a
  // page reads those lists again when it moves (see edits()).
  json += ",\"edits\":";
  json += std::to_string(kb->edits());
  // after: timers still to fire, soonest first: [name, seconds left, host].
  json += ",\"timers\":";
  kb->append_timers_json(json);
  // What a stop:all would stop: the page's Stop chip shows while it isn't 0.
  json += ",\"busy\":";
  json += std::to_string(kb->busy());
  // The screen keyboard typed text is being spelled on, while there is one: the
  // page marks its typing boxes with it. Its name is a-z, 0-9 and _.
  {
    const std::string keys = kb->screen_keys_armed();
    if (!keys.empty()) {
      json += ",\"skb\":\"";
      json += keys;
      json += "\"";
    }
  }
  // Values for any ["lcd",…] panel the current remote style drew. On this
  // endpoint rather than its own: the page already polls it every 3 s, and
  // canHandle() pays a URL buffer and a heap string for every request the
  // web server sees, so a second polled path is the expensive way to do it.
  json += ",\"lcd\":";
  kb->append_lcd_status(json);
  json += "}";
}

// A host's screen keyboards, read from storage for this reply: they are not
// kept in RAM. `station` is the app key last pressed for the host, and `armed`
// the one in use on it, if it is the active host. The status to answer with;
// `body` is the JSON, or what went wrong. Out of line, like the rest here, and
// asking for its own block first, as every multi-KB reply does (heap_short).
__attribute__((noinline)) static int screen_keys_json(EspidfBleKeyboard *kb, int slot, std::string &body) {
  if (slot < 0 || slot >= kb->host_slots()) {
    body = "Invalid slot";
    return 400;
  }
  // Twice what is stored covers the escaping, a line break in the grid above all.
  const size_t est = 160 + 2 * kb->screen_keys_size((uint8_t) slot) + 96 * EspidfBleKeyboard::MAX_SCREEN_KEYS;
  if (heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) < est + 2048 ||
      heap_caps_get_free_size(MALLOC_CAP_8BIT) < est + HEAP_RESERVE) {
    ESP_LOGW(TAG, "Screen keyboards (%u B) deferred: low on memory", (unsigned) est);
    body = "Low on memory, try again shortly";
    return 409;
  }
  body.reserve(est);
  body = "{\"slot\":";
  body += std::to_string(slot);
  body += ",\"max\":";
  body += std::to_string((unsigned) EspidfBleKeyboard::MAX_SCREEN_KEYS);
  body += ",\"station\":\"";
  body += kb->station((uint8_t) slot);
  body += "\",\"armed\":\"";
  if (slot == kb->active_host_slot())
    body += kb->screen_keys_armed();
  body += "\",\"items\":[";
  EspidfBleKeyboard::ScreenKeysCfg k;
  bool first = true;
  for (uint8_t i = 0; i < EspidfBleKeyboard::MAX_SCREEN_KEYS; i++) {
    if (!kb->get_screen_keys((uint8_t) slot, i, k))
      continue;
    body += first ? "{\"name\":\"" : ",{\"name\":\"";
    first = false;
    body += k.name;
    body += "\",\"app\":\"";
    body += k.app;
    body += "\",\"open\":\"";
    json_escape_append(body, k.open);
    body += "\",\"rows\":\"";
    json_escape_append(body, k.rows);
    body += "\",\"start\":\"";
    json_escape_append(body, k.start);
    body += "\",\"gap\":";
    body += std::to_string((unsigned) k.gap);
    body += ",\"wide\":";
    body += std::to_string((unsigned) k.wide);
    body += k.stop ? ",\"stop\":1}" : "}";
  }
  body += "]}";
  return 200;
}

// One of a host's screen keyboards, added or replaced. `was` is its name before
// an edit that renamed it. nullptr when saved, else what is wrong with it.
__attribute__((noinline)) static const char *screen_keys_save(AsyncWebServerRequest *request, EspidfBleKeyboard *kb) {
  auto arg = [request](const char *name) -> std::string {
    return request->hasArg(name) ? std::string(request->arg(name).c_str()) : std::string();
  };
  const int slot = request->hasArg("slot") ? atoi(request->arg("slot").c_str()) : -1;
  if (slot < 0 || slot >= kb->host_slots())
    return "Invalid slot";
  EspidfBleKeyboard::ScreenKeysCfg k;
  k.name = arg("name");
  k.app = arg("app");
  k.open = arg("open");
  k.rows = arg("rows");
  k.start = arg("start");
  const int gap = request->hasArg("gap") ? atoi(request->arg("gap").c_str()) : 250;
  const int wide = request->hasArg("wide") ? atoi(request->arg("wide").c_str()) : 0;
  k.gap = (uint16_t) (gap < 0 || gap > 65535 ? 0 : gap);
  k.wide = (uint8_t) (wide < 0 || wide > 255 ? 255 : wide);
  k.stop = arg("stop") == "1";
  return kb->set_screen_keys((uint8_t) slot, arg("was"), k);
}

static size_t hosts_json_size(EspidfBleKeyboard *kb) {
  size_t n = 64 + 200 * (size_t) kb->host_slots();
  // A YAML name is up to 120 characters: counted, escaped at worst, so a long
  // one can't outgrow the reserve this guards — a failed regrow aborts.
  for (uint8_t i = 0; i < kb->host_slots(); i++) {
    if (const char *name = kb->get_host_slot_config(i).name)
      n += 2 * strlen(name);
  }
  return n;
}

__attribute__((noinline)) static void append_hosts_json(std::string &json, EspidfBleKeyboard *kb) {
  // Build slot-to-name map from registered switch_host buttons
  std::map<uint8_t, std::string> slot_names;
  for (const auto &btn : kb->get_buttons()) {
    if (btn.action.find("switch_host:") == 0) {
      int slot = -1;
      if (sscanf(btn.action.c_str(), "switch_host:%i", &slot) == 1 && slot >= 0) {
        slot_names[(uint8_t) slot] = btn.name;
      }
    }
  }
  json += "{\"active\":";
  json += std::to_string(kb->active_host_slot());
  // Which slot's style the remote is drawn in. The active one, except while
  // an action that switched host is still running — a macro that visits
  // another host and comes back must not re-skin the remote twice on its
  // way through. The host bar still follows "active": that is where keys go.
  json += ",\"style_slot\":";
  json += std::to_string(kb->style_slot());
  json += ",\"slots\":[";
  for (uint8_t i = 0; i < kb->host_slots(); i++) {
    if (i > 0) json += ",";
    const auto &h = kb->get_host_slot(i);
    json += "{\"slot\":";
    json += std::to_string(i);
    json += ",\"occupied\":";
    json += h.occupied ? "true" : "false";
    json += ",\"broadcast\":";
    json += kb->slot_broadcasts(i) ? "true" : "false";
#ifdef USE_BLE_KB_USB
    if (i == kb->usb_slot()) json += ",\"usb\":true";  // the USB port, not a radio
#endif
    if (h.occupied) {
      char addr_str[18];
      format_bd_addr(h.addr, addr_str);
      json += ",\"addr\":\"";
      json += addr_str;
      json += "\"";
      // The stable identity, which the UI shows in preference to `addr` —
      // that is only what the host connected with, and a phone rotates it.
      // Remembered on the slot once seen; the live lookup is the fallback
      // for a host that has not connected since this was added.
      esp_bd_addr_t identity;
      bool have_identity = h.has_identity;
      if (have_identity) {
        memcpy(identity, h.identity, sizeof(esp_bd_addr_t));
      } else {
        have_identity = kb->peer_identity_addr(h.addr, identity);
      }
      if (have_identity) {
        char id_str[18];
        format_bd_addr(identity, id_str);
        json += ",\"identity\":\"";
        json += id_str;
        json += "\"";
      }
      // Whether the stack still holds a key for this host. A slot can be
      // occupied with no bond — the stack drops one after a failed pairing,
      // and the host keeps its own copy, so it has to be paired again from
      // its own side before it will work. Nothing else on the page could
      // tell the difference between that and an ordinary idle host.
      json += ",\"bonded\":";
      json += kb->host_slot_bonded(i) ? "true" : "false";
    }
    // The YAML name first, then the switch_host button's — host_label() keeps
    // the same order for LCD panels.
    const char *yaml_name = kb->get_host_slot_config(i).name;
    auto it = slot_names.find(i);
    if (yaml_name != nullptr || it != slot_names.end()) {
      json += ",\"name\":\"";
      // Both are user-supplied.
      if (yaml_name != nullptr) json_escape_append(json, yaml_name, strlen(yaml_name));
      else json_escape_append(json, it->second);
      json += "\"";
    }
    // Which remote style this host is drawn in. Rides along here rather than
    // on an endpoint of its own so the page's existing 5s poll of this
    // response is what re-skins the remote after a host switch.
    const std::string &style = kb->get_remote_style(i);
    if (!style.empty()) {
      json += ",\"tpl\":\"";
      json += style;  // validated to [a-z0-9_] on the way in
      json += "\"";
    }
    json += "}";
  }
  json += "]}";
}

static void append_name_list(std::string &json, const std::vector<std::string> &names) {
  for (size_t i = 0; i < names.size(); i++) {
    if (i > 0) json += ",";
    json += "\"";
    json_escape_append(json, names[i]);
    json += "\"";
  }
}

__attribute__((noinline)) static void append_hidden_json(std::string &json, EspidfBleKeyboard *kb, uint8_t slot) {
  json += "{\"slot\":";
  json += std::to_string(slot);
  json += ",\"hidden\":[";
  append_name_list(json, kb->get_hidden(slot));
  json += "]}";
}

__attribute__((noinline)) static void append_repeat_json(std::string &json, EspidfBleKeyboard *kb, uint8_t slot) {
  const auto &r = kb->get_repeat(slot);
  // "set" is what tells the page whether to use these values or fall back to
  // its own data-repeat defaults — an empty "buttons" with set:true means
  // the user deliberately turned every repeat off for this host.
  json += "{\"slot\":";
  json += std::to_string(slot);
  json += ",\"set\":";
  json += r.set ? "true" : "false";
  json += ",\"delay\":";
  json += std::to_string(r.delay);
  json += ",\"rate\":";
  json += std::to_string(r.rate);
  json += ",\"buttons\":[";
  append_name_list(json, r.names);
  json += "]}";
}

__attribute__((noinline)) static void append_hold_json(std::string &json, EspidfBleKeyboard *kb, uint8_t slot) {
  const auto &r = kb->get_repeat(slot);
  // The repeat set rides along so the editor can grey out the buttons that
  // are already spoken for without a second round trip.
  json += "{\"slot\":";
  json += std::to_string(slot);
  json += ",\"buttons\":[";
  append_name_list(json, kb->get_hold(slot));
  json += "],\"repeat\":[";
  if (r.set)
    append_name_list(json, r.names);
  // Keys with a long-press action here (a <key>@long Host Action), so the page
  // times a press on them. Rides on /hold because a linked keyboard's /state
  // carries it too, and a keyboard from before this sends none, which is safe.
  json += "],\"long\":[";
  append_name_list(json, kb->long_keys(slot));
  json += "]}";
}

#ifdef USE_BLE_KB_HOST_MONITORS
// /screen for a host whose hosts: entry gives it a desktop of its own: the reply
// the top-level values get, from that host's size and monitors.
__attribute__((noinline)) static std::string host_screen_json(EspidfBleKeyboard *kb,
                                                              const EspidfBleKeyboard::HostScreen &own) {
  char gsx[16], gsy[16];
  snprintf(gsx, sizeof(gsx), "%.4f", kb->mouse_goto_scale_x());
  snprintf(gsy, sizeof(gsy), "%.4f", kb->mouse_goto_scale_y());
  int32_t ox = 0, oy = 0;
  for (const auto &m : own.mons) {
    if (m.primary) {
      ox = m.x;
      oy = m.y;
      break;
    }
  }
  std::string json = "{\"w\":" + std::to_string(own.w) + ",\"h\":" + std::to_string(own.h) +
                     ",\"ox\":" + std::to_string(ox) + ",\"oy\":" + std::to_string(oy) +
                     ",\"gsx\":" + gsx + ",\"gsy\":" + gsy + ",\"mon\":[";
  for (size_t i = 0; i < own.mons.size(); i++) {
    const auto &m = own.mons[i];
    if (i) json += ",";
    json += "{\"x\":" + std::to_string(m.x) + ",\"y\":" + std::to_string(m.y) +
            ",\"w\":" + std::to_string(m.width) + ",\"h\":" + std::to_string(m.height) +
            ",\"p\":" + (m.primary ? "1" : "0") + "}";
  }
  json += "]}";
  return json;
}
#endif
// Each stored macro as [name, hash of its action]: what a linked keyboard's page
// compares with its own macros before copying them here, and checks afterwards
// to see they arrived. The hash rather than the text keeps /state small — it is
// read every few seconds. FNV-1a, 32 bits, over the action's bytes, as eight hex
// digits; the page computes the same.
static uint32_t fnv1a(const std::string &s) {
  uint32_t h = 2166136261u;
  for (unsigned char c : s) {
    h ^= c;
    h *= 16777619u;
  }
  return h;
}
// The macro saves' refusals, the first two worded from the limits themselves.
__attribute__((noinline)) static std::string macro_len_text() {
  return "name max 31, action max " + std::to_string(EspidfBleKeyboard::MAX_MACRO_LEN) + " chars";
}
// Logged as well: a linked keyboard copying a macro here takes a 409 for busy
// and says nothing, so this keyboard's log is where the reason shows.
__attribute__((noinline)) static std::string macro_text_full(EspidfBleKeyboard *kb, const std::string &name) {
  ESP_LOGW(TAG, "Macro %s not saved: macros hold %u of %u chars", name.c_str(), (unsigned) kb->macro_text(),
           (unsigned) EspidfBleKeyboard::MAX_MACRO_TEXT);
  return "Macros together are at their " + std::to_string(EspidfBleKeyboard::MAX_MACRO_TEXT) +
         "-character limit, which keeps them from running the keyboard out of memory. Delete or shorten one first.";
}
// What a save answers when storage refuses it: nothing has changed. The log has why.
__attribute__((noinline)) static std::string storage_refused(const std::string &what) {
  return "The keyboard could not " + what + " — its storage refused the write. If it is full, "
         "deleting a macro, an icon or a custom style makes room.";
}
// By name, as a restore saves them all and stops at this one.
__attribute__((noinline)) static std::string macro_refused(const std::string &name) {
  return storage_refused("store \"" + name + "\"");
}
// The answer to one of a slot's settings, and what is wrong with a BAD one.
__attribute__((noinline)) static std::string slot_save_text(EspidfBleKeyboard::SlotSave done, const char *bad) {
  if (done == EspidfBleKeyboard::SlotSave::OK) return "OK";
  return done == EspidfBleKeyboard::SlotSave::BAD ? bad : storage_refused("store the change");
}
// One slot's names for its Host Actions, {"spare20":"Monitor on"}: the size, for
// the reply's reserve, and the text. Out of line, so the blob read from NVS never
// sits in handleRequest's frame.
__attribute__((noinline)) static size_t host_labels_size(EspidfBleKeyboard *kb, uint8_t slot) {
  return labels_json(kb->override_labels(slot), false).size() + 12;
}
__attribute__((noinline)) static void append_host_labels(std::string &json, EspidfBleKeyboard *kb, uint8_t slot) {
  json += labels_json(kb->override_labels(slot), false);
}
// override_set's optional `label`, the name the Host Action goes by on that host.
// Out of line, for handleRequest's frame. Refused before anything is saved when it
// can't be stored; applied once the Host Action has saved. An empty one takes the
// name away, and none at all leaves it as it is, so a caller that knows nothing of
// names can't wipe one.
__attribute__((noinline)) static bool label_refused(AsyncWebServerRequest *request) {
  if (!request->hasArg("label")) return false;
  const std::string label = request->arg("label").c_str();
  return !label.empty() && !label_ok(label);
}
__attribute__((noinline)) static bool apply_label(AsyncWebServerRequest *request, EspidfBleKeyboard *kb, uint8_t slot,
                                                  const std::string &name) {
  if (!request->hasArg("label")) return true;
  return kb->set_override_label(slot, name, request->arg("label").c_str());
}
// A Host Action deleted takes its name with it.
__attribute__((noinline)) static void drop_label(EspidfBleKeyboard *kb, uint8_t slot, const std::string &name) {
  kb->set_override_label(slot, name, std::string());
}
// Every slot's names for its Host Actions, {"5":{"spare1":"Netflix"}}, read from
// NVS a slot at a time: the size first, for the heap check, then the text. Nothing
// is held between the two, so each pass needs one slot's blob at most.
__attribute__((noinline)) static size_t all_labels_size(EspidfBleKeyboard *kb) {
  size_t n = 2;
  for (uint8_t s = 0; s < kb->host_slots(); s++)
    n += labels_json(kb->override_labels(s), false).size() + 6;  // "<s>":{…},
  return n;
}
__attribute__((noinline)) static void append_all_labels(std::string &json, EspidfBleKeyboard *kb) {
  json += "{";
  bool first = true;
  for (uint8_t s = 0; s < kb->host_slots(); s++) {
    const std::string one = labels_json(kb->override_labels(s), false);
    if (one.size() <= 2) continue;
    json += first ? "\"" : ",\"";
    first = false;
    json += std::to_string(s);
    json += "\":";
    json += one;
  }
  json += "}";
}
static size_t macro_digest_size(EspidfBleKeyboard *kb) {
  size_t n = 2;
  for (const auto &m : kb->get_macros())
    n += json_escaped_size(m.name) + 16;  // ["…","xxxxxxxx"],
  return n;
}
__attribute__((noinline)) static void append_macro_digest(std::string &json, EspidfBleKeyboard *kb) {
  const auto &macros = kb->get_macros();
  char tail[16];
  json += "[";
  for (size_t i = 0; i < macros.size(); i++) {
    json += i > 0 ? ",[\"" : "[\"";
    json_escape_append(json, macros[i].name);
    snprintf(tail, sizeof(tail), "\",\"%08x\"]", (unsigned) fnv1a(macros[i].action));
    json += tail;
  }
  json += "]";
}

// The custom styles, which only NVS holds, as {"index":i,"tpl":"…"} items: each
// read when its turn comes, sent, and dropped before the next is read, and sent
// as the contents of a JSON string a slice at a time — so neither the list nor a
// style's escaped copy ever exists in one piece. Each tpl is the JSON the style
// was stored as, wrapped in a string rather than inlined: the device never
// parsed it, so embedding it raw would let one malformed style break the reply.
// Stored styles hold no control characters (stage_chunk_ refuses them), so only
// " and \ grow when escaped, and a slice at most doubles.
__attribute__((noinline)) static void send_style_items(httpd_req_t *req, EspidfBleKeyboard *kb) {
  static const size_t SLICE = 512;
  std::string body, out;
  out.reserve(2 * SLICE);
  char head[40];
  bool first = true;
  for (uint8_t i = 0; i < EspidfBleKeyboard::MAX_CUSTOM_TEMPLATES; i++) {
    if (!kb->read_custom_template(i, body)) continue;
    snprintf(head, sizeof(head), "%s{\"index\":%u,\"tpl\":\"", first ? "" : ",", (unsigned) i);
    first = false;
    httpd_resp_sendstr_chunk(req, head);
    for (size_t at = 0; at < body.size(); at += SLICE) {
      out.clear();
      json_escape_append(out, body.data() + at, std::min(SLICE, body.size() - at));
      httpd_resp_send_chunk(req, out.data(), (ssize_t) out.size());
    }
    httpd_resp_sendstr_chunk(req, "\"}");
  }
}

// A reply whose `head` runs up to an opening [ of the styles: the head, then the
// style items, then "]}". The head's own block goes back before the first style
// is read. Out of line, like send_peers, so none of this is in handleRequest's
// frame.
__attribute__((noinline)) static void send_with_styles(AsyncWebServerRequest *request, EspidfBleKeyboard *kb,
                                                       std::string &head) {
  // Sets the status, type and ESPHome's default headers; the body follows as
  // chunks on the same request.
  AsyncWebServerResponse *response = request->beginResponse(200, "application/json");
  response->addHeader("Connection", "close");
  httpd_req_t *req = *request;
  httpd_resp_send_chunk(req, head.data(), (ssize_t) head.size());
  head.clear();
  head.shrink_to_fit();
  send_style_items(req, kb);
  httpd_resp_sendstr_chunk(req, "]}");
  httpd_resp_send_chunk(req, nullptr, 0);
}

// The block one style needs while it is sent: its body, read whole, and the
// slice it is escaped into.
static size_t style_send_need(EspidfBleKeyboard *kb) {
  size_t biggest = 0;
  for (uint8_t i = 0; i < EspidfBleKeyboard::MAX_CUSTOM_TEMPLATES; i++)
    biggest = std::max<size_t>(biggest, kb->get_custom_template_size(i));
  return biggest ? biggest + 1024 : 0;
}

#ifdef USE_BLE_KB_PEERS
// {"peers":[{"name","ok","age","state"}]}, sent in pieces so each peer's cached
// state goes out straight from where it is kept. Building the reply as one
// string meant a second ~3 KB copy on every poll, which a page load could not
// spare. Out of line, so its buffer is never part of handleRequest's frame.
__attribute__((noinline)) static void send_peers(AsyncWebServerRequest *request, EspidfBleKeyboard *kb) {
  std::vector<EspidfBleKeyboard::PeerSnapshot> peers;
  kb->peer_snapshot(peers);
  // Sets the status, type and ESPHome's default headers; the body follows as
  // chunks on the same request.
  AsyncWebServerResponse *response = request->beginResponse(200, "application/json");
  response->addHeader("Connection", "close");
  httpd_req_t *req = *request;
  httpd_resp_sendstr_chunk(req, "{\"peers\":[");
  char head[96];
  for (size_t i = 0; i < peers.size(); i++) {
    const auto &p = peers[i];
    // The name is [a-z0-9_], checked by the schema, so it needs no escaping.
    snprintf(head, sizeof(head), "%s{\"name\":\"%s\",\"ok\":%s,\"age\":%ld,\"state\":", i > 0 ? "," : "", p.name,
             p.ok ? "true" : "false", (long) p.age);
    httpd_resp_sendstr_chunk(req, head);
    if (p.state)
      httpd_resp_send_chunk(req, p.state->data(), (ssize_t) p.state->size());
    else
      httpd_resp_sendstr_chunk(req, "null");
    httpd_resp_sendstr_chunk(req, "}");
  }
  httpd_resp_sendstr_chunk(req, "]}");
  httpd_resp_send_chunk(req, nullptr, 0);
}

// A linked keyboard's Host Actions for one of its hosts, which the page compares
// with before copying some there and reads again to see them land. Read on the
// action task and never waited for here: 204 means ask again shortly, 409 that
// the read failed. Only those: ESPHome's server sends 200, 204, 400, 401, 404,
// 409 and 422, and any other status goes out as 500. Out of line, like
// send_peers, so its locals stay out of handleRequest's frame.
__attribute__((noinline)) static void serve_peer_read(AsyncWebServerRequest *request, EspidfBleKeyboard *kb) {
  kb->note_peer_interest();  // what keeps the action task reading peers
  const int index = kb->peer_index(request->arg("peer"));
  const int slot = parse_byte_arg(request, "slot", -1);
  std::shared_ptr<const std::string> reply;
  int code = 400;
  const char *text = "Needs a peer, ep=overrides and a slot";
  if (index >= 0 && request->arg("ep") == "overrides" && slot >= 0 && slot < 10) {
    const int r = kb->peer_read(index, "/api/ble_keyboard/overrides?slot=" + std::to_string(slot),
                                request->hasArg("fresh"), reply);
    code = r > 0 ? 200 : (r == 0 ? 204 : 409);
    text = r == 0 ? "" : "That keyboard did not answer";
  }
  // The reply is sent from where the cache holds it: send() writes it out
  // before returning, and `reply` keeps it alive until then.
  AsyncWebServerResponse *response =
      code == 200 ? request->beginResponse(200, "application/json", reinterpret_cast<const uint8_t *>(reply->data()),
                                           reply->size())
                  : request->beginResponse(code, "text/plain", reinterpret_cast<const uint8_t *>(text), strlen(text));
  response->addHeader("Connection", "close");
  request->send(response);
}

// The keyboard and mouse cards of a tab driving a linked keyboard: each request
// exactly as the page would have made it here, passed on to the same endpoint
// over there — so a typed '|', a held character or a scroll mean what they
// always did. Only the endpoints those cards use, and macro_set and
// override_set, which copy a macro or a Host Action there. Null on success, else
// why not.
__attribute__((noinline)) static const char *forward_to_peer(AsyncWebServerRequest *request, EspidfBleKeyboard *kb) {
  const int index = kb->peer_index(request->arg("peer"));
  if (index < 0)
    return "No such peer";
  const std::string ep = request->arg("ep");
  auto num = [request](const char *k) { return request->hasArg(k) ? atoi(request->arg(k).c_str()) : 0; };
  // Movement and scrolling are summed on this side and sent as they go, not
  // queued a request each — see peer_add_motion().
  if (ep == "mouse_move") {
    kb->peer_add_motion(index, num("x"), num("y"), 0);
    return nullptr;
  }
  if (ep == "mouse_scroll") {
    kb->peer_add_motion(index, 0, 0, num("amount"));
    return nullptr;
  }
  static const struct {
    const char *ep;
    const char *params[4];
  } FORWARDED[] = {
      {"string", {"keys", nullptr, nullptr}},     {"key", {"modifier", "keycode", nullptr}},
      {"hold_key", {"char", "modifier", "keycode"}}, {"release", {nullptr, nullptr, nullptr}},
      {"mouse_click", {"btn", nullptr, nullptr}}, {"mouse_hold", {"btn", nullptr, nullptr}},
      {"mouse_release", {nullptr, nullptr, nullptr}}, {"macro_set", {"name", "action", nullptr}},
      // and the name it goes by there, which older firmware over there ignores
      {"override_set", {"slot", "name", "action", "label"}},
  };
  for (const auto &f : FORWARDED) {
    if (ep != f.ep)
      continue;
    std::vector<std::pair<std::string, std::string>> params;
    for (const char *name : f.params) {
      if (name != nullptr && request->hasArg(name))
        params.emplace_back(name, request->arg(name));
    }
    return kb->peer_forward(index, ep, params) ? nullptr : "Busy";
  }
  return "Not something a linked keyboard is sent";
}
#endif

// ── Internal handler class ─────────────────────────────────────────
// Inherits from the platform-specific AsyncWebHandler via web_server_base

class BleKbWebHandler : public AsyncWebHandler {
 public:
  BleKbWebHandler(EspidfBleKeyboard *kb) : kb_(kb) {}

  // Deliberately not inlined. The buffer below is CONFIG_HTTPD_MAX_URI_LEN+1 —
  // 513 bytes by default — and inlined into handleRequest it would sit in that
  // function's frame for the whole request, on top of whatever the endpoint
  // itself needs, instead of being given back the moment the URL has been
  // copied out. The web task gets 4352 bytes in total (ESP-IDF's 4096 plus the
  // 256 ESPHome adds, neither of which this component can change), so half a
  // kilobyte is a large share of what there is.
  __attribute__((noinline)) static std::string get_url(AsyncWebServerRequest *request) {
    // Sized from the web server's own constant rather than the 513 it happens to
    // equal by default. url_to() takes a fixed-extent span, and those do not
    // convert across a size mismatch, so hardcoding the number turned any config
    // that set CONFIG_HTTPD_MAX_URI_LEN into a compile error *in this file* —
    // which is not one the person who changed the option can edit. Raising that
    // limit is a natural thing to try, too — though the page no longer has a
    // reason to: it sends every parameter in the request body, which has a
    // budget of its own rather than sharing the header buffer.
    //
    // A raw array converts to the span implicitly, which is how web_server_idf.h
    // calls it itself.
    char buf[AsyncWebServerRequest::URL_BUF_SIZE];
    auto ref = request->url_to(buf);
    return std::string(ref.begin(), ref.end());
  }

  bool canHandle(AsyncWebServerRequest *request) const override {
    std::string url = get_url(request);
    return url == "/ble_keyboard" ||
           url.rfind("/api/ble_keyboard/", 0) == 0;
  }

  void handleRequest(AsyncWebServerRequest *request) override {
      std::string url = get_url(request);
      // Declared after url so it is destroyed first, while url is still alive.
      // Its destructor is the measurement, so it covers every return below —
      // including the early one that serves the page.
      StackHeadroomProbe stack_probe(url.c_str());

      // Do NOT add Access-Control-Allow-Origin here. ESPHome's web_server (which
      // web_control requires) already installs one globally via DefaultHeaders,
      // so setting it again emits the header twice — and a browser rejects
      // "*, *" outright, which is worse than having no CORS at all. That broke
      // cross-origin reads of /hosts from the Home Assistant cards.
      // Takes the body by const reference, not as a char*. beginResponse() only
      // offers a std::string overload, so a char* was built into a temporary
      // string first — a second full copy of every response alongside the one
      // the caller already holds, which on the 10-15 KB /backup document was
      // tens of kilobytes on a heap that also carries the BLE stack. Measured
      // on device: free heap dips to ~23 KB, so this is worth the const ref.
      //
      // And no copy at all past that: the std::string overload of beginResponse
      // still copied the body into AsyncWebServerResponseContent, which is
      // where a browser refresh aborted on 2026-09-15 — out of memory while
      // copying a 4 KB /icon body. The pointer-and-size overload (the one the
      // page itself is served with) only holds a pointer, and send() writes it
      // out synchronously, so `content` outlives every use of it.
      //
      // Note the body is sent as sized data rather than up to the first NUL.
      // Only json_escape's unescaped control bytes could put one there, and that
      // body is malformed JSON either way.
      auto send_response = [request](int code, const char* type, const std::string &content) {
        AsyncWebServerResponse* response = request->beginResponse(
            code, type, reinterpret_cast<const uint8_t *>(content.data()), content.size());
        response->addHeader("Connection", "close");
        request->send(response);
      };

      // Every reply built as a multi-KB string asks this first. A failed
      // allocation aborts — this build has no exceptions — and a page refresh
      // lands several of these back to back on a heap that troughs near 23 KB;
      // /icon, /remote_templates and /buttons each rebooted the device that way.
      // When no block fits, or the reply would leave less than HEAP_RESERVE
      // free, the request is answered 409 instead, and the page asks again
      // after a pause.
      auto heap_short = [&send_response](size_t need, const char *what, const char *name) {
        const size_t block = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
        const size_t free_now = heap_caps_get_free_size(MALLOC_CAP_8BIT);
        if (block >= need + 1024 && free_now >= need + HEAP_RESERVE)
          return false;
        ESP_LOGW(TAG, "%s%s%s (%u B) deferred: largest block %u B, free %u B", what, *name ? " " : "",
                 name, (unsigned) need, (unsigned) block, (unsigned) free_now);
        send_response(409, "text/plain", "Low on memory, try again shortly");
        return true;
      };

    // Serve the page — use Progmem response to avoid heap-copying the large HTML
    if (url == "/ble_keyboard") {
#ifdef USE_BLE_KB_PEERS
      kb_->note_page_load();  // the burst of requests a page load brings starts here
#endif
      // The bytes are gzip, compressed at codegen from web_page.html and handed
      // over by set_web_page(). They are sent straight out of flash: the Progmem
      // response holds a pointer, so nothing is copied to the heap, and the
      // browser gets 73 KB instead of 243 KB. Every browser accepts gzip, and
      // ESPHome's own web UI serves its index the same way — but a client that
      // asks for the page by hand has to say so, e.g. curl --compressed.
      AsyncWebServerResponse* response = request->beginResponse(
          200, "text/html", kb_->web_page(), kb_->web_page_size());
      response->addHeader("Content-Encoding", "gzip");
      response->addHeader("Connection", "close");
      // Being framed is the third way a request can be same-origin without
      // being the user's doing, alongside the two host_ok() and same_origin_ok()
      // cover. Inside someone else's iframe this page is still on its own
      // origin, so its requests pass every check above — and a transparent
      // overlay turns one click on their site into a real keystroke on the
      // paired host. Nothing in this project frames the page: the pop-out remote
      // uses window.open and document picture-in-picture, and the Home Assistant
      // cards are custom elements.
      //
      // SAMEORIGIN rather than DENY, for the one framing that is not someone
      // else's: Home Assistant serving this page through its own proxy
      // (hass_ingress, to program a keyboard over Nabu Casa) shows it in an
      // iframe on its own origin — which is now this page's origin too. Opened
      // directly, the device's origin serves only the device's own pages, so
      // SAMEORIGIN refuses every other site exactly as DENY did. A dashboard framing the
      // device's own address is a different origin and is still refused; that
      // is what the option is for — someone deliberately framing the page in a
      // dashboard they run can say so, and accept what that opens.
      if (!kb_->web_allow_framing())
        response->addHeader("X-Frame-Options", "SAMEORIGIN");
      // Force the browser to fetch the page on every load so a firmware flash
      // always brings UI changes (new layouts, fixes, etc.) without needing a
      // manual hard-reload.
      //
      // no-store rather than no-cache, and the difference matters once
      // `web_server:` has auth. no-cache still lets the page be *stored*, and a
      // restored tab can come back from that store without a navigation at all —
      // measured on a phone, where a whole page-init sequence of API calls
      // arrived with no request for this document anywhere before it. With no
      // navigation there is no document-level authentication, so the browser
      // starts with no credential and challenges every one of those API calls
      // separately, stacking a login prompt for each. What that looks like is a
      // prompt that will not go away.
      //
      // no-store costs nothing here: this response carries no ETag or
      // Last-Modified, so a revalidation was always a full re-download anyway.
      response->addHeader("Cache-Control", "no-store");
      request->send(response);
      return;
    }

    std::string path = url.substr(strlen("/api/ble_keyboard/"));

#ifdef USE_BLE_KB_PEERS
    // Anything but the steady polls means a page is loading or being used, and
    // reads of a linked keyboard hold off until it settles — see
    // refresh_peers_(). The page itself is marked in its own branch above.
    // `state` is another keyboard's own poll of this one: counting it would let
    // two keyboards that list each other keep pausing each other. `peer_read` is
    // the page waiting on a read, which counting would hold off. `pc` is the
    // Position Finder's read of the PC Helper, every 0.5 to 1.2 s while it shows:
    // counted, it held the linked keyboards' reads off for as long as it did.
    if (path != "status" && path != "hosts" && path != "peers" && path != "memory" && path != "state" &&
        path != "goto_last" && path != "peer_read" && path != "pc")
      kb_->note_web_busy();
#endif

    // GET-only endpoints (read state)
    if (path == "status") {
      const size_t want = status_json_size(kb_);
      if (heap_short(want, "Status", ""))
        return;
      std::string json;
      json.reserve(want);  // one allocation instead of the five doublings this would take
      append_status_json(json, kb_);
      send_response(200, "application/json", json);
      return;
    }

    // Everything the page reads to draw this keyboard's remote, in one request:
    // /hosts, /status and the drawn slot's hidden, repeat and hold lists, each
    // exactly as its own endpoint returns it. A linked keyboard reads this every
    // few seconds while a page is looking at it, instead of five requests. Its
    // macros ride along as names and hashes, for copying macros here.
    if (path == "state") {
      const uint8_t slot = kb_->style_slot();
      const size_t want = status_json_size(kb_) + hosts_json_size(kb_) + 1536 + macro_digest_size(kb_);
      if (heap_short(want, "State", ""))
        return;
      std::string json;
      json.reserve(want);
      json += "{\"hosts\":";
      append_hosts_json(json, kb_);
      json += ",\"status\":";
      append_status_json(json, kb_);
      json += ",\"hidden\":";
      append_hidden_json(json, kb_, slot);
      json += ",\"repeat\":";
      append_repeat_json(json, kb_, slot);
      json += ",\"hold\":";
      append_hold_json(json, kb_, slot);
      json += ",\"macros\":";
      append_macro_digest(json, kb_);
      // How many it can hold, which a copy checks for room against. Firmware
      // without it held 16.
      json += ",\"macro_max\":" + std::to_string(EspidfBleKeyboard::MAX_MACROS);
      // And how long a macro it takes. Firmware without it took 255.
      json += ",\"macro_len\":" + std::to_string(EspidfBleKeyboard::MAX_MACRO_LEN);
      json += "}";
      send_response(200, "application/json", json);
      return;
    }

#ifdef USE_BLE_KB_PEERS
    // The linked keyboards, as last read. Asking is also what keeps them being
    // read: nobody asking for a while stops the traffic and frees the copies.
    if (path == "peers") {
      kb_->note_peer_interest();
      send_peers(request, kb_);
      return;
    }
    if (path == "peer_read") {
      serve_peer_read(request, kb_);
      return;
    }
#endif

    if (path == "memory") {
      // For the Host Actions card, which asks once a minute — its own endpoint
      // rather than more fields on /status, which is polled every 3 s. Internal
      // RAM is the heap the Bluetooth stack, the web server and the stored styles
      // all share, and the one that runs short. The lowest figure is since boot,
      // so a device that came near the edge still says so after it recovered.
      // Storage is NVS: entries are 32 bytes, and available_entries already
      // leaves out the page NVS keeps free for itself. Firmware is the running
      // image against its partition, and chip the flash chip against what the
      // firmware was built for, both read once at setup (read_flash_sizes).
      std::string json = "{\"free\":";
      json.reserve(224);
      json += std::to_string(heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
      json += ",\"min\":";
      json += std::to_string(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
      json += ",\"block\":";
      json += std::to_string(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
      nvs_stats_t nvs{};
      if (nvs_get_stats(nullptr, &nvs) == ESP_OK) {
        json += ",\"store_free\":";
        json += std::to_string(nvs.available_entries * 32);
        json += ",\"store_total\":";
        json += std::to_string(nvs.total_entries * 32);
      }
      if (fw_total) {
        json += ",\"fw\":";
        json += std::to_string(fw_used);
        json += ",\"fw_total\":";
        json += std::to_string(fw_total);
      }
      if (flash_chip) {
        json += ",\"chip\":";
        json += std::to_string(flash_chip);
        json += ",\"chip_set\":";
        json += std::to_string(flash_set);
      }
      // The heap allocations come from, the one the reserve and the switch
      // checks read: the figures above count some 29 KB of IRAM besides.
      json += ",\"free8\":";
      json += std::to_string(heap_caps_get_free_size(MALLOC_CAP_8BIT));
      json += ",\"min8\":";
      json += std::to_string(heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT));
#ifdef USE_BLE_KB_RELEASE_CLASSIC_BT
      json += ",\"bt_freed\":";
      json += std::to_string(kb_->classic_bt_freed());
#endif
      json += "}";
      send_response(200, "application/json", json);
      return;
    }

    if (path == "buttons") {
      // Sized up front. Growing by doubling holds the old and new buffer at once
      // on every step, and the last step of a dozen macros wanted a ~4 KB block
      // next to a ~2 KB one — that realloc is where a page refresh ran out of
      // heap. Counted exactly, escaping included, and checked against the heap:
      // a reserve with no block to land in aborted here on 2026-09-16.
      const auto &btns = kb_->get_buttons();
      const auto &exts = kb_->get_external_buttons();
      const auto &macros = kb_->get_macros();
      size_t want = 2;
      for (const auto &b : btns) want += json_escaped_size(b.name) + json_escaped_size(b.action) + 48;
      for (const auto &b : exts) want += json_escaped_size(b.name) + json_escaped_size(b.action) + 48;
      for (const auto &m : macros) want += json_escaped_size(m.name) + json_escaped_size(m.action) + 60;
      if (heap_short(want, "Buttons", ""))
        return;
      std::string json = "[";
      json.reserve(want);
      bool first = true;
      // YAML-defined buttons (read-only)
      for (size_t i = 0; i < btns.size(); i++) {
        if (!first) json += ",";
        first = false;
        json += "{\"name\":\"";
        json_escape_append(json, btns[i].name);
        json += "\",\"action\":\"";
        json_escape_append(json, btns[i].action);
        json += "\",\"editable\":false}";
      }
      // Buttons from other ESPHome platforms (wake_on_lan, template, …).
      // Read-only like the YAML ones — the page can press them but not edit.
      for (const auto &ext : exts) {
        if (!first) json += ",";
        first = false;
        json += "{\"name\":\"";
        json_escape_append(json, ext.name);
        json += "\",\"action\":\"";
        json_escape_append(json, ext.action);
        json += "\",\"editable\":false}";
      }
      // User-defined macros (editable)
      for (size_t i = 0; i < macros.size(); i++) {
        if (!first) json += ",";
        first = false;
        json += "{\"name\":\"";
        json_escape_append(json, macros[i].name);
        json += "\",\"action\":\"";
        json_escape_append(json, macros[i].action);
        json += "\",\"editable\":true,\"index\":";
        json += std::to_string(i);
        json += "}";
      }
      json += "]";
      send_response(200, "application/json", json);
      return;
    }

    if (path == "mouse_config") {
      char buf[128];
      snprintf(buf, sizeof(buf),
               "{\"sensitivity\":%.2f,\"acceleration\":%.2f,\"max_speed\":%.2f,\"scroll_sensitivity\":%.2f}",
               kb_->mouse_sensitivity(), kb_->mouse_accel(),
               kb_->mouse_max_speed(), kb_->scroll_sensitivity());
      send_response(200, "application/json", buf);
      return;
    }

    if (path == "screen") {
#ifdef USE_BLE_KB_HOST_MONITORS
      // A host with a desktop of its own answers with that one.
      if (const auto *own = kb_->active_host_screen()) {
        send_response(200, "application/json", host_screen_json(kb_, *own));
        return;
      }
#endif
      // Absolute-pointer geometry for the web Position Finder.
      char gsxbuf[16], gsybuf[16];
      snprintf(gsxbuf, sizeof(gsxbuf), "%.4f", kb_->mouse_goto_scale_x());
      snprintf(gsybuf, sizeof(gsybuf), "%.4f", kb_->mouse_goto_scale_y());
      std::string json = "{\"w\":" + std::to_string(kb_->screen_width()) +
                         ",\"h\":" + std::to_string(kb_->screen_height()) +
                         ",\"ox\":" + std::to_string(kb_->primary_origin_x()) +
                         ",\"oy\":" + std::to_string(kb_->primary_origin_y()) +
                         ",\"gsx\":" + gsxbuf + ",\"gsy\":" + gsybuf + ",\"mon\":[";
      const auto &mons = kb_->get_monitors();
      for (size_t i = 0; i < mons.size(); i++) {
        if (i) json += ",";
        json += "{\"x\":" + std::to_string(mons[i].x) +
                ",\"y\":" + std::to_string(mons[i].y) +
                ",\"w\":" + std::to_string(mons[i].width) +
                ",\"h\":" + std::to_string(mons[i].height) +
                ",\"p\":" + (mons[i].primary ? "1" : "0") + "}";
      }
      json += "]}";
      send_response(200, "application/json", json);
      return;
    }

    if (path == "goto_last") {
      // Last mouse_goto target (Windows coords) so the Finder can mark where the
      // cursor was last sent, from any source. Lightweight — safe to poll.
      std::string json = "{\"x\":" + std::to_string(kb_->last_goto_x()) +
                         ",\"y\":" + std::to_string(kb_->last_goto_y()) + "}";
      send_response(200, "application/json", json);
      return;
    }

    if (path == "hosts") {
      // Guarded like the big replies: a page load can leave the heap with no
      // block this size, and the failed reserve aborts — which is what crashed
      // the keyboard on a refresh on 2026-09-20. The page keeps the bar it has
      // and asks again on its next poll.
      const size_t want = hosts_json_size(kb_);
      if (heap_short(want, "Hosts", ""))
        return;
      std::string json;
      json.reserve(want);
      append_hosts_json(json, kb_);
      send_response(200, "application/json", json);
      return;
    }

    if (path == "irk") {
      // A host's Identity Resolving Key, for feeding to whatever does presence
      // detection: Home Assistant's private BLE device tracking, or a second ESP32
      // running esp32_ble_tracker. This device cannot do that job itself —
      // esp32_ble_tracker pulls in esp32_ble, which initialises the BLE controller,
      // and so does this component. Only one of the two can own it.
      //
      // Unlike everything else this handler serves, the answer is a secret: it
      // de-anonymises that phone's rotating address for as long as the bond lives.
      // Hence its own endpoint rather than a field on /hosts, which is polled every
      // five seconds and read cross-origin by the Home Assistant cards.
      //
      // And hence the check below. web_server installs Access-Control-Allow-Origin:*
      // globally, so without it any page the user happens to have open could read
      // the key straight off the device. Same test the POST gate uses — see
      // same_origin_ok().
      if (!same_origin_ok(request, kb_)) {
        send_response(400, "text/plain", "Refused: read this from the device's own page");
        return;
      }
      int slot = request->hasArg("slot") ? atoi(request->arg("slot").c_str()) : kb_->active_host_slot();
      if (slot < 0 || slot >= kb_->host_slots()) {
        send_response(400, "text/plain", "Invalid slot");
        return;
      }
      const auto &h = kb_->get_host_slot((uint8_t) slot);
      std::string json = "{\"slot\":" + std::to_string(slot) + ",\"irk\":";
      uint8_t irk[16];
      // Same fallback order as /hosts: the address the slot stores first, then the
      // identity it remembered, so a slot matched up either way still resolves.
      if (h.occupied && (kb_->peer_irk(h.addr, irk) ||
                         (h.has_identity && kb_->peer_irk(h.identity, irk)))) {
        char hex[33];
        for (int i = 0; i < 16; i++) snprintf(hex + i * 2, 3, "%02x", irk[i]);
        json += "\"";
        json += hex;
        json += "\"";
      } else {
        // null, not an error: an empty slot and a host that distributed no ID key
        // are both ordinary states the page explains rather than fails on.
        json += "null";
      }
      json += "}";
      send_response(200, "application/json", json);
      return;
    }

    if (path == "bondlog") {
      // Why a host stopped being bonded, kept in NVS because the answer is needed
      // days after the fact — long after the log that would have explained it has
      // scrolled away. Read this *before* pairing the host again: re-pairing
      // restores the bond and the /hosts "bonded" flag stops being evidence.
      //
      // Guarded like /irk, and for a milder version of the same reason: it is a
      // list of host addresses, and web_server sets Access-Control-Allow-Origin:*
      // for everything. Nothing reads this cross-origin.
      if (!same_origin_ok(request, kb_)) {
        send_response(400, "text/plain", "Refused: read this from the device's own page");
        return;
      }
      send_response(200, "application/json", kb_->bond_log_json());
      return;
    }

    if (path == "overrides") {
      int slot = request->hasArg("slot") ? atoi(request->arg("slot").c_str()) : kb_->active_host_slot();
      if (slot < 0 || slot >= kb_->host_slots()) {
        send_response(400, "text/plain", "Invalid slot");
        return;
      }
      // NVS overrides first; a YAML entry of the same name is shadowed and omitted,
      // so the list shows exactly what would run.
      const auto &nvs = kb_->get_nvs_overrides((uint8_t) slot);
      const auto &yaml = kb_->get_yaml_overrides((uint8_t) slot);
      // Reserved from what is stored, as /backup does: a slot of 48 long
      // ha_action: strings would otherwise realloc its way up on the shared heap.
      // Counted exactly, escaping included, and refused when it doesn't fit.
      const std::string &on_connect = kb_->get_on_connect((uint8_t) slot);
      size_t est = 220 + json_escaped_size(on_connect);
      for (const auto &o : nvs) est += json_escaped_size(o.name) + json_escaped_size(o.action) + 40;
      for (const auto &o : yaml) est += json_escaped_size(o.name) + json_escaped_size(o.action) + 40;
      // And what this host calls them: "labels", read out of line so this frame,
      // which every request's stack carries, stays the size it was.
      est += host_labels_size(kb_, (uint8_t) slot);
      if (heap_short(est, "Host Actions", ""))
        return;
      std::string json = "{\"slot\":";
      json.reserve(est);
      json += std::to_string(slot);
      json += ",\"active\":";
      json += std::to_string(kb_->active_host_slot());
      json += ",\"items\":[";
      bool first = true;
      for (const auto &o : nvs) {
        if (!first) json += ",";
        first = false;
        json += "{\"name\":\"";
        json_escape_append(json, o.name);
        json += "\",\"action\":\"";
        json_escape_append(json, o.action);
        json += "\",\"src\":\"nvs\"}";
      }
      for (const auto &o : yaml) {
        bool shadowed = false;
        for (const auto &n : nvs)
          if (n.name == o.name) { shadowed = true; break; }
        if (shadowed) continue;
        if (!first) json += ",";
        first = false;
        json += "{\"name\":\"";
        json_escape_append(json, o.name);
        json += "\",\"action\":\"";
        json_escape_append(json, o.action);
        json += "\",\"src\":\"yaml\"}";
      }
      json += "],\"labels\":";
      append_host_labels(json, kb_, (uint8_t) slot);
      json += ",\"on_connect\":\"";
      json_escape_append(json, on_connect);
      // What Host Actions saved for the slot's typing (0 and "" for nothing), and
      // what applies without it, which the page shows as the boxes' placeholders.
      {
        const EspidfBleKeyboard::TypingCfg own = kb_->get_slot_typing((uint8_t) slot);
        const EspidfBleKeyboard::TypingCfg def = kb_->get_slot_typing_default((uint8_t) slot);
        const KeyboardLayout *lay = kb_->get_slot_layout((uint8_t) slot);
        char buf[176];
        snprintf(buf, sizeof(buf),
                 "\",\"typing\":{\"delay\":%u,\"delay_def\":%u,\"unicode\":\"%s\",\"unicode_def\":\"%s\","
                 "\"layout\":\"%s\",\"layout_def\":\"%s\"}}",
                 (unsigned) own.delay, (unsigned) def.delay, EspidfBleKeyboard::unicode_input_name(own.method),
                 EspidfBleKeyboard::unicode_input_name(def.method), lay != nullptr ? lay->id : "",
                 kb_->get_slot_layout_default((uint8_t) slot)->id);
        json += buf;
      }
      send_response(200, "application/json", json);
      return;
    }

    if (path == "override_labels") {
      // Every host's names for its Host Actions, {"5":{"spare1":"Netflix"}}: what
      // the remote's bare spare keys, the macro presets and the style builder show.
      const size_t want = all_labels_size(kb_);
      if (heap_short(want, "Names", ""))
        return;
      std::string json;
      json.reserve(want);
      append_all_labels(json, kb_);
      send_response(200, "application/json", json);
      return;
    }

    if (path == "screen_keys") {
      const int slot = request->hasArg("slot") ? atoi(request->arg("slot").c_str()) : kb_->active_host_slot();
      std::string body;
      const int code = screen_keys_json(kb_, slot, body);
      send_response(code, code == 200 ? "application/json" : "text/plain", body);
      return;
    }

    if (path == "hidden") {
      // No slot given means "whatever the remote is drawing", which is the
      // active host unless an action that switched host is still running.
      int slot = request->hasArg("slot") ? atoi(request->arg("slot").c_str()) : kb_->style_slot();
      if (slot < 0 || slot >= kb_->host_slots()) {
        send_response(400, "text/plain", "Invalid slot");
        return;
      }
      std::string json;
      json.reserve(512);
      append_hidden_json(json, kb_, (uint8_t) slot);
      send_response(200, "application/json", json);
      return;
    }

    if (path == "repeat") {
      int slot = request->hasArg("slot") ? atoi(request->arg("slot").c_str()) : kb_->style_slot();
      if (slot < 0 || slot >= kb_->host_slots()) {
        send_response(400, "text/plain", "Invalid slot");
        return;
      }
      std::string json;
      json.reserve(512);
      append_repeat_json(json, kb_, (uint8_t) slot);
      send_response(200, "application/json", json);
      return;
    }

    if (path == "hold") {
      int slot = request->hasArg("slot") ? atoi(request->arg("slot").c_str()) : kb_->style_slot();
      if (slot < 0 || slot >= kb_->host_slots()) {
        send_response(400, "text/plain", "Invalid slot");
        return;
      }
      std::string json;
      json.reserve(512);
      append_hold_json(json, kb_, (uint8_t) slot);
      send_response(200, "application/json", json);
      return;
    }

    if (path == "remote_templates") {
      // The user-authored styles, sent one at a time from NVS (send_with_styles),
      // so what has to fit is the largest style, not all of them: built as one
      // block, six full styles once asked for about 18 KB, and a few refreshes in
      // a row aborted right here on 2026-09-16. Refused rather than attempted
      // when not even that block is free.
      if (heap_short(style_send_need(kb_), "Styles", ""))
        return;
      std::string head = "{\"max\":" + std::to_string(EspidfBleKeyboard::MAX_CUSTOM_TEMPLATES) +
                         ",\"len\":" + std::to_string(EspidfBleKeyboard::MAX_TEMPLATE_LEN) + ",\"items\":[";
      send_with_styles(request, kb_, head);
      return;
    }

    if (path == "icons") {
      // Names and sizes, never bodies: this is what a page or a card reads to
      // learn what exists, and a list of sixteen logos would be tens of KB built
      // on the heap the Bluetooth stack shares. Names are a-z, 0-9 and _ by the
      // time they are stored, so they go in unescaped.
      std::string json = "{\"max\":";
      json.reserve(64 + EspidfBleKeyboard::MAX_ICONS * 36);
      json += std::to_string(EspidfBleKeyboard::MAX_ICONS);
      json += ",\"len\":";
      json += std::to_string(EspidfBleKeyboard::MAX_ICON_LEN);
      json += ",\"items\":[";
      bool first = true;
      for (uint8_t i = 0; i < EspidfBleKeyboard::MAX_ICONS; i++) {
        const std::string &n = kb_->get_icon_name(i);
        if (n.empty()) continue;
        if (!first) json += ",";
        first = false;
        json += "{\"name\":\"" + n + "\",\"size\":" + std::to_string(kb_->get_icon_size(i)) + "}";
      }
      json += "]}";
      send_response(200, "application/json", json);
      return;
    }

    if (path == "icon") {
      // One icon's stored record, sent as it was uploaded. Raw rather than
      // wrapped in a string the way /remote_templates does it: this response
      // carries exactly one body, so a malformed one can only break itself, and
      // every reader validates what it parses before drawing any of it.
      // Readable cross-origin like /hosts, because the cards draw from it.
      std::string name = request->hasArg("name") ? request->arg("name").c_str() : "";
      // Refused rather than attempted when the heap has no block big enough for
      // the body: a page reload asking for every logo while the browser's other
      // requests hold buffers aborted here on 2026-09-15.
      size_t need = 0;
      for (uint8_t i = 0; i < EspidfBleKeyboard::MAX_ICONS; i++) {
        if (!name.empty() && kb_->get_icon_name(i) == name) need = kb_->get_icon_size(i);
      }
      if (need > 0 && heap_short(need, "Icon", name.c_str()))
        return;
      std::string body;
      if (!kb_->read_icon(name, body)) {
        send_response(404, "text/plain", "No icon by that name");
        return;
      }
      send_response(200, "application/json", body);
      return;
    }
#ifdef USE_BLE_KB_PC_HELPER
    if (path == "pc") {
      // The PC Helpers: what the page's PC Helper panel and Position
      // Finder show. A few hundred bytes at most, four helpers of it.
      std::string json;
      json.reserve(1024);
      kb_->append_pc_helper_json(json);
      send_response(200, "application/json", json);
      return;
    }
#endif
#ifdef USE_BLE_KB_IR

    if (path == "ir_codes") {
      // Names and sizes as /icons gives them, what this keyboard can do with
      // them, and how a learn is going: the page polls this while one waits.
      std::string json = "{\"max\":";
      json.reserve(192 + EspidfBleKeyboard::MAX_IR_CODES * 36);
      json += std::to_string(EspidfBleKeyboard::MAX_IR_CODES);
      json += ",\"len\":";
      json += std::to_string(EspidfBleKeyboard::MAX_IR_LEN);
      json += ",\"carrier\":";
      json += std::to_string(kb_->ir_carrier());
      json += kb_->has_ir_transmitter() ? ",\"tx\":true" : ",\"tx\":false";
      json += kb_->has_ir_receiver() ? ",\"rx\":true" : ",\"rx\":false";
      json += ",\"learn\":";
      kb_->append_ir_learn_json(json);
      json += ",\"items\":[";
      bool first = true;
      for (uint8_t i = 0; i < EspidfBleKeyboard::MAX_IR_CODES; i++) {
        const char *n = kb_->ir_code_name(i);
        if (!n[0]) continue;
        if (!first) json += ",";
        first = false;
        json += "{\"name\":\"";
        json += n;  // a-z, 0-9 and _ by the time it is stored
        json += "\",\"size\":";
        json += std::to_string(kb_->ir_code_size(i));
        json += "}";
      }
      json += "]}";
      send_response(200, "application/json", json);
      return;
    }

    if (path == "ir_code") {
      // One code's text, for a backup or for copying elsewhere.
      std::string name = request->hasArg("name") ? request->arg("name").c_str() : "";
      size_t need = 0;
      for (uint8_t i = 0; i < EspidfBleKeyboard::MAX_IR_CODES; i++) {
        if (!name.empty() && name == kb_->ir_code_name(i)) need = kb_->ir_code_size(i);
      }
      if (need > 0 && heap_short(need, "IR code", name.c_str()))
        return;
      std::string body;
      if (!kb_->read_ir_code(name, body)) {
        send_response(404, "text/plain", "No IR code by that name");
        return;
      }
      send_response(200, "text/plain", body);
      return;
    }
#endif

    if (path == "backup") {
      // Guarded like /irk, and for a milder version of the same reason. It is
      // not a secret, but it is every macro, every override and every paired
      // host's address in one document, and web_server hands out
      // Access-Control-Allow-Origin: * globally — so without this any page the
      // user happened to have open could read the lot. The Home Assistant cards
      // read only /hosts, so nothing legitimate fetches this cross-origin, and
      // curl still can: it sends no Sec-Fetch-Site, which is allowed.
      if (!same_origin_ok(request, kb_)) {
        send_response(400, "text/plain", "Refused: read this from the device's own page");
        return;
      }
      // Everything the user can edit at runtime, in one document. Deliberately
      // excludes the passkey and the generated per-slot addresses (device
      // identity, not settings) and YAML-defined overrides (restoring those as
      // NVS entries would shadow later YAML edits). The browser adds its own
      // "ui" section before saving the file.
      // The largest document this handler serves, and the one worth reserving
      // for: built by += it reallocs its way up through several KB of macros
      // and Host Actions, doubling and leaving holes each time. Measured free heap on this device
      // troughs around 23 KB, so the churn is not free. Estimated from what is
      // actually stored rather than from the caps, since a reservation larger
      // than the document raises the peak instead of lowering it.
      size_t est = 256;  // schema, device name, layout, section punctuation
      for (const auto &m : kb_->get_macros())
        est += m.name.size() + m.action.size() + 32;
      for (uint8_t s = 0; s < kb_->host_slots(); s++) {
        for (const auto &o : kb_->get_nvs_overrides(s))
          est += o.name.size() + o.action.size() + 16;
        for (const auto &h : kb_->get_hidden(s)) est += h.size() + 4;
        for (const auto &r : kb_->get_repeat(s).names) est += r.size() + 4;
        for (const auto &h : kb_->get_hold(s)) est += h.size() + 4;
        est += 96;  // that slot's keys, calibration, style id and host entry
        est += json_escaped_size(kb_->get_on_connect(s)) + 8;
        est += 48;  // its typing settings and layout
      }
      est += all_labels_size(kb_);  // the names the hosts give their Host Actions
      // The custom styles, by far the largest part of a backup, are not counted:
      // they go last, one at a time from NVS, once this part has been sent and
      // its block given back (send_with_styles). Whichever needs more must fit.
      if (heap_short(std::max(est, style_send_need(kb_)), "Backup", ""))
        return;
      std::string json = "{\"schema\":1,\"device\":\"";
      json.reserve(est);
      json += json_escape(kb_->device_name());
      json += "\",\"layout\":\"";
      json += json_escape(kb_->active_layout_id());
      json += "\",\"macros\":[";
      const auto &macros = kb_->get_macros();
      for (size_t i = 0; i < macros.size(); i++) {
        if (i > 0) json += ",";
        json += "{\"name\":\"" + json_escape(macros[i].name) +
                "\",\"action\":\"" + json_escape(macros[i].action) + "\"}";
      }
      json += "],\"overrides\":{";
      bool first_slot = true;
      for (uint8_t s = 0; s < kb_->host_slots(); s++) {
        const auto &ovr = kb_->get_nvs_overrides(s);
        if (ovr.empty()) continue;
        if (!first_slot) json += ",";
        first_slot = false;
        json += "\"" + std::to_string(s) + "\":{";
        for (size_t i = 0; i < ovr.size(); i++) {
          if (i > 0) json += ",";
          json += "\"" + json_escape(ovr[i].name) + "\":\"" + json_escape(ovr[i].action) + "\"";
        }
        json += "}";
      }
      json += "},\"labels\":";
      append_all_labels(json, kb_);
      json += ",\"hidden\":{";
      bool first_hidden = true;
      for (uint8_t s = 0; s < kb_->host_slots(); s++) {
        const auto &h = kb_->get_hidden(s);
        if (h.empty()) continue;
        if (!first_hidden) json += ",";
        first_hidden = false;
        json += "\"" + std::to_string(s) + "\":[";
        for (size_t i = 0; i < h.size(); i++) {
          if (i > 0) json += ",";
          json += "\"" + json_escape(h[i]) + "\"";
        }
        json += "]";
      }
      json += "},\"repeat\":{";
      bool first_repeat = true;
      for (uint8_t s = 0; s < kb_->host_slots(); s++) {
        const auto &r = kb_->get_repeat(s);
        if (!r.set) continue;  // unset slots restore as "reset to defaults"
        if (!first_repeat) json += ",";
        first_repeat = false;
        json += "\"" + std::to_string(s) + "\":{\"delay\":" + std::to_string(r.delay) +
                ",\"rate\":" + std::to_string(r.rate) + ",\"buttons\":[";
        for (size_t i = 0; i < r.names.size(); i++) {
          if (i > 0) json += ",";
          json += "\"" + json_escape(r.names[i]) + "\"";
        }
        json += "]}";
      }
      json += "},\"hold\":{";
      bool first_hold = true;
      for (uint8_t s = 0; s < kb_->host_slots(); s++) {
        const auto &h = kb_->get_hold(s);
        if (h.empty()) continue;
        if (!first_hold) json += ",";
        first_hold = false;
        json += "\"" + std::to_string(s) + "\":[";
        for (size_t i = 0; i < h.size(); i++) {
          if (i > 0) json += ",";
          json += "\"" + json_escape(h[i]) + "\"";
        }
        json += "]";
      }
      json += "},\"remote_styles\":{";
      bool first_style = true;
      for (uint8_t s = 0; s < kb_->host_slots(); s++) {
        const std::string &st = kb_->get_remote_style(s);
        if (st.empty()) continue;  // an unset slot restores as the default style
        if (!first_style) json += ",";
        first_style = false;
        json += "\"" + std::to_string(s) + "\":\"" + st + "\"";
      }
      json += "},\"broadcast\":{";
      bool first_bcast = true;
      for (uint8_t s = 0; s < kb_->host_slots(); s++) {
#ifdef USE_BLE_KB_USB
        if (s == kb_->usb_slot()) continue;  // the USB port: no choice to restore elsewhere
#endif
        if (kb_->slot_broadcasts(s)) continue;  // the norm; an absent slot restores as advertising
        if (!first_bcast) json += ",";
        first_bcast = false;
        json += "\"" + std::to_string(s) + "\":false";
      }
      json += "},\"on_connect\":{";
      bool first_onc = true;
      for (uint8_t s = 0; s < kb_->host_slots(); s++) {
        const std::string &a = kb_->get_on_connect(s);
        if (a.empty()) continue;  // an absent slot restores as none
        if (!first_onc) json += ",";
        first_onc = false;
        json += "\"" + std::to_string(s) + "\":\"";
        json_escape_append(json, a);
        json += "\"";
      }
      // [delay, "method", "layout"] for slots given any of them; 0 and "" are
      // "not set", and an absent slot restores as none.
      json += "},\"typing\":{";
      bool first_typ = true;
      for (uint8_t s = 0; s < kb_->host_slots(); s++) {
        const EspidfBleKeyboard::TypingCfg t = kb_->get_slot_typing(s);
        const KeyboardLayout *lay = kb_->get_slot_layout(s);
        if (t.delay == 0 && t.method == UNICODE_UNSET && lay == nullptr) continue;
        if (!first_typ) json += ",";
        first_typ = false;
        json += "\"" + std::to_string(s) + "\":[" + std::to_string(t.delay) + ",\"" +
                EspidfBleKeyboard::unicode_input_name(t.method) + "\",\"" + (lay != nullptr ? lay->id : "") + "\"]";
      }
      json += "},\"goto_scale\":{";
      bool first_scale = true;
      for (uint8_t s = 0; s < kb_->host_slots(); s++) {
        float gx = 0, gy = 0;
        if (!kb_->get_saved_goto_scale(s, gx, gy)) continue;
        char buf[64];
        snprintf(buf, sizeof(buf), "%s\"%u\":{\"x\":%.4f,\"y\":%.4f}",
                 first_scale ? "" : ",", (unsigned) s, gx, gy);
        first_scale = false;
        json += buf;
      }
      json += "},\"hosts\":[";
      bool first_host = true;
      for (uint8_t s = 0; s < kb_->host_slots(); s++) {
        const auto &h = kb_->get_host_slot(s);
        if (!h.occupied) continue;
        // This is the backup export: it records the address the host connected
        // with, because that is what restoring a slot needs. Deliberately not the
        // identity — restore feeds this straight back into the slot, and
        // advertising keys its behaviour off the connection address.
        char buf[128];
        snprintf(buf, sizeof(buf),
                 "%s{\"slot\":%u,\"addr\":\"%02X:%02X:%02X:%02X:%02X:%02X\",\"type\":%u,\"bonded\":%s}",
                 first_host ? "" : ",", (unsigned) s,
                 h.addr[0], h.addr[1], h.addr[2], h.addr[3], h.addr[4], h.addr[5],
                 (unsigned) h.addr_type, kb_->host_slot_bonded(s) ? "true" : "false");
        first_host = false;
        json += buf;
      }
      // The styles last, read and sent one at a time after everything above.
      json += "],\"remote_templates\":[";
      send_with_styles(request, kb_, json);
      return;
    }

    // Remaining endpoints — POST only
    if (request->method() != HTTP_POST) {
      // 400 rather than the 405 this deserves. The web server maps a fixed set of
      // status codes (200, 204, 400, 401, 404, 409, 422) and sends anything else
      // as 500 — so the 405 that used to be here arrived as "500 Internal Server
      // Error", which reads as a firmware crash rather than a request that used
      // the wrong verb. The body is what actually tells the caller what to fix.
      send_response(400, "text/plain", "This endpoint requires POST");
      return;
    }

    // Everything past here changes something — types on the host, switches host,
    // rewrites stored settings. Refuse the ones a browser was made to send from
    // somewhere else; see same_origin_ok() for why this is checkable at all and
    // what it does not cover. GET endpoints are above this gate and unaffected,
    // so the Home Assistant cards, which only read /hosts, keep working.
    if (!same_origin_ok(request, kb_)) {
      send_response(400, "text/plain", "Refused: cross-site request");
      return;
    }

    if (path == "mouse_move") {
      int x = request->hasArg("x") ? atoi(request->arg("x").c_str()) : 0;
      int y = request->hasArg("y") ? atoi(request->arg("y").c_str()) : 0;
      kb_->send_mouse_move(clamp_i8(x), clamp_i8(y));
      send_response(200, "text/plain", "OK");

    } else if (path == "mouse_click") {
      int btn = request->hasArg("btn") ? atoi(request->arg("btn").c_str()) : 1;
      kb_->send_mouse_click((uint8_t) btn);
      send_response(200, "text/plain", "OK");

    } else if (path == "mouse_hold") {
      int btn = request->hasArg("btn") ? atoi(request->arg("btn").c_str()) : 1;
      kb_->send_mouse_click_start((uint8_t) btn);
      send_response(200, "text/plain", "OK");

    } else if (path == "mouse_release") {
      kb_->send_mouse_click_release();
      send_response(200, "text/plain", "OK");

    } else if (path == "hold_action") {
      // Press and hold, for as long as the remote's button is held. The paired
      // "release" below is sent on pointerup; max_key_hold_ms is the backstop
      // if the browser goes away before it arrives.
      //
      // Not "hold": the GET block above claims that name for the per-host set,
      // and it is matched before the POST-only check, so a POST there would
      // read back JSON instead of holding anything.
      if (!request->hasArg("action")) {
        send_response(400, "text/plain", "Missing action");
        return;
      }
      std::string action = request->arg("action").c_str();
      if (!kb_->hold_action(action)) {
        send_response(400, "text/plain", "Action cannot be held");
        return;
      }
      send_response(200, "text/plain", "OK");

    } else if (path == "hold_key") {
      // The on-screen keyboard's press-and-hold. Unlike hold_action above this
      // takes a key rather than an action name: nothing here is remappable, and
      // nothing here is a macro — it is a keyboard, and a keyboard's keys mean
      // exactly what is printed on them.
      //
      // Holding rather than tapping is the whole point. A tap (send_key_combo)
      // is down-30ms-up, so the host never sees a key held and its own auto
      // repeat never starts. Left down, the host repeats it at whatever rate its
      // keyboard settings say — which is what a real keyboard does, and is why
      // the page does not run a repeat timer of its own.
      //
      // Two shapes, because the page knows two kinds of key. Special keys carry
      // a HID keycode; character keys carry only the character, since which key
      // types it depends on the layout — so those are resolved device-side, the
      // same way send_string resolves them.
      if (request->hasArg("char")) {
        if (!kb_->hold_char(request->arg("char").c_str())) {
          send_response(400, "text/plain", "That character cannot be held on this layout");
          return;
        }
        send_response(200, "text/plain", "OK");
        return;
      }
      // Digits only, and not empty: atoi would read a stray "abc" as 0 and hold
      // a modifier with no key, which looks like a stuck Ctrl rather than a
      // rejected request. Parsed one argument at a time and straight into an
      // int — two std::strings held side by side is 60-odd bytes of a stack this
      // handler has very little of, and adding them is what pushed the headroom
      // warning below into firing.
      int mod = parse_byte_arg(request, "modifier", 0);
      int key = parse_byte_arg(request, "keycode", -1);
      if (mod < 0 || key <= 0) {
        send_response(400, "text/plain",
                      "modifier must be 0-255 and keycode 1-255, or pass char=");
        return;
      }
      // Lifts the key first if it is somehow still down — see key_repress.
      kb_->key_repress((uint8_t) mod, (uint8_t) key);
      send_response(200, "text/plain", "OK");

    } else if (path == "release") {
      kb_->release_held();
      send_response(200, "text/plain", "OK");

    } else if (path == "mouse_scroll") {
      int amount = request->hasArg("amount") ? atoi(request->arg("amount").c_str()) : 0;
      kb_->send_mouse_scroll(clamp_i8(amount));
      send_response(200, "text/plain", "OK");

    } else if (path == "mouse_abs") {
      // Move the pointer to an absolute position. x/y are percent by default,
      // pixels when unit=px; monitor=<idx> selects a declared monitor region.
      //
      // These are spliced into an action string, and execute_action() splits on
      // '|', so an argument carrying one used to append an entire extra step:
      // ?x=50|string:hello typed "hello" on the host. No privilege was gained —
      // /press accepts arbitrary actions anyway — but a mistyped parameter did
      // something surprising instead of failing. Digits, sign and decimal point
      // only, and not empty, which would build a malformed action of its own.
      auto numeric_ok = [](const std::string &v) {
        return !v.empty() && v.find_first_not_of("-0123456789.") == std::string::npos;
      };
      std::string sx = request->hasArg("x") ? request->arg("x").c_str() : "0";
      std::string sy = request->hasArg("y") ? request->arg("y").c_str() : "0";
      std::string smon = request->hasArg("monitor") ? request->arg("monitor").c_str() : "";
      if (!numeric_ok(sx) || !numeric_ok(sy) ||
          (request->hasArg("monitor") && !numeric_ok(smon))) {
        send_response(400, "text/plain", "x, y and monitor must be numeric");
        return;
      }
      std::string action;
      if (request->hasArg("monitor")) {
        action = "mouse_abs_mon:" + smon + ":" + sx + ":" + sy;
      } else if (request->hasArg("unit") && std::string(request->arg("unit").c_str()) == "px") {
        action = "mouse_abs_px:" + sx + ":" + sy;
      } else {
        action = "mouse_abs:" + sx + ":" + sy;
      }
      // Inline, unlike /press: the click below is meant to land at the new
      // position, so the move has to have happened first. One shallow action
      // with no nesting, so the stack it costs here is not the problem /press
      // had.
      kb_->execute_action(action);
      if (request->hasArg("btn")) {
        int btn = atoi(request->arg("btn").c_str());
        if (btn != 0) kb_->send_mouse_click((uint8_t) btn);  // clicks at the new position
      }
      send_response(200, "text/plain", "OK");

    } else if (path == "goto_scale") {
      // Live mouse_goto calibration. v sets both axes; vx/vy set each; reset
      // restores the YAML defaults; save persists to the active host (NVS).
      if (request->hasArg("reset")) {
        const bool kept = kb_->reset_goto_scale_for_host();
        send_response(kept ? 200 : 400, "text/plain", kept ? "OK" : storage_refused("store the calibration"));
      } else {
        // A value outside the range used to be dropped while the endpoint still
        // answered OK, so the Finder's live preview could not tell a rejected
        // value from an applied one. Answers like goto_scale_slot now.
        //
        // Validated before anything is applied, so a request carrying one good
        // and one bad axis changes neither — the old code set the good one and
        // reported success for both. And strtof rather than atof: atof turns
        // "abc" into 0.0, which the range check rejects with a message about the
        // range, when the actual problem is that it is not a number.
        bool bad_number = false, out_of_range = false, anything = false;
        float fv = 0.0f, fx = 0.0f, fy = 0.0f;
        auto take = [&](const char *name, float &out) {
          if (!request->hasArg(name)) return false;
          anything = true;
          const std::string s = request->arg(name).c_str();
          char *end = nullptr;
          const float parsed = strtof(s.c_str(), &end);
          if (end == s.c_str() || *end != '\0') { bad_number = true; return false; }
          if (parsed < 0.05f || parsed > 20.0f) { out_of_range = true; return false; }
          out = parsed;
          return true;
        };
        const bool has_v = take("v", fv), has_vx = take("vx", fx), has_vy = take("vy", fy);
        const bool save = request->hasArg("save");
        if (save) anything = true;
        if (bad_number) {
          send_response(400, "text/plain", "Scale must be a number");
        } else if (out_of_range) {
          send_response(400, "text/plain", "Scale must be 0.05-20.0");
        } else if (!anything) {
          send_response(400, "text/plain", "Nothing to do - pass v, vx, vy, reset or save");
        } else {
          if (has_v) kb_->set_mouse_goto_scale(fv);
          if (has_vx) kb_->set_mouse_goto_scale_x(fx);
          if (has_vy) kb_->set_mouse_goto_scale_y(fy);
          const bool kept = !save || kb_->save_goto_scale_for_host();  // persist to active host
          send_response(kept ? 200 : 400, "text/plain", kept ? "OK" : storage_refused("store the calibration"));
        }
      }

    } else if (path == "string") {
      // The page's paste bar names the host it started typing on, and only a
      // caller that does is paced — it knows to send a turned-away piece again.
      // Anything else (curl, a linked keyboard passing text on) queues as before.
      const int slot = parse_byte_arg(request, "slot", -1);
      if (slot >= 0) {
        // Moved on since the paste began: the rest is not for this host, and
        // switch_host() already dropped what was queued for the old one.
        if (slot != kb_->active_host_slot()) {
          send_response(422, "text/plain", "The keyboard switched host; the rest was not typed");
          return;
        }
        // A long paste arrives piece by piece far faster than it types. Past the
        // backlog the next piece is turned away and sent again shortly, so a
        // whole paste never sits in RAM at once.
        if (kb_->typing_left() > EspidfBleKeyboard::MAX_TYPE_BACKLOG) {
          send_response(409, "text/plain", "Still typing; send the rest shortly");
          return;
        }
      }
      if (request->hasArg("keys")) {
        std::string keys = request->arg("keys").c_str();
        ESP_LOGD(TAG, "WEB /string keys=\"%s\"", keys.c_str());
        // Spelled on a screen keyboard, text goes at a letter every second or
        // two, and only so much of it waits its turn: the rest is sent again.
        if (kb_->screen_keys_busy(keys.size())) {
          send_response(409, "text/plain", "Still spelling; send the rest shortly");
          return;
        }
        // The same letter tapped twice can arrive in one go; both are typed.
        kb_->forget_sent();
        kb_->send_string(keys);
      }
      send_response(200, "text/plain", "OK");

    } else if (path == "key") {
      int modifier = request->hasArg("modifier") ? atoi(request->arg("modifier").c_str()) : 0;
      int keycode = request->hasArg("keycode") ? atoi(request->arg("keycode").c_str()) : 0;
      ESP_LOGD(TAG, "WEB /key mod=%d keycode=%d", modifier, keycode);
      // With a screen keyboard in use, a typing box's Backspace is that grid's
      // and its Enter is dropped.
      if (!kb_->screen_keys_take_key((uint8_t) modifier, (uint8_t) keycode))
        kb_->send_key_combo((uint8_t) modifier, (uint8_t) keycode);
      send_response(200, "text/plain", "OK");

    } else if (path == "press") {
      // Press a button by action string. Handed to the component's action task
      // rather than run here: this task has 4352 bytes, and a real chain went
      // seven execute_action frames deep with 52 of them left.
      if (request->hasArg("action")) {
        std::string action = request->arg("action").c_str();
        kb_->queue_action(action);
      }
      send_response(200, "text/plain", "OK");

    } else if (path == "peer_forward") {
#ifdef USE_BLE_KB_PEERS
      const char *why = forward_to_peer(request, kb_);
      if (why == nullptr)
        send_response(200, "text/plain", "OK");
      else
        send_response(strcmp(why, "Busy") == 0 ? 409 : 400, "text/plain", why);
#else
      send_response(400, "text/plain", "This keyboard has no peers");
#endif

    } else if (path == "switch_host") {
      // Checked before the narrowing cast, as every other slot endpoint does.
      // The cast used to happen first, so ?slot=256 became 0 and quietly
      // switched to host 0 — and a slot this device simply does not have was
      // answered OK while nothing happened at all. Missing slot is no longer
      // treated as slot 0 either; the page has always sent one.
      int slot = request->hasArg("slot") ? atoi(request->arg("slot").c_str()) : -1;
      if (slot < 0 || slot >= kb_->host_slots()) {
        send_response(400, "text/plain", "Invalid slot");
        return;
      }
      kb_->switch_host((uint8_t) slot);
      // Asked for before the last switch has finished, or while memory is short,
      // a switch waits and the main loop makes it (switch_has_room_): 204 tells
      // the page it has not happened yet. Not 202, which this web server sends
      // as a 500.
      if (kb_->pending_switch() == slot)
        send_response(204, "text/plain", "");
      else
        send_response(200, "text/plain", "OK");

    } else if (path == "forget_host") {
      int slot = request->hasArg("slot") ? atoi(request->arg("slot").c_str()) : -1;
      if (slot < 0 || slot >= kb_->host_slots()) {
        send_response(400, "text/plain", "Invalid slot");
        return;
      }
      kb_->forget_host((uint8_t) slot);
      send_response(200, "text/plain", "OK");

    } else if (path == "macro_add") {
      std::string name = request->hasArg("name") ? request->arg("name").c_str() : "";
      std::string action = request->hasArg("action") ? request->arg("action").c_str() : "";
      if (name.empty() || action.empty()) {
        send_response(400, "text/plain", "name and action required");
      } else if (name.size() > 31 || action.size() > EspidfBleKeyboard::MAX_MACRO_LEN) {
        send_response(400, "text/plain", macro_len_text());
      } else if (name.find('|') != std::string::npos) {
        send_response(400, "text/plain", "Name cannot contain '|'");
      } else if (!kb_->macro_name_available(name, -1)) {
        send_response(400, "text/plain", "A macro with that name already exists");
      } else if (!kb_->macro_text_fits(-1, name.size(), action.size())) {
        send_response(409, "text/plain", macro_text_full(kb_, name));
      } else if (kb_->get_macros().size() >= EspidfBleKeyboard::MAX_MACROS) {
        send_response(400, "text/plain", "Max macros reached");
      } else if (!kb_->add_macro(name, action)) {
        send_response(400, "text/plain", macro_refused(name));
      } else {
        send_response(200, "text/plain", "OK");
      }

    } else if (path == "macro_update") {
      int index = request->hasArg("index") ? atoi(request->arg("index").c_str()) : -1;
      std::string name = request->hasArg("name") ? request->arg("name").c_str() : "";
      std::string action = request->hasArg("action") ? request->arg("action").c_str() : "";
      if (index < 0 || name.empty() || action.empty()) {
        send_response(400, "text/plain", "index, name, and action required");
      } else if ((size_t) index >= kb_->get_macros().size()) {
        send_response(404, "text/plain", "Invalid index");
      } else if (name.size() > 31 || action.size() > EspidfBleKeyboard::MAX_MACRO_LEN) {
        send_response(400, "text/plain", macro_len_text());
      } else if (name.find('|') != std::string::npos) {
        send_response(400, "text/plain", "Name cannot contain '|'");
      } else if (!kb_->macro_name_available(name, index)) {
        send_response(400, "text/plain", "A macro with that name already exists");
      } else if (!kb_->macro_text_fits(index, name.size(), action.size())) {
        send_response(409, "text/plain", macro_text_full(kb_, name));
      } else if (!kb_->update_macro((uint8_t) index, name, action)) {
        send_response(400, "text/plain", macro_refused(name));
      } else {
        send_response(200, "text/plain", "OK");
      }

    } else if (path == "macro_set") {
      // Add, or replace the one with this name: how a linked keyboard copies its
      // macros here. By name, so there is no index to have gone stale between
      // that keyboard reading this one's list and writing to it.
      std::string name = request->hasArg("name") ? request->arg("name").c_str() : "";
      std::string action = request->hasArg("action") ? request->arg("action").c_str() : "";
      if (name.empty() || action.empty()) {
        send_response(400, "text/plain", "name and action required");
      } else if (name.size() > 31 || action.size() > EspidfBleKeyboard::MAX_MACRO_LEN) {
        send_response(400, "text/plain", macro_len_text());
      } else if (name.find('|') != std::string::npos) {
        send_response(400, "text/plain", "Name cannot contain '|'");
      } else {
        const auto &macros = kb_->get_macros();
        int at = -1;
        for (size_t i = 0; i < macros.size() && at < 0; i++) {
          if (macros[i].name == name)
            at = (int) i;
        }
        if (!kb_->macro_text_fits(at, name.size(), action.size())) {
          send_response(409, "text/plain", macro_text_full(kb_, name));
        } else if (at < 0 && macros.size() >= EspidfBleKeyboard::MAX_MACROS) {
          send_response(400, "text/plain", "Max macros reached");
        } else if (at >= 0 ? kb_->update_macro((uint8_t) at, name, action) : kb_->add_macro(name, action)) {
          send_response(200, "text/plain", "OK");
        } else {
          send_response(400, "text/plain", macro_refused(name));
        }
      }

    } else if (path == "set_layout") {
      // The Keyboard card's picker: the active host's own layout.
      std::string id = request->hasArg("id") ? request->arg("id").c_str() : "";
      if (id.empty()) {
        send_response(400, "text/plain", "id required");
      } else if (get_layout_by_id(id.c_str()) == nullptr) {
        send_response(400, "text/plain", "Unknown layout");
      } else if (!kb_->set_slot_layout(kb_->active_host_slot(), id)) {
        send_response(400, "text/plain", "Could not save the layout to storage");
      } else {
        send_response(200, "text/plain", "OK");
      }

    } else if (path == "on_connect_set") {
      // What a host runs each time it connects. An empty action clears it.
      int slot = request->hasArg("slot") ? atoi(request->arg("slot").c_str()) : -1;
      std::string action = request->hasArg("action") ? request->arg("action").c_str() : "";
      if (slot < 0 || slot >= kb_->host_slots()) {
        send_response(400, "text/plain", "Invalid slot");
      } else if (action.size() > EspidfBleKeyboard::MAX_ACTION_LEN) {
        send_response(400, "text/plain", "Action max 255 chars");
      } else if (action.find_first_of("\r\n") != std::string::npos) {
        // Refused by the setter too, which could only call it a storage failure.
        send_response(400, "text/plain", "No line breaks — separate steps with |");
      } else if (!kb_->set_on_connect((uint8_t) slot, action)) {
        send_response(400, "text/plain", "Could not save the on-connect action to storage");
      } else {
        send_response(200, "text/plain", "OK");
      }

    } else if (path == "screen_keys_set") {
      const char *why = screen_keys_save(request, kb_);
      if (why != nullptr)
        send_response(strncmp(why, "Low on", 6) == 0 ? 409 : 400, "text/plain", why);
      else
        send_response(200, "text/plain", "OK");

    } else if (path == "screen_keys_delete") {
      const int slot = request->hasArg("slot") ? atoi(request->arg("slot").c_str()) : -1;
      const std::string name = request->hasArg("name") ? request->arg("name").c_str() : "";
      if (slot < 0 || slot >= kb_->host_slots())
        send_response(400, "text/plain", "Invalid slot");
      else if (!kb_->delete_screen_keys((uint8_t) slot, name))
        send_response(400, "text/plain", "No such screen keyboard, or it could not be removed");
      else
        send_response(200, "text/plain", "OK");

    } else if (path == "typing_set") {
      // A host's own typing pace, its way with characters its layout lacks, and
      // its layout. Any one left empty goes back to its default; a layout not
      // sent at all stays as it is.
      int slot = request->hasArg("slot") ? atoi(request->arg("slot").c_str()) : -1;
      const std::string delay_s = request->hasArg("delay") ? request->arg("delay").c_str() : "";
      const std::string method_s = request->hasArg("unicode") ? request->arg("unicode").c_str() : "";
      const bool has_layout = request->hasArg("layout");
      const std::string layout_s = has_layout ? request->arg("layout").c_str() : "";
      char *end = nullptr;
      const long delay = delay_s.empty() ? 0 : strtol(delay_s.c_str(), &end, 10);
      const uint8_t method =
          method_s.empty() ? (uint8_t) UNICODE_UNSET : EspidfBleKeyboard::unicode_input_from(method_s);
      if (slot < 0 || slot >= kb_->host_slots()) {
        send_response(400, "text/plain", "Invalid slot");
      } else if (!delay_s.empty() && (end == nullptr || *end != '\0' || delay < 2 || delay > 10000)) {
        send_response(400, "text/plain", "Typing speed is 2 to 10000 ms a character, or empty for the default");
      } else if (!method_s.empty() && method == UNICODE_UNSET) {
        send_response(400, "text/plain", "unicode is fold, windows or linux, or empty for the default");
      } else if (!layout_s.empty() && get_layout_by_id(layout_s.c_str()) == nullptr) {
        send_response(400, "text/plain", "Unknown layout");
      } else if (!kb_->set_slot_typing((uint8_t) slot, (uint16_t) delay, method) ||
                 (has_layout && !kb_->set_slot_layout((uint8_t) slot, layout_s))) {
        send_response(400, "text/plain", "Could not save the typing settings to storage");
      } else {
        send_response(200, "text/plain", "OK");
      }

    } else if (path == "override_set") {
      int slot = request->hasArg("slot") ? atoi(request->arg("slot").c_str()) : -1;
      std::string name = request->hasArg("name") ? request->arg("name").c_str() : "";
      std::string action = request->hasArg("action") ? request->arg("action").c_str() : "";
      if (slot < 0 || slot >= kb_->host_slots()) {
        send_response(400, "text/plain", "Invalid slot");
      } else if (!EspidfBleKeyboard::valid_override_name(name)) {
        send_response(400, "text/plain",
                      "Invalid action name: max 31 chars, no '=', '|' or spaces. Only named "
                      "actions can be overridden (e.g. record, play_pause, stop).");
      } else if (action.empty() || action.size() > 255) {
        send_response(400, "text/plain", "Action required, max 255 chars");
      } else if (action.find_first_of("\r\n") != std::string::npos) {
        send_response(400, "text/plain", "No line breaks — separate steps with |");
      } else if (label_refused(request)) {
        send_response(400, "text/plain", "A name is up to 31 characters, with no line breaks");
      } else {
        switch (kb_->set_override((uint8_t) slot, name, action)) {
          case EspidfBleKeyboard::OverrideSave::OK:
            if (apply_label(request, kb_, (uint8_t) slot, name))
              send_response(200, "text/plain", "OK");
            else
              send_response(400, "text/plain", "The Host Action is saved, but its name could not be stored");
            break;
          case EspidfBleKeyboard::OverrideSave::HOST_FULL:
            send_response(409, "text/plain",
                          "This host has " + std::to_string(EspidfBleKeyboard::MAX_OVERRIDES) +
                              " overrides, the most one host can hold. Delete one first.");
            break;
          case EspidfBleKeyboard::OverrideSave::TEXT_FULL:
            send_response(409, "text/plain",
                          "Overrides across all hosts are at their " +
                              std::to_string(EspidfBleKeyboard::MAX_OVERRIDE_TEXT) +
                              "-character limit, which keeps them from running the keyboard out of "
                              "memory. Delete or shorten one first.");
            break;
          case EspidfBleKeyboard::OverrideSave::WRITE_FAILED:
            send_response(400, "text/plain", "Could not save the override to storage");
            break;
          default:
            send_response(400, "text/plain", "Invalid override");
            break;
        }
      }

    } else if (path == "hidden_set") {
      // Replaces the whole set for one slot; an empty "names" clears it.
      int slot = request->hasArg("slot") ? atoi(request->arg("slot").c_str()) : -1;
      std::string names = request->hasArg("names") ? request->arg("names").c_str() : "";
      std::vector<std::string> list;
      size_t start = 0;
      while (start < names.size()) {
        size_t end = names.find(',', start);
        if (end == std::string::npos) end = names.size();
        std::string n = names.substr(start, end - start);
        start = end + 1;
        if (!n.empty()) list.push_back(n);
      }
      if (slot < 0 || slot >= kb_->host_slots()) {
        send_response(400, "text/plain", "Invalid slot");
      } else if (list.size() > EspidfBleKeyboard::MAX_HIDDEN) {
        // Built from the constant, not spelled out: these messages said "max 40"
        // for a while after the cap moved, which is worse than no number.
        std::string msg = "Too many hidden buttons (max " +
                          std::to_string(EspidfBleKeyboard::MAX_HIDDEN) + ")";
        send_response(400, "text/plain", msg);
      } else {
        const auto done = kb_->set_hidden((uint8_t) slot, list);
        send_response(done == EspidfBleKeyboard::SlotSave::OK ? 200 : 400, "text/plain",
                      slot_save_text(done, "Invalid button name in list"));
      }

    } else if (path == "repeat_set") {
      // Replaces the whole set for one slot. An empty "names" is a real setting
      // ("nothing repeats here"); "reset=1" is what returns the slot to the
      // page's built-in defaults.
      int slot = request->hasArg("slot") ? atoi(request->arg("slot").c_str()) : -1;
      // Via c_str() rather than comparing arg() directly: the return type differs
      // between the Async and esp-idf web server backends, .c_str() does not.
      bool reset = request->hasArg("reset") &&
                   std::string(request->arg("reset").c_str()) == "1";
      int delay = request->hasArg("delay") ? atoi(request->arg("delay").c_str()) : 400;
      int rate = request->hasArg("rate") ? atoi(request->arg("rate").c_str()) : 180;
      // Ceiling applied here, before the narrowing cast below: set_repeat() would
      // clamp too, but only after a value past 65535 had already wrapped into
      // something plausible-looking. The floor is left to set_repeat().
      if (delay > EspidfBleKeyboard::REPEAT_DELAY_MAX) delay = EspidfBleKeyboard::REPEAT_DELAY_MAX;
      if (rate > EspidfBleKeyboard::REPEAT_RATE_MAX) rate = EspidfBleKeyboard::REPEAT_RATE_MAX;
      std::string names = request->hasArg("names") ? request->arg("names").c_str() : "";
      std::vector<std::string> list;
      size_t start = 0;
      while (start < names.size()) {
        size_t end = names.find(',', start);
        if (end == std::string::npos) end = names.size();
        std::string n = names.substr(start, end - start);
        start = end + 1;
        if (!n.empty()) list.push_back(n);
      }
      // Resolved before the chain so the message can name the button; the setter
      // makes the same check but only reports pass/fail.
      std::string clash = (slot >= 0 && slot < kb_->host_slots())
                              ? kb_->hold_repeat_conflict((uint8_t) slot, list, false) : "";
      if (slot < 0 || slot >= kb_->host_slots()) {
        send_response(400, "text/plain", "Invalid slot");
      } else if (reset) {
        const auto done = kb_->clear_repeat((uint8_t) slot);
        send_response(done == EspidfBleKeyboard::SlotSave::OK ? 200 : 400, "text/plain", slot_save_text(done, "Invalid slot"));
      } else if (list.size() > EspidfBleKeyboard::MAX_REPEAT_BUTTONS) {
        std::string msg = "Too many repeat buttons (max " +
                          std::to_string(EspidfBleKeyboard::MAX_REPEAT_BUTTONS) + ")";
        send_response(400, "text/plain", msg);
      } else if (delay < 0 || rate < 0) {
        send_response(400, "text/plain", "Invalid timing");
      } else if (!clash.empty()) {
        std::string msg = "\"" + clash + "\" is set to hold on this host — untick it there first";
        send_response(400, "text/plain", msg);
      } else {
        const auto done = kb_->set_repeat((uint8_t) slot, (uint16_t) delay, (uint16_t) rate, list);
        send_response(done == EspidfBleKeyboard::SlotSave::OK ? 200 : 400, "text/plain",
                      slot_save_text(done, "Invalid button name in list"));
      }

    } else if (path == "hold_set") {
      // Replaces the whole press-and-hold set for one slot. Empty clears it.
      int slot = request->hasArg("slot") ? atoi(request->arg("slot").c_str()) : -1;
      std::string names = request->hasArg("names") ? request->arg("names").c_str() : "";
      std::vector<std::string> list;
      size_t start = 0;
      while (start < names.size()) {
        size_t end = names.find(',', start);
        if (end == std::string::npos) end = names.size();
        std::string n = names.substr(start, end - start);
        start = end + 1;
        if (!n.empty()) list.push_back(n);
      }
      std::string clash = (slot >= 0 && slot < kb_->host_slots())
                              ? kb_->hold_repeat_conflict((uint8_t) slot, list, true) : "";
      if (slot < 0 || slot >= kb_->host_slots()) {
        send_response(400, "text/plain", "Invalid slot");
      } else if (list.size() > EspidfBleKeyboard::MAX_HOLD) {
        std::string msg = "Too many hold buttons (max " +
                          std::to_string(EspidfBleKeyboard::MAX_HOLD) + ")";
        send_response(400, "text/plain", msg);
      } else if (!clash.empty()) {
        std::string msg = "\"" + clash + "\" is set to repeat on this host — untick it there first";
        send_response(400, "text/plain", msg);
      } else {
        const auto done = kb_->set_hold((uint8_t) slot, list);
        send_response(done == EspidfBleKeyboard::SlotSave::OK ? 200 : 400, "text/plain",
                      slot_save_text(done, "Invalid button name in list"));
      }

    } else if (path == "broadcast_set") {
      // Whether a slot advertises at all. Off makes it a remote page with no
      // radio behind it — see set_slot_broadcast() for what it does live.
      int slot = request->hasArg("slot") ? atoi(request->arg("slot").c_str()) : -1;
      bool on = request->hasArg("on") && std::string(request->arg("on").c_str()) == "1";
      if (slot < 0 || slot >= kb_->host_slots()) {
        send_response(400, "text/plain", "Invalid slot");
      } else {
        // The USB port's slot has no such choice, which a restore need not stop at.
        const bool kept = kb_->set_slot_broadcast((uint8_t) slot, on) != EspidfBleKeyboard::SlotSave::WRITE_FAILED;
        send_response(kept ? 200 : 400, "text/plain", kept ? "OK" : storage_refused("store the change"));
      }

    } else if (path == "presence_by") {
      // The IRK and MAC tick boxes: what a heard address may be matched to a host
      // by. Both off is allowed, and leaves every host unrecognised.
#ifdef USE_BLE_KB_PRESENCE
      auto on = [&](const char *name) {
        return request->hasArg(name) && std::string(request->arg(name).c_str()) == "1";
      };
      uint8_t by = 0;
      if (on("irk")) by |= EspidfBleKeyboard::PRESENCE_BY_IRK;
      if (on("mac")) by |= EspidfBleKeyboard::PRESENCE_BY_MAC;
      const bool kept = kb_->set_presence_by(by);
      send_response(kept ? 200 : 400, "text/plain", kept ? "OK" : storage_refused("store the change"));
#else
      send_response(400, "text/plain", "This firmware was built without presence_scan: true");
#endif

    } else if (path == "remote_style_set") {
      // Which style the web remote draws for one host. An empty id clears the
      // slot back to the default. The id is never interpreted here — see
      // set_remote_style() for why the firmware stays out of the layout.
      int slot = request->hasArg("slot") ? atoi(request->arg("slot").c_str()) : -1;
      std::string id = request->hasArg("id") ? request->arg("id").c_str() : "";
      if (slot < 0 || slot >= kb_->host_slots()) {
        send_response(400, "text/plain", "Invalid slot");
      } else {
        const auto done = kb_->set_remote_style((uint8_t) slot, id);
        send_response(done == EspidfBleKeyboard::SlotSave::OK ? 200 : 400, "text/plain",
                      slot_save_text(done, "Invalid style id (max 15 chars: a-z, 0-9, _)"));
      }

    } else if (path == "remote_tpl_chunk") {
      // One piece of a custom style upload. Chunked because the web server
      // takes 512 bytes of URL and an encoded style runs several times that;
      // seq=0 starts a fresh upload, so a failed one leaves nothing to clean up.
      int seq = request->hasArg("seq") ? atoi(request->arg("seq").c_str()) : -1;
      std::string data = request->hasArg("data") ? request->arg("data").c_str() : "";
      if (seq < 0 || seq > 65535) {
        send_response(400, "text/plain", "Invalid chunk number");
      } else if (!kb_->stage_template_chunk((uint16_t) seq, data)) {
        send_response(400, "text/plain", "Chunk rejected — start the upload again (styles are capped at " +
                                         std::to_string(EspidfBleKeyboard::MAX_TEMPLATE_LEN) + " characters)");
      } else {
        send_response(200, "text/plain", "OK");
      }

    } else if (path == "remote_tpl_save") {
      int index = request->hasArg("index") ? atoi(request->arg("index").c_str()) : -1;
      if (index < 0 || index >= EspidfBleKeyboard::MAX_CUSTOM_TEMPLATES) {
        send_response(400, "text/plain", "Invalid style slot");
      } else {
        switch (kb_->commit_template((uint8_t) index)) {
          case EspidfBleKeyboard::TplSave::OK:
            send_response(200, "text/plain", "OK");
            break;
          case EspidfBleKeyboard::TplSave::NOTHING_STAGED:
            send_response(400, "text/plain", "Nothing uploaded to save");
            break;
          case EspidfBleKeyboard::TplSave::WRITE_FAILED:
            send_response(400, "text/plain", "The keyboard could not store the style — its storage refused the write");
            break;
        }
      }

    } else if (path == "remote_tpl_delete") {
      int index = request->hasArg("index") ? atoi(request->arg("index").c_str()) : -1;
      if (index < 0 || index >= EspidfBleKeyboard::MAX_CUSTOM_TEMPLATES) {
        send_response(400, "text/plain", "Invalid style slot");
      } else {
        // Deliberately does not touch the hosts pointing at it: the page falls
        // back to the default for an id it can't resolve, so re-importing the
        // style under the same id puts every one of them back.
        // Logged, so a style that is gone can be told from one that could not be
        // sent, which logs "Styles (… B) deferred".
        if (kb_->get_custom_template_size((uint8_t) index) > 0)
          ESP_LOGI(TAG, "Deleted custom remote style %d", index);
        kb_->delete_template((uint8_t) index);
        send_response(200, "text/plain", "OK");
      }

    } else if (path == "icon_chunk") {
      // One piece of an icon upload, into the same staging buffer a style uses.
      int seq = request->hasArg("seq") ? atoi(request->arg("seq").c_str()) : -1;
      std::string data = request->hasArg("data") ? request->arg("data").c_str() : "";
      if (seq < 0 || seq > 65535) {
        send_response(400, "text/plain", "Invalid chunk number");
      } else if (!kb_->stage_icon_chunk((uint16_t) seq, data)) {
        send_response(400, "text/plain",
                      "Chunk rejected — start the upload again (icons are capped at 4200 characters)");
      } else {
        send_response(200, "text/plain", "OK");
      }

    } else if (path == "icon_save") {
      std::string name = request->hasArg("name") ? request->arg("name").c_str() : "";
      switch (kb_->commit_icon(name)) {
        case EspidfBleKeyboard::IconSave::OK:
          send_response(200, "text/plain", "OK");
          break;
        case EspidfBleKeyboard::IconSave::BAD_NAME:
          send_response(400, "text/plain", "Invalid icon name (max 15 chars: a-z, 0-9, _)");
          break;
        case EspidfBleKeyboard::IconSave::NOTHING_STAGED:
          send_response(400, "text/plain", "Nothing uploaded to save");
          break;
        case EspidfBleKeyboard::IconSave::FULL:
          send_response(409, "text/plain", "No room — the device holds 16 icons. Delete one first.");
          break;
        default:
          send_response(400, "text/plain", "Could not write the icon to storage");
          break;
      }

    } else if (path == "icon_delete") {
      // Like remote_tpl_delete, leaves the styles naming it alone: they fall back
      // to their text label, and importing an icon under the same name restores
      // every key that used it.
      std::string name = request->hasArg("name") ? request->arg("name").c_str() : "";
      if (!kb_->delete_icon(name)) {
        send_response(404, "text/plain", "No icon by that name");
      } else {
        send_response(200, "text/plain", "OK");
      }

#ifdef USE_BLE_KB_IR
    } else if (path == "ir_chunk") {
      // One piece of a pasted or restored code, into the buffer styles and icons use.
      int seq = request->hasArg("seq") ? atoi(request->arg("seq").c_str()) : -1;
      std::string data = request->hasArg("data") ? request->arg("data").c_str() : "";
      if (seq < 0 || seq > 65535) {
        send_response(400, "text/plain", "Invalid chunk number");
      } else if (!kb_->stage_ir_chunk((uint16_t) seq, data)) {
        send_response(400, "text/plain",
                      "Chunk rejected — start again (IR codes are capped at 4000 characters)");
      } else {
        send_response(200, "text/plain", "OK");
      }

    } else if (path == "ir_save") {
      std::string name = request->hasArg("name") ? request->arg("name").c_str() : "";
      switch (kb_->commit_ir_code(name)) {
        case EspidfBleKeyboard::IrSave::OK:
          send_response(200, "text/plain", "OK");
          break;
        case EspidfBleKeyboard::IrSave::BAD_NAME:
          send_response(400, "text/plain", "Invalid name (max 15 chars: a-z, 0-9, _)");
          break;
        case EspidfBleKeyboard::IrSave::BAD_CODE:
          send_response(400, "text/plain",
                        "Not a raw IR code: microseconds, marks and spaces taking turns from a mark");
          break;
        case EspidfBleKeyboard::IrSave::NOTHING_STAGED:
          send_response(400, "text/plain", "Nothing uploaded to save");
          break;
        case EspidfBleKeyboard::IrSave::FULL:
          send_response(409, "text/plain", "No room — the keyboard holds 32 IR codes. Delete one first.");
          break;
        default:
          send_response(400, "text/plain", "Could not write the IR code to storage");
          break;
      }

    } else if (path == "ir_delete") {
      std::string name = request->hasArg("name") ? request->arg("name").c_str() : "";
      if (!kb_->delete_ir_code(name)) {
        send_response(404, "text/plain", "No IR code by that name");
      } else {
        send_response(200, "text/plain", "OK");
      }

    } else if (path == "ir_learn") {
      // A name arms the receiver for the next code it hears; none cancels.
      std::string name = request->hasArg("name") ? request->arg("name").c_str() : "";
      if (!kb_->ir_learn(name)) {
        send_response(400, "text/plain",
                      kb_->has_ir_receiver() ? "Invalid name (max 15 chars: a-z, 0-9, _)"
                                             : "This keyboard has no ir_receiver: in its YAML");
      } else {
        send_response(200, "text/plain", "OK");
      }

#endif
    } else if (path == "goto_scale_slot") {
      // Restore calibration for any slot, not just the active one.
      int slot = request->hasArg("slot") ? atoi(request->arg("slot").c_str()) : -1;
      float x = request->hasArg("x") ? atof(request->arg("x").c_str()) : 0.0f;
      float y = request->hasArg("y") ? atof(request->arg("y").c_str()) : 0.0f;
      if (slot < 0 || slot >= kb_->host_slots()) {
        send_response(400, "text/plain", "Invalid slot");
      } else if (x < 0.05f || x > 20.0f || y < 0.05f || y > 20.0f) {
        send_response(400, "text/plain", "Scale must be 0.05-20.0");
      } else {
        const bool kept = kb_->set_saved_goto_scale((uint8_t) slot, x, y);
        send_response(kept ? 200 : 400, "text/plain", kept ? "OK" : storage_refused("store the calibration"));
      }

    } else if (path == "set_host_slot") {
      // Restores the slot -> address mapping only. BLE bonding keys live in the
      // stack's own NVS and cannot be exported, so a slot restored without a
      // surviving bond will advertise at a host that refuses encryption until
      // it is re-paired. The UI warns about this before calling here.
      int slot = request->hasArg("slot") ? atoi(request->arg("slot").c_str()) : -1;
      std::string addr_str = request->hasArg("addr") ? request->arg("addr").c_str() : "";
      int type = request->hasArg("type") ? atoi(request->arg("type").c_str()) : 0;
      unsigned int b[6];
      if (slot < 0 || slot >= kb_->host_slots()) {
        send_response(400, "text/plain", "Invalid slot");
      } else if (addr_str.size() != 17 ||
                 sscanf(addr_str.c_str(), "%02X:%02X:%02X:%02X:%02X:%02X",
                        &b[0], &b[1], &b[2], &b[3], &b[4], &b[5]) != 6) {
        send_response(400, "text/plain", "addr must be AA:BB:CC:DD:EE:FF");
      } else if (type < 0 || type > 3) {
        send_response(400, "text/plain", "Invalid address type");
      } else {
        esp_bd_addr_t addr;
        for (int i = 0; i < 6; i++) addr[i] = (uint8_t) b[i];
        if (!kb_->restore_host_slot((uint8_t) slot, addr, (esp_ble_addr_type_t) type))
          send_response(400, "text/plain", storage_refused("store the host"));
        else
          send_response(200, "text/plain", kb_->host_slot_bonded((uint8_t) slot) ? "OK" : "OK-NOBOND");
      }

    } else if (path == "override_clear") {
      int slot = request->hasArg("slot") ? atoi(request->arg("slot").c_str()) : -1;
      std::string name = request->hasArg("name") ? request->arg("name").c_str() : "";
      if (slot < 0 || slot >= kb_->host_slots() || name.empty()) {
        send_response(400, "text/plain", "slot and name required");
      } else {
        switch (kb_->clear_override((uint8_t) slot, name)) {
          case EspidfBleKeyboard::OverrideSave::OK:
            drop_label(kb_, (uint8_t) slot, name);
            send_response(200, "text/plain", "OK");
            break;
          case EspidfBleKeyboard::OverrideSave::WRITE_FAILED:
            send_response(400, "text/plain", storage_refused("delete \"" + name + "\""));
            break;
          default:
            send_response(404, "text/plain", "No saved override with that name");
        }
      }

    } else if (path == "macro_delete") {
      int index = request->hasArg("index") ? atoi(request->arg("index").c_str()) : -1;
      if (index < 0) {
        send_response(400, "text/plain", "index required");
      } else if ((size_t) index >= kb_->get_macros().size()) {
        send_response(404, "text/plain", "Invalid index");
      } else if (!kb_->delete_macro((uint8_t) index)) {
        send_response(400, "text/plain", "The keyboard could not delete the macro — its storage refused the write");
      } else {
        send_response(200, "text/plain", "OK");
      }

    } else {
      send_response(404, "text/plain", "Unknown endpoint");
    }
  }

 protected:
  EspidfBleKeyboard *kb_;
};

// ── Setup ──────────────────────────────────────────────────────────

// The running firmware's size and the partition it runs from — the figure a build
// prints as "Flash" — and the flash chip's real size, from its ID, beside the size
// the firmware was built for: a board whose YAML names less flash than it has
// leaves the rest unused, which only the chip can say. Read once here, on the main
// task — none of it changes while the firmware runs, walking the image's headers
// takes more stack than the web task has to spare, and an OTA under way unloads
// the partition table. Each is left at 0 when it cannot be read, and /memory then
// leaves it out.
static void read_flash_sizes() {
  uint32_t chip = 0, set = 0;
  if (esp_flash_get_physical_size(esp_flash_default_chip, &chip) == ESP_OK &&
      esp_flash_get_size(esp_flash_default_chip, &set) == ESP_OK) {
    flash_chip = chip;
    flash_set = set;
  }
  const esp_partition_t *part = esp_ota_get_running_partition();
  if (part == nullptr)
    return;
  esp_partition_pos_t pos{.offset = part->address, .size = part->size};
  esp_image_metadata_t meta{};
  if (esp_image_get_metadata(&pos, &meta) != ESP_OK || meta.image_len == 0 || meta.image_len > part->size)
    return;
  fw_used = meta.image_len;
  fw_total = part->size;
}

void BleKeyboardWebControl::setup() {
  read_flash_sizes();
  auto *handler = new BleKbWebHandler(this->keyboard_);
  this->base_->add_handler(handler);
  ESP_LOGI(TAG, "Web control registered at /ble_keyboard");
}

}  // namespace espidf_ble_keyboard
}  // namespace esphome

#endif  // USE_BLE_KEYBOARD_WEB_CONTROL



