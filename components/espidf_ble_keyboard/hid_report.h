// What a remote says about itself: the advert it can be found by, which buttons are down
// in the reports it sends, and the step that has this keyboard send the same. A report
// is read with the description the remote gives of it, as in USB's "Device Class
// Definition for HID 1.11", 6.2.2. For remote_learn.cpp and remote_codes.cpp, and free of
// the board, so that local/firmware-host runs it on a PC.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace esphome {
namespace espidf_ble_keyboard {

/// What remote_codes: may take, as in __init__.py: a description as long as the absolute
/// mouse's part of the keyboard's own (hid_report_map), which it stands in for, and a
/// report that one Bluetooth notification is sure to hold.
static constexpr size_t REMOTE_CODES_LEN = 54, REMOTE_REPORT_LEN = 20;
/// The reports of the keyboard that stay, by their numbers: 1 to this.
static constexpr uint8_t OWN_REPORTS = 4;

/// A button that is down: its usage, which is a page and a number on that page, and the
/// value of a field that holds more than up or down.
struct HidDown {
  uint32_t usage{0};     // page << 16 | number
  int32_t value{1};
  bool relative{false};  // there is no word of its release
  bool same(const HidDown &o) const { return usage == o.usage && value == o.value; }
};

/// Bits from..from+size of a report, the lowest bit of its first byte being the first.
inline uint32_t hid_bits(const uint8_t *data, uint64_t from, uint32_t size) {
  uint32_t v = 0;
  for (uint32_t i = 0; i < size && i < 32; i++) {
    if (data[(from + i) / 8] >> ((from + i) % 8) & 1) v |= 1u << i;
  }
  return v;
}

/// Reads the input report with the ID `id`, 0 being a remote that numbers none, from the
/// bytes that follow that ID. Puts what is down in `out`, the first `most` of it, and
/// returns how much there is; -1 when the description has no such report.
inline int hid_report_down(const uint8_t *map, size_t map_len, uint8_t id, const uint8_t *data, size_t len, HidDown *out,
                           int most) {
  struct Global {
    uint16_t page;
    int32_t min, max;
    uint32_t max_unsigned, size, count;
    uint8_t id;
  };
  static const int DEPTH = 4, USES = 32;
  Global g{}, kept[DEPTH];
  int depth = 0;
  struct Use {
    uint32_t from, to;  // page << 16 | number when `whole`, else the number
    bool whole;
  } use[USES];
  int uses = 0;
  uint32_t first = 0;
  bool first_set = false;
  int found = -1;
  const uint64_t past = (uint64_t) len * 8 + 1;  // no further than this, as a description can claim anything
  uint64_t bit = 0;                              // where this report's next field begins

  size_t at = 0;
  while (at < map_len) {
    const uint8_t item = map[at++];
    if (item == 0xFE) {  // a long item: its length, its tag, and no meaning yet
      if (at >= map_len) break;
      at += (size_t) 2 + map[at];
      continue;
    }
    const uint8_t n = (item & 3) == 3 ? 4 : item & 3;
    if (at + n > map_len) break;
    uint32_t v = 0;
    for (uint8_t i = 0; i < n; i++) v |= (uint32_t) map[at + i] << (8 * i);
    at += n;
    const int32_t with_sign = n == 1 ? (int8_t) v : n == 2 ? (int16_t) v : (int32_t) v;
    auto add_use = [&](uint32_t from, uint32_t to) {
      if (uses < USES && to >= from) use[uses++] = {from, to, n == 4};
    };
    switch (item & 0xFC) {
      // What holds until it is changed
      case 0x04: g.page = (uint16_t) v; break;
      case 0x14: g.min = with_sign; break;
      case 0x24: g.max = with_sign; g.max_unsigned = v; break;
      case 0x74: g.size = v; break;
      case 0x84: g.id = (uint8_t) v; break;
      case 0x94: g.count = v; break;
      case 0xA4:
        if (depth < DEPTH) kept[depth] = g;
        depth++;
        break;
      case 0xB4:
        if (depth > 0 && --depth < DEPTH) g = kept[depth];
        break;
      // What is for the next field alone
      case 0x08: add_use(v, v); break;
      case 0x18: first = v; first_set = true; break;
      case 0x28:
        if (first_set) add_use(first, v);
        first_set = false;
        break;
      // A field
      case 0x80: {
        const bool constant = v & 1, variable = v & 2, relative = v & 4;
        if (g.id == id) {
          if (found < 0) found = 0;
          // The usage that stands `i`-th in the list; `beyond` when the list is shorter.
          auto nth = [&](uint32_t i, bool &beyond) {
            uint32_t u = 0;
            beyond = false;
            for (int k = 0; k < uses; k++) {
              const uint32_t many = use[k].to - use[k].from + 1;
              u = use[k].from + std::min(i, many - 1);
              if (!use[k].whole) u = (uint32_t) g.page << 16 | (u & 0xFFFF);
              if (i < many) return u;
              i -= many;
            }
            beyond = true;
            return uses > 0 ? u : (uint32_t) g.page << 16;
          };
          auto down = [&](uint32_t usage, int32_t value) {
            if (found < most) out[found] = {usage, value, relative};
            found++;
          };
          uint64_t b = bit;
          for (uint32_t i = 0; !constant && g.size != 0 && i < g.count && b + g.size <= (uint64_t) len * 8; i++, b += g.size) {
            const uint32_t raw = hid_bits(data, b, g.size);
            int32_t value = (int32_t) raw;
            if (g.min < 0 && g.size < 32 && (raw >> (g.size - 1) & 1)) value = (int32_t) (raw | ~0u << g.size);
            bool beyond;
            if (variable) {
              const uint32_t usage = nth(i, beyond);
              if (value != 0) down(usage, value);
              continue;
            }
            // A list of what is down, each by its place among the usages. Anything
            // outside the limits stands for nothing.
            const bool inside = g.min < 0 ? value >= g.min && value <= g.max : raw >= (uint32_t) g.min && raw <= g.max_unsigned;
            if (!inside) continue;
            const uint32_t usage = nth((uint32_t) value - (uint32_t) g.min, beyond);
            if (beyond) {
              if (value != 0) down(usage, value);  // a field that should have been a variable one
            } else if ((usage & 0xFFFF) != 0) {
              down(usage, 1);
            }
          }
          bit = std::min(bit + std::min((uint64_t) g.size * g.count, past), past);
        }
        uses = 0;
        first_set = false;
        break;
      }
      case 0x90:  // output
      case 0xB0:  // feature
      case 0xA0:  // the beginning
      case 0xC0:  // and end of a group
        uses = 0;
        first_set = false;
        break;
      default: break;
    }
  }
  return found;
}

/// Whether a usage is a pointer's movement or a finger's, which no step repeats: X to
/// Wheel, the wheel's other way, and all of a touchpad.
inline bool hid_is_pointer(uint32_t usage) {
  const uint16_t page = usage >> 16, number = usage & 0xFFFF;
  return (page == 0x01 && number >= 0x30 && number <= 0x38) || (page == 0x0C && number == 0x238) || page == 0x0D;
}

/// The step that sends a button's code, with the modifiers held beside it. False for one
/// this keyboard's own description (hid_report_map) has no room for.
inline bool hid_step(const HidDown &down, uint8_t modifiers, char *out, size_t size) {
  const uint16_t page = down.usage >> 16, number = down.usage & 0xFFFF;
  if (down.value != 1) return false;
  const char *word = nullptr;
  if (page == 0x07 && number >= 0x04 && number <= 0x73) {
    snprintf(out, size, "combo:0x%02X:0x%02X", modifiers, number);
  } else if (page == 0x0C && number <= 0x3FF) {
    snprintf(out, size, "consumer:0x%02X", number);
  } else if (page == 0x01 && number == 0x81) {
    word = "power";
  } else if (page == 0x01 && number == 0x82) {
    word = "sleep";
  } else if (page == 0x01 && number == 0x9B) {
    word = "do_not_disturb";
  } else if (page == 0x09 && number >= 1 && number <= 3) {
    word = number == 1 ? "left_click" : number == 2 ? "right_click" : "middle_click";
  } else {
    return false;
  }
  if (word != nullptr) snprintf(out, size, "%s", word);
  return true;
}

/// The part of a description that is about the report `id` alone.
struct HidPart {
  size_t at{0}, len{0};  // no length: there is none
  uint16_t page{0};      // the usage page that holds where it begins
  bool needs_page{false}, needs_more{false};  // it leans on what was set before it: that page, or a size or limit
  uint64_t bits{0};      // how long the report is
};

/// Finds it: the outermost collection that report is in, with what stands in front of that
/// since the one before.
inline HidPart hid_part(const uint8_t *map, size_t map_len, uint8_t id) {
  static const uint8_t PAGE = 1, FIELD = 2 | 4 | 8 | 16;  // the limits, the size and the count of a field
  HidPart part;
  uint16_t page = 0;
  uint32_t size = 0, count = 0;
  uint8_t set = 0;
  int depth = 0;
  bool here = false, others = false;
  for (size_t at = 0; at < map_len;) {
    const uint8_t item = map[at];
    if (item == 0xFE) break;  // a long item, which no remote has a use for
    const size_t n = (item & 3) == 3 ? 4 : item & 3;
    if (at + 1 + n > map_len) break;
    uint32_t v = 0;
    for (size_t i = 0; i < n; i++) v |= (uint32_t) map[at + 1 + i] << (8 * i);
    at += 1 + n;
    const uint8_t kind = item & 0xFC;
    const bool field = kind == 0x80 || kind == 0x90 || kind == 0xB0;
    if ((field || kind == 0xA0) && !(set & PAGE)) part.needs_page = true;
    if (field && !here) others = true;  // of the report whose number was set before
    switch (kind) {
      case 0x04: page = (uint16_t) v; set |= PAGE; break;
      case 0x14: set |= 2; break;
      case 0x24: set |= 4; break;
      case 0x74: size = v; set |= 8; break;
      case 0x94: count = v; set |= 16; break;
      case 0x84: ((uint8_t) v == id ? here : others) = true; break;
      case 0x80:
        if ((set & FIELD) != FIELD) part.needs_more = true;
        part.bits += (uint64_t) size * count;
        break;
      case 0xA4:
      case 0xB4: part.needs_more = true; break;  // keeps or brings back what was set
      case 0xA0: depth++; break;
      case 0xC0:
        if (--depth > 0) break;
        if (here) {
          if (!others && depth == 0) part.len = at - part.at;
          return part;
        }
        part = HidPart{at, 0, page};
        set = 0;
        depth = 0;
        others = false;
        break;
      default: break;
    }
  }
  return HidPart{};
}

/// The bytes written out in hex, as in "02", "F3 00" or "0x02,0x01". -1 when something in
/// it isn't a byte, or there are more than `most`.
inline int hid_bytes(const char *text, uint8_t *out, int most) {
  int count = 0;
  while (true) {
    while (*text == ' ' || *text == ',') text++;
    if (*text == 0) return count;
    if (text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) text += 2;
    size_t digits = strspn(text, "0123456789abcdefABCDEF");
    if (digits == 0 || (digits > 1 && digits % 2 != 0)) return -1;
    for (size_t each = digits == 1 ? 1 : 2; digits > 0; digits -= each, text += each) {
      if (count == most) return -1;
      uint8_t byte = 0;
      for (size_t i = 0; i < each; i++) {
        const char c = text[i];
        byte = (uint8_t) (byte << 4 | (c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10));
      }
      out[count++] = byte;
    }
  }
}

/// What an advert says about whoever sends it, as far as finding a remote needs it.
struct RemoteAdvert {
  bool has_keys{false};  // a keyboard, a remote or the like, by its service or its kind
  bool remote{false};    // says it is a remote control
  bool pairing{false};   // is to be paired with now
  char name[30]{};

  /// Adds what is in one packet: the advert, or the answer to a scan.
  void read(const uint8_t *data, size_t len) {
    for (size_t at = 0; at + 1 < len && data[at] != 0 && at + 1 + data[at] <= len; at += (size_t) 1 + data[at]) {
      const uint8_t type = data[at + 1], n = data[at] - 1;
      const uint8_t *v = data + at + 2;
      if (type == 0x01 && n >= 1) {
        pairing = pairing || (v[0] & 3) != 0;  // discoverable, for a while or always
      } else if (type == 0x02 || type == 0x03) {
        for (uint8_t i = 0; i + 1 < n; i += 2) has_keys = has_keys || (v[i] == 0x12 && v[i + 1] == 0x18);
      } else if (type == 0x19 && n >= 2) {
        const uint16_t kind = (uint16_t) (v[0] | v[1] << 8) >> 6;
        remote = remote || kind == 6;
        has_keys = has_keys || kind == 6 || kind == 15;
      } else if (type == 0x08 || type == 0x09) {
        const size_t many = std::min<size_t>(n, sizeof(name) - 1);
        for (size_t i = 0; i < many; i++) name[i] = v[i] < 0x20 || v[i] == 0x7F ? '?' : (char) v[i];
        name[many] = 0;
      }
    }
  }
};

}  // namespace espidf_ble_keyboard
}  // namespace esphome
