#pragma once
// The way mouse_goto takes across a PC's monitors (goto_by_monitors_, pc_helper.cpp),
// without ESPHome or Bluetooth, so it can be tested on a PC (local/pc-helper-host,
// local/firmware-host/goto.sh).
//
// Windows lets the cursor onto the next monitor only where the two touch, and not
// within 6 pixels of a monitor's corner. A move that meets an edge anywhere else
// stays there, whatever it is sent after that. So a way here is a list of points,
// each straight along one axis from the one before, that goes from monitor to
// monitor only where they meet and clear of the corners.

#include <cstdint>

namespace esphome {
namespace espidf_ble_keyboard {

struct GotoScreen {
  int16_t x, y, w, h;  // Windows virtual-desktop pixels, the primary's top-left at 0,0
  bool primary;
};

struct GotoPoint {
  int32_t x, y;
};

static const uint8_t GOTO_MAX_SCREENS = 16;
static const uint8_t GOTO_MAX_POINTS = 2 * GOTO_MAX_SCREENS;
// Monitors this close count as touching: some tools that list them leave a few
// pixels between two that do.
static const int32_t GOTO_GAP = 40;
// How far from a corner the cursor may cross, and the least where two monitors share
// little. A way that turns to reach a crossing aims this much further in, so ending a bit
// short of it is near enough.
static const int32_t GOTO_CLEAR = 16;
static const int32_t GOTO_CLEAR_LEAST = 8;
static const int32_t GOTO_AIM = 40;

inline int32_t goto_min(int32_t a, int32_t b) { return a < b ? a : b; }
inline int32_t goto_max(int32_t a, int32_t b) { return a > b ? a : b; }
inline int32_t goto_within(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline int32_t goto_abs(int32_t v) { return v < 0 ? -v : v; }

// The monitor a pixel is on, or -1.
inline int goto_screen_at(const GotoScreen *s, uint8_t n, int32_t x, int32_t y) {
  for (uint8_t i = 0; i < n; i++) {
    if (x >= s[i].x && x < s[i].x + s[i].w && y >= s[i].y && y < s[i].y + s[i].h) return i;
  }
  return -1;
}

// How much further than `p` a cursor going (dx, dy) could go and stay on its monitor.
inline GotoPoint goto_room(const GotoScreen *s, uint8_t n, GotoPoint p, int32_t dx, int32_t dy) {
  const int at = goto_screen_at(s, n, p.x, p.y);
  if (at < 0) return {32767, 32767};
  const GotoScreen &m = s[at];
  return {dx < 0 ? p.x - m.x : m.x + m.w - 1 - p.x, dy < 0 ? p.y - m.y : m.y + m.h - 1 - p.y};
}

// Where two monitors meet. Side by side, the cursor crosses along X, on one of the
// rows lo to hi; one above the other, along Y, on one of the columns lo to hi.
struct GotoDoor {
  bool sideways;
  int32_t lo, hi;
};

inline bool goto_door(const GotoScreen &a, const GotoScreen &b, GotoDoor &d) {
  const int32_t left = goto_max(a.x, b.x), top = goto_max(a.y, b.y);
  // How many columns and rows they share; below 0, how far apart they are.
  const int32_t cols = goto_min(a.x + a.w, b.x + b.w) - left, rows = goto_min(a.y + a.h, b.y + b.h) - top;
  if (cols >= -GOTO_GAP && cols <= GOTO_GAP && rows > 2 * GOTO_CLEAR_LEAST) {
    d = {true, top, top + rows - 1};
  } else if (rows >= -GOTO_GAP && rows <= GOTO_GAP && cols > 2 * GOTO_CLEAR_LEAST) {
    d = {false, left, left + cols - 1};
  } else {
    return false;
  }
  const int32_t clear = goto_within((d.hi - d.lo + 1) / 4, GOTO_CLEAR_LEAST, GOTO_CLEAR);
  d.lo += clear;
  d.hi -= clear;
  return true;
}

// Whether a straight line keeps to the monitors, crossing only where it may.
inline bool goto_clear(const GotoScreen *s, uint8_t n, GotoPoint a, GotoPoint b) {
  int at = goto_screen_at(s, n, a.x, a.y);
  const int end = goto_screen_at(s, n, b.x, b.y);
  if (at < 0 || end < 0) return false;
  const int64_t dx = b.x - a.x, dy = b.y - a.y;
  for (uint8_t crossed = 0; at != end; crossed++) {
    if (crossed == n) return false;
    const GotoScreen &m = s[at];
    int next = -1;
    for (uint8_t i = 0; i < n && next < 0; i++) {
      GotoDoor d;
      if (i == at || !goto_door(m, s[i], d)) continue;
      const GotoScreen &o = s[i];
      // The edge it leaves by and the one it comes in by, along the way it crosses.
      const bool up = d.sideways ? o.x > m.x : o.y > m.y;  // toward the higher numbers
      const int64_t along = d.sideways ? dx : dy, off = d.sideways ? dy : dx;
      if (up ? along <= 0 : along >= 0) continue;
      const int32_t from = d.sideways ? a.x : a.y, to = d.sideways ? b.x : b.y;
      const int32_t out = d.sideways ? (up ? m.x + m.w : m.x) : (up ? m.y + m.h : m.y);
      const int32_t in = d.sideways ? (up ? o.x : o.x + o.w) : (up ? o.y : o.y + o.h);
      if (up ? to < out : to >= out) continue;  // it ends before that edge
      // Where it meets them. A cursor goes in whole counts, up to four pixels each, so one
      // that all but follows the edge may cross it a good way further along.
      const int32_t start = d.sideways ? a.y : a.x;
      const int64_t p = start + off * (out - from) / along, q = start + off * (in - from) / along;
      const int64_t slack = 4 * (int64_t) goto_abs((int32_t) off) / goto_abs((int32_t) along);
      if ((p < q ? p : q) - slack >= d.lo && (p < q ? q : p) + slack <= d.hi) next = i;
    }
    if (next < 0) return false;
    at = next;
  }
  return true;
}

// The monitors from one to another, the fewest there are, both ends included; 0
// when they aren't joined. Ones that share next to nothing are used only if nothing
// wider leads there.
inline uint8_t goto_screens(const GotoScreen *s, uint8_t n, int from, int to, uint8_t path[GOTO_MAX_SCREENS]) {
  for (int32_t least = GOTO_AIM; least >= 0; least -= GOTO_AIM) {
    int8_t next[GOTO_MAX_SCREENS];  // the one after it on the way; -1 where none is known
    uint8_t queue[GOTO_MAX_SCREENS], head = 0, tail = 0;
    for (uint8_t i = 0; i < n; i++) next[i] = -1;
    next[to] = (int8_t) to;
    queue[tail++] = (uint8_t) to;
    while (head < tail && next[from] < 0) {
      const uint8_t at = queue[head++];
      for (uint8_t i = 0; i < n; i++) {
        GotoDoor d;
        if (next[i] >= 0 || !goto_door(s[at], s[i], d) || d.hi - d.lo < least) continue;
        next[i] = (int8_t) at;
        queue[tail++] = i;
      }
    }
    if (next[from] < 0) continue;
    uint8_t k = 0;
    for (int at = from; k < n; at = next[at]) {
      path[k++] = (uint8_t) at;
      if (at == to) return k;
    }
  }
  return 0;
}

// The way from `a` to `b`: the points to go through, `b` the last. 0 when either is
// on no monitor, or nothing joins their monitors.
//
// `direct` is for a move that is told where it got to: straight there if the line is
// clear, else crossing as near to either end as it may, with as few turns as it takes.
// Without it every crossing is in the middle of where the monitors meet, for a move
// that can't see how far out it is.
inline uint8_t goto_way(const GotoScreen *s, uint8_t n, GotoPoint a, GotoPoint b, bool direct,
                        GotoPoint out[GOTO_MAX_POINTS]) {
  if (n > GOTO_MAX_SCREENS) return 0;
  const int from = goto_screen_at(s, n, a.x, a.y), to = goto_screen_at(s, n, b.x, b.y);
  if (from < 0 || to < 0) return 0;
  if (direct && goto_clear(s, n, a, b)) {
    out[0] = b;
    return 1;
  }
  uint8_t path[GOTO_MAX_SCREENS];
  const uint8_t k = goto_screens(s, n, from, to, path);
  if (k == 0) return 0;

  // The crossings, those that one straight line can go through taken together.
  struct Line {
    bool sideways, up;  // up: toward the higher numbers
    int32_t at;         // the row it is on, or the column
    uint8_t last;       // the monitor it leads to
  } line[GOTO_MAX_SCREENS];
  uint8_t lines = 0;
  for (uint8_t i = 0; i + 1 < k;) {
    GotoDoor d, e;
    goto_door(s[path[i]], s[path[i + 1]], d);
    uint8_t j = i + 1;
    for (; j + 1 < k && goto_door(s[path[j]], s[path[j + 1]], e) && e.sideways == d.sideways; j++) {
      const int32_t lo = goto_max(d.lo, e.lo), hi = goto_min(d.hi, e.hi);
      if (lo > hi) break;
      d.lo = lo;
      d.hi = hi;
    }
    int32_t at = (d.lo + d.hi) / 2;
    if (direct) {
      const int32_t in = goto_min(GOTO_AIM, (d.hi - d.lo) / 3), lo = d.lo + in, hi = d.hi - in;
      const bool first = i == 0, last = j + 1 == k;
      const int32_t here = d.sideways ? a.y : a.x, there = d.sideways ? b.y : b.x;
      if (last && (!first || (there >= lo && there <= hi) || here < d.lo || here > d.hi)) {
        at = goto_within(there, lo, hi);
      } else if (first) {
        at = here >= d.lo && here <= d.hi ? here : goto_within(here, lo, hi);
      }
    }
    const GotoScreen &m = s[path[i]], &o = s[path[j]];
    line[lines++] = {d.sideways, d.sideways ? o.x > m.x : o.y > m.y, at, path[j]};
    i = j;
  }

  GotoPoint p = a;
  uint8_t count = 0;
  auto go = [&](bool sideways, int32_t to_v) {
    int32_t &v = sideways ? p.x : p.y;
    if (v == to_v || count == GOTO_MAX_POINTS) return;
    v = to_v;
    out[count++] = p;
  };
  for (uint8_t i = 0; i < lines; i++) {
    const Line &l = line[i];
    const GotoScreen &m = s[l.last];
    const int32_t lo = l.sideways ? m.x : m.y, len = l.sideways ? m.w : m.h;
    // Onto the line, then along it: level with the target on the last one, though well
    // over the edge it came in by; else to where the next one starts, or to the middle of
    // the monitor when that runs the same way further over.
    go(!l.sideways, l.at);
    if (i + 1 == lines) {
      const int32_t in = goto_min(GOTO_AIM, len / 3), v = l.sideways ? b.x : b.y;
      go(l.sideways, l.up ? goto_max(v, lo + in) : goto_min(v, lo + len - 1 - in));
    } else if (line[i + 1].sideways != l.sideways) {
      go(l.sideways, line[i + 1].at);
    } else {
      go(l.sideways, lo + len / 2);
    }
  }
  // What is left is on the target's own monitor, back toward that edge last.
  const bool last = lines != 0 && line[lines - 1].sideways;
  go(!last, last ? b.y : b.x);
  go(last, last ? b.x : b.y);
  if (count == 0) out[count++] = b;  // already there
  if (!direct) return count;
  // From each point straight to the last one a line gets to.
  uint8_t kept = 0;
  p = a;
  for (uint8_t i = 0; i < count; i++) {
    uint8_t j = count - 1;
    while (j > i && !goto_clear(s, n, p, out[j])) j--;
    p = out[kept++] = out[j];
    i = j;
  }
  return kept;
}

}  // namespace espidf_ble_keyboard
}  // namespace esphome
