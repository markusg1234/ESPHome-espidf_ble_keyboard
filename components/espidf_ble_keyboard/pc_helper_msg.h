#pragma once
// The PC Helper's datagrams (pc_helper.cpp, docs/pc_helper.bat), without
// sockets, HMAC or ESPHome, so the rules can be tested on a PC
// (local/pc-helper-host). One datagram is
//
//   v=1;s=<slot>;n=<counter>[;c=x,y][;q=ms][;k=mark][;m=x,y,w,h,p|…][;vol=0-100][;mute=0|1][;app=name];h=<32 hex>
//
// h is the first 16 bytes of HMAC-SHA256(key, everything before ";h="). n rises
// with every datagram a helper sends (milliseconds since 1970), which is
// what turns a replayed one away. A field left out leaves that reading as it was;
// the helper sends all of them every 2 s anyway. q is how long the cursor had been
// still when it was read, and k answers the keyboard's "m <mark>": a reading taken
// after the keyboard asked, which is how a goto knows the cursor has landed.
//
// pr=1 says its $Clicks is on. A datagram answering the keyboard's pc_click adds
// r=<the click>;did=<what it did>;what=<the window>. The click itself goes the
// other way, signed the same way, and starts p=1 so it never reads as one of these:
//
//   p=1;n=<the helper's counter, echoed>;r=<click>;x=<x>;y=<y>;w=click|look[;a=<app>];h=<32 hex>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace esphome {
namespace espidf_ble_keyboard {

static const uint8_t PC_HELPER_MAX_MONITORS = 6;
static const size_t PC_HELPER_APP_LEN = 32;
static const size_t PC_HELPER_DID_LEN = 15;
static const size_t PC_HELPER_WHAT_LEN = 48;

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
  bool has_quiet{false};
  uint32_t quiet{0};  // ms the cursor had been still when read
  uint32_t mark{0};   // the keyboard's mark this reading answers, 0 for none
  int8_t presses{-1};  // pr=: 1 when it takes pc_click, 0 when not, -1 unsaid
  uint32_t press{0};   // r=: the keyboard's pc_click this answers, 0 for none
  char did[PC_HELPER_DID_LEN + 1]{};    // a-z and -: clicked, none, can-click, …
  char what[PC_HELPER_WHAT_LEN + 1]{};  // the window: its app and class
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
    } else if (klen == 1 && *p == 'q') {
      if (!pc_helper_int(v, stop, n[0]) || n[0] < 0 || n[0] > 86400000) return false;
      out.quiet = (uint32_t) n[0];
      out.has_quiet = true;
    } else if (klen == 1 && *p == 'k') {
      if (!pc_helper_int(v, stop, n[0]) || n[0] < 1 || n[0] > 4294967295LL) return false;
      out.mark = (uint32_t) n[0];
    } else if (klen == 2 && memcmp(p, "pr", 2) == 0) {
      if (!pc_helper_int(v, stop, n[0]) || (n[0] != 0 && n[0] != 1)) return false;
      out.presses = (int8_t) n[0];
    } else if (klen == 1 && *p == 'r') {
      if (!pc_helper_int(v, stop, n[0]) || n[0] < 1 || n[0] > 4294967295LL) return false;
      out.press = (uint32_t) n[0];
    } else if (klen == 3 && memcmp(p, "did", 3) == 0) {
      const size_t dlen = stop - v;
      if (dlen == 0 || dlen > PC_HELPER_DID_LEN) return false;
      for (size_t i = 0; i < dlen; i++) {
        if (!((v[i] >= 'a' && v[i] <= 'z') || v[i] == '-')) return false;
        out.did[i] = v[i];
      }
      out.did[dlen] = '\0';
    } else if (klen == 4 && memcmp(p, "what", 4) == 0) {
      // Shown on the page and in the log as it is, so nothing that could end a
      // field, a JSON string or an HTML attribute.
      const size_t wlen = stop - v;
      if (wlen > PC_HELPER_WHAT_LEN) return false;
      for (size_t i = 0; i < wlen; i++) {
        const char c = v[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '.' ||
              c == '_' || c == '\'' || c == '-'))
          return false;
        out.what[i] = c;
      }
      out.what[wlen] = '\0';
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

// ── pc_click ──

// What follows "pc_click:": <x>:<y>, then any of look, a host slot 0-9 and an
// app's process name (as pc_app has it: a-z, 0-9, . _ -, at most 32, any case,
// returned in lower case into `app`), in any order. False for anything else.
inline bool pc_helper_press_args(const char *s, int32_t &x, int32_t &y, bool &look, int &slot, char *app,
                                 size_t app_size) {
  look = false;
  slot = -1;
  if (app_size == 0) return false;
  app[0] = '\0';
  int64_t v[2];
  const char *p = s;
  for (int i = 0; i < 2; i++) {
    while (*p == ' ') p++;
    const char *colon = strchr(p, ':');
    const char *stop = colon ? colon : p + strlen(p);
    const char *e = stop;
    while (e > p && e[-1] == ' ') e--;
    if (!pc_helper_int(p, e, v[i]) || v[i] < -32768 || v[i] > 32767) return false;
    if (i == 1 && !colon) {
      p = stop;
      break;
    }
    if (!colon) return false;
    p = colon + 1;
  }
  x = (int32_t) v[0];
  y = (int32_t) v[1];
  while (*p) {
    while (*p == ' ') p++;
    const char *colon = strchr(p, ':');
    const char *stop = colon ? colon : p + strlen(p);
    const char *e = stop;
    while (e > p && e[-1] == ' ') e--;
    const size_t len = (size_t) (e - p);
    bool digits = len > 0;
    for (const char *q = p; q < e; q++) digits = digits && *q >= '0' && *q <= '9';
    int64_t n;
    if (len == 4 && memcmp(p, "look", 4) == 0) {
      if (look) return false;
      look = true;
    } else if (digits) {
      if (slot >= 0 || !pc_helper_int(p, e, n) || n > 9) return false;
      slot = (int) n;
    } else {
      if (app[0] || len == 0 || len > PC_HELPER_APP_LEN || len + 1 > app_size) return false;
      for (size_t k = 0; k < len; k++) {
        char c = p[k];
        if (c >= 'A' && c <= 'Z') c = (char) (c - 'A' + 'a');
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-')) return false;
        app[k] = c;
      }
      app[len] = '\0';
    }
    if (!colon) break;
    p = colon + 1;
  }
  return true;
}

// The click's text before its signature. Its length, or 0 when it doesn't fit.
inline size_t pc_helper_press_body(char *buf, size_t size, uint64_t echo, uint32_t press, int32_t x, int32_t y,
                                   bool look, const char *app) {
  const int k = snprintf(buf, size, "p=1;n=%llu;r=%u;x=%d;y=%d;w=%s%s%s", (unsigned long long) echo,
                         (unsigned) press, (int) x, (int) y, look ? "look" : "click", app[0] ? ";a=" : "", app);
  return k > 0 && (size_t) k < size ? (size_t) k : 0;
}

// The answer in words, for the log and the page: "clicked vlc Qt5QWindowIcon",
// "would click …", "nothing to click: no vlc window there".
inline void pc_helper_press_text(char *out, size_t size, const char *did, const char *what) {
  const char *sep = what[0] ? " " : "";
  if (strcmp(did, "none") == 0)
    snprintf(out, size, "nothing to click%s%s", what[0] ? ": " : "", what);
  else if (strcmp(did, "failed") == 0)
    snprintf(out, size, "could not click%s%s", sep, what);
  else if (strncmp(did, "can-", 4) == 0)
    snprintf(out, size, "would %s%s%s", did + 4, sep, what);
  else
    snprintf(out, size, "%s%s%s", did, sep, what);
}

// ── A goto's route ──
// With the cursor's real place known, a goto goes straight there rather than by
// the desktop's corner. Windows stops a pointer at a monitor's edge with no
// monitor beyond it, so every report of the way must land on a monitor.

inline bool pc_helper_on_screen(const PcHelperMonitor *mon, uint8_t n, int32_t x, int32_t y) {
  for (uint8_t i = 0; i < n; i++) {
    if (x >= mon[i].x && x < mon[i].x + mon[i].w && y >= mon[i].y && y < mon[i].y + mon[i].h) return true;
  }
  return false;
}

// Reports a straight run of `cx`, `cy` mouse counts takes, at most 127 a report.
inline int32_t pc_helper_run_steps(int32_t cx, int32_t cy) {
  const int32_t ax = cx < 0 ? -cx : cx, ay = cy < 0 ? -cy : cy;
  return ((ax > ay ? ax : ay) + 126) / 127;
}

// How far report `i` of `steps` has taken a run of `c` counts, rounded as it goes,
// so the run keeps to its line and no report moves more than 127.
inline int32_t pc_helper_run_at(int32_t c, int32_t steps, int32_t i) {
  const int64_t a = (int64_t) c * i;
  const int64_t r = ((a < 0 ? -a : a) * 2 + steps) / ((int64_t) steps * 2);
  return (int32_t) (a < 0 ? -r : r);
}

inline int32_t pc_helper_round(float f) { return (int32_t) (f < 0 ? f - 0.5f : f + 0.5f); }

// Whether every report of a run of (cx, cy) counts from pixel (x, y) lands on a
// monitor, its counts turned back into pixels with the goto scale (sx, sy).
inline bool pc_helper_run_ok(const PcHelperMonitor *mon, uint8_t n, int32_t x, int32_t y, int32_t cx, int32_t cy,
                             float sx, float sy) {
  const int32_t steps = pc_helper_run_steps(cx, cy);
  for (int32_t i = 1; i <= steps; i++) {
    const int32_t px = x + pc_helper_round((float) pc_helper_run_at(cx, steps, i) / sx);
    const int32_t py = y + pc_helper_round((float) pc_helper_run_at(cy, steps, i) / sy);
    if (!pc_helper_on_screen(mon, n, px, py)) return false;
  }
  return true;
}

struct PcHelperRun {
  int32_t cx, cy;  // mouse counts
};

// The way from pixel (x0, y0) to (x1, y1): one straight run, else X then Y, else Y
// then X, the first whose every report lands on a monitor. Returns how many runs
// `out` holds; 0 when none does, or either end is off the monitors.
inline uint8_t pc_helper_route(const PcHelperMonitor *mon, uint8_t n, int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                               float sx, float sy, PcHelperRun out[2]) {
  if (n == 0 || sx <= 0 || sy <= 0 || !pc_helper_on_screen(mon, n, x0, y0) || !pc_helper_on_screen(mon, n, x1, y1))
    return 0;
  const int32_t cx = pc_helper_round((float) (x1 - x0) * sx), cy = pc_helper_round((float) (y1 - y0) * sy);
  if (pc_helper_run_ok(mon, n, x0, y0, cx, cy, sx, sy)) {
    out[0] = {cx, cy};
    return 1;
  }
  if (pc_helper_run_ok(mon, n, x0, y0, cx, 0, sx, sy) && pc_helper_run_ok(mon, n, x1, y0, 0, cy, sx, sy)) {
    out[0] = {cx, 0};
    out[1] = {0, cy};
    return 2;
  }
  if (pc_helper_run_ok(mon, n, x0, y0, 0, cy, sx, sy) && pc_helper_run_ok(mon, n, x0, y1, cx, 0, sx, sy)) {
    out[0] = {0, cy};
    out[1] = {cx, 0};
    return 2;
  }
  return 0;
}

}  // namespace espidf_ble_keyboard
}  // namespace esphome
