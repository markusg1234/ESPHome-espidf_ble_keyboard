// Names for Host Actions, one host's at a time: what a person calls a key on that
// host ("Monitor on" for spare20). Shown by the page, the remote and the card, and
// never run: macros and Host Actions keep naming the key itself. Kept as one NVS
// blob a host, of "name=label\n" lines. Nothing here needs ESPHome, so a test built
// for a PC includes this file as it is (local/labels-host).
#pragma once

#include <cstddef>
#include <string>

namespace esphome {
namespace espidf_ble_keyboard {

// The longest name, in bytes. A remote key shows 16 characters of it.
static const size_t MAX_LABEL_LEN = 31;

// A name a person may give: 1-31 bytes and no control characters, since a line
// break would end its line in the blob. '=' is allowed: a line splits at its
// first '=', and the action names before it can't hold one.
inline bool label_ok(const std::string &label) {
  if (label.empty() || label.size() > MAX_LABEL_LEN) return false;
  for (char c : label)
    if ((unsigned char) c < 0x20 || c == 0x7f) return false;
  return true;
}

// Calls fn(name, label) for each line, in order. A line with no name or no label
// is skipped.
template<typename F> inline void label_each(const std::string &blob, F fn) {
  size_t start = 0;
  while (start < blob.size()) {
    size_t end = blob.find('\n', start);
    if (end == std::string::npos) end = blob.size();
    const size_t eq = blob.find('=', start);
    if (eq != std::string::npos && eq > start && eq + 1 < end)
      fn(blob.substr(start, eq - start), blob.substr(eq + 1, end - eq - 1));
    start = end + 1;
  }
}

// What `name` is called in the blob, or "" when it has no name.
inline std::string label_get(const std::string &blob, const std::string &name) {
  std::string out;
  label_each(blob, [&](const std::string &n, const std::string &l) {
    if (n == name) out = l;
  });
  return out;
}

// The blob with `name` called `label`, in place of what it was called before; an
// empty label takes the name out. The others keep their order, and a new one goes
// last.
inline std::string label_put(const std::string &blob, const std::string &name, const std::string &label) {
  std::string out;
  bool done = false;
  auto line = [&out](const std::string &n, const std::string &l) {
    out += n;
    out += '=';
    out += l;
    out += '\n';
  };
  label_each(blob, [&](const std::string &n, const std::string &l) {
    if (n != name) {
      line(n, l);
    } else if (!done) {
      if (!label.empty()) line(n, label);
      done = true;
    }
  });
  if (!done && !label.empty()) line(name, label);
  return out;
}

// spare1 to spare99: the keys a remote draws with a number until they are named.
inline bool label_is_spare(const std::string &name) {
  if (name.size() < 6 || name.size() > 7 || name.compare(0, 5, "spare") != 0) return false;
  for (size_t i = 5; i < name.size(); i++)
    if (name[i] < '0' || name[i] > '9') return false;
  return name[5] != '0';
}

// The blob as a JSON object, {"spare20":"Monitor on"}: only the spares with
// `spares_only`, and no longer than `max` characters when that is not 0. An entry
// that would go past it is left out whole, so what is sent always parses, and the
// count of those left out goes to `dropped`.
inline std::string labels_json(const std::string &blob, bool spares_only, size_t max = 0,
                               size_t *dropped = nullptr) {
  std::string out = "{";
  size_t left_out = 0;
  // A name may hold a control character an action name allows; a label can't.
  auto quoted = [](std::string &to, const std::string &s) {
    static const char HEX[] = "0123456789abcdef";
    to += '"';
    for (char c : s) {
      const unsigned char u = (unsigned char) c;
      if (u < 0x20) {
        to += "\\u00";
        to += HEX[u >> 4];
        to += HEX[u & 15];
        continue;
      }
      if (c == '"' || c == '\\') to += '\\';
      to += c;
    }
    to += '"';
  };
  label_each(blob, [&](const std::string &n, const std::string &l) {
    if (spares_only && !label_is_spare(n)) return;
    std::string entry;
    if (out.size() > 1) entry += ',';
    quoted(entry, n);
    entry += ':';
    quoted(entry, l);
    if (max != 0 && out.size() + entry.size() + 1 > max) {
      left_out++;
      return;
    }
    out += entry;
  });
  out += '}';
  if (dropped != nullptr) *dropped = left_out;
  return out;
}

}  // namespace espidf_ble_keyboard
}  // namespace esphome
