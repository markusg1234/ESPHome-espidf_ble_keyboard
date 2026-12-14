#pragma once
// The PC Helper's datagrams (pc_helper.cpp, docs/pc_helper.bat), without
// sockets, HMAC or ESPHome, so the rules can be tested on a PC
// (local/pc-helper-host). One datagram is
//
//   v=1;s=<slot>;n=<counter>[;c=x,y][;m=x,y,w,h,p|…][;vol=0-100][;mute=0|1][;app=name];h=<32 hex>
//
// h is the first 16 bytes of HMAC-SHA256(key, everything before ";h="). n rises
// with every datagram a helper sends (milliseconds since 1970), which is
// what turns a replayed one away. A field left out leaves that reading as it was;
// the helper sends all of them every 2 s anyway.

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace esphome {
namespace espidf_ble_keyboard {

static const uint8_t PC_HELPER_MAX_MONITORS = 6;
static const size_t PC_HELPER_APP_LEN = 32;

struct PcHelperMonitor {
  int16_t x, y, w, h;  // Windows virtual-desktop pixels, the primary's top-left at 0,0
  bool primary;
};

struct PcHelperMsg {
  uint8_t slot{0};
  uint64_t counter{0};
  bool has_cursor{false};
  int32_t cx{0}, cy{0};
  bool has_monitors{false};
  uint8_t monitors{0};
  PcHelperMonitor mon[PC_HELPER_MAX_MONITORS]{};
  int16_t volume{-1};  // -1 when the datagram carries none
  int8_t mute{-1};
  bool has_app{false};
  char app[PC_HELPER_APP_LEN + 1]{};
};

// Splits off the signature: `signed_len` is how much of `msg` it covers, `mac`
// its 16 bytes. False when there is none, or it isn't 32 hex digits at the end.
inline bool pc_helper_split(const char *msg, size_t len, size_t &signed_len, uint8_t mac[16]) {
  if (len < 4 + 32) return false;
  const size_t at = len - 32;
  if (memcmp(msg + at - 3, ";h=", 3) != 0) return false;
  for (size_t i = 0; i < 16; i++) {
    uint8_t b = 0;
    for (size_t k = 0; k < 2; k++) {
      const char c = msg[at + i * 2 + k];
      const int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10
                  : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
      if (v < 0) return false;
      b = (uint8_t) (b * 16 + v);
    }
    mac[i] = b;
  }
  signed_len = at - 3;
  return true;
}

// A whole decimal number from [p, end), optionally negative.
inline bool pc_helper_int(const char *p, const char *end, int64_t &out) {
  bool neg = false;
  if (p < end && *p == '-') {
    neg = true;
    p++;
  }
  if (p >= end) return false;
  int64_t v = 0;
  for (; p < end; p++) {
    if (*p < '0' || *p > '9') return false;
    v = v * 10 + (*p - '0');
    if (v > 100000000000000LL) return false;  // past any field's reach, so no overflow
  }
  out = neg ? -v : v;
  return true;
}

// Exactly `want` comma-separated whole numbers from [p, end).
inline bool pc_helper_ints(const char *p, const char *end, int64_t *out, size_t want) {
  for (size_t got = 0; got < want; got++) {
    const char *comma = (const char *) memchr(p, ',', end - p);
    const bool last = got + 1 == want;
    if (last ? comma != nullptr : comma == nullptr) return false;  // too many, or too few
    const char *stop = last ? end : comma;
    if (!pc_helper_int(p, stop, out[got])) return false;
    p = stop + 1;
  }
  return true;
}

// The signed part's fields. False for anything but version 1, a slot past 9, no
// counter, or a field that doesn't read: a datagram is taken whole or not at all.
inline bool pc_helper_parse(const char *msg, size_t len, PcHelperMsg &out) {
  out = PcHelperMsg();
  bool have_v = false, have_s = false, have_n = false;
  const char *p = msg, *end = msg + len;
  while (p < end) {
    const char *semi = (const char *) memchr(p, ';', end - p);
    const char *stop = semi ? semi : end;
    const char *eq = (const char *) memchr(p, '=', stop - p);
    if (!eq) return false;
    const size_t klen = eq - p;
    const char *v = eq + 1;
    int64_t n[5];
    if (klen == 1 && *p == 'v') {
      if (!pc_helper_int(v, stop, n[0]) || n[0] != 1) return false;
      have_v = true;
    } else if (klen == 1 && *p == 's') {
      if (!pc_helper_int(v, stop, n[0]) || n[0] < 0 || n[0] > 9) return false;
      out.slot = (uint8_t) n[0];
      have_s = true;
    } else if (klen == 1 && *p == 'n') {
      if (!pc_helper_int(v, stop, n[0]) || n[0] <= 0) return false;
      out.counter = (uint64_t) n[0];
      have_n = true;
    } else if (klen == 1 && *p == 'c') {
      if (!pc_helper_ints(v, stop, n, 2) || n[0] < -32768 || n[0] > 32767 || n[1] < -32768 || n[1] > 32767)
        return false;
      out.cx = (int32_t) n[0];
      out.cy = (int32_t) n[1];
      out.has_cursor = true;
    } else if (klen == 1 && *p == 'm') {
      const char *q = v;
      out.monitors = 0;
      while (q < stop) {
        const char *bar = (const char *) memchr(q, '|', stop - q);
        const char *qs = bar ? bar : stop;
        if (out.monitors >= PC_HELPER_MAX_MONITORS || !pc_helper_ints(q, qs, n, 5)) return false;
        if (n[2] <= 0 || n[3] <= 0 || n[0] < -32768 || n[0] > 32767 || n[1] < -32768 || n[1] > 32767 ||
            n[2] > 32767 || n[3] > 32767 || (n[4] != 0 && n[4] != 1))
          return false;
        out.mon[out.monitors++] = {(int16_t) n[0], (int16_t) n[1], (int16_t) n[2], (int16_t) n[3], n[4] == 1};
        if (!bar) break;
        q = bar + 1;
      }
      out.has_monitors = true;
    } else if (klen == 3 && memcmp(p, "vol", 3) == 0) {
      if (!pc_helper_int(v, stop, n[0]) || n[0] < 0 || n[0] > 100) return false;
      out.volume = (int16_t) n[0];
    } else if (klen == 4 && memcmp(p, "mute", 4) == 0) {
      if (!pc_helper_int(v, stop, n[0]) || (n[0] != 0 && n[0] != 1)) return false;
      out.mute = (int8_t) n[0];
    } else if (klen == 3 && memcmp(p, "app", 3) == 0) {
      // A process name, lowercase: what if:pc_app=… compares and a panel shows.
      const size_t alen = stop - v;
      if (alen > PC_HELPER_APP_LEN) return false;
      for (size_t i = 0; i < alen; i++) {
        char c = v[i];
        if (c >= 'A' && c <= 'Z') c = (char) (c - 'A' + 'a');
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-')) return false;
        out.app[i] = c;
      }
      out.app[alen] = '\0';
      out.has_app = true;
    }
    // Any other field is a later helper's, and is skipped.
    if (!semi) break;
    p = semi + 1;
  }
  return have_v && have_s && have_n;
}

// pc_app=<name>[,<name>…]: true when `app` is one of the names, whatever their case.
inline bool pc_helper_app_matches(const char *app, const char *list) {
  if (!app[0]) return false;
  const size_t alen = strlen(app);
  const char *p = list;
  while (*p) {
    const char *comma = strchr(p, ',');
    const size_t n = comma ? (size_t) (comma - p) : strlen(p);
    if (n == alen) {
      size_t i = 0;
      for (; i < n; i++) {
        char c = p[i];
        if (c >= 'A' && c <= 'Z') c = (char) (c - 'A' + 'a');
        if (c != app[i]) break;
      }
      if (i == n) return true;
    }
    if (!comma) break;
    p = comma + 1;
  }
  return false;
}

}  // namespace espidf_ble_keyboard
}  // namespace esphome
