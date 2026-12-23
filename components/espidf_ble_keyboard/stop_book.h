// The stop: step's rules that need nothing from ESPHome: which running macros a
// stop has reached, what a press would run first, and which queued jobs are a
// macro's. A test built for a PC includes this file as it is (local/stop-host).
#pragma once

#include <cstdint>
#include <cstdlib>
#include <string>

#include "once_gate.h"

namespace esphome {
namespace espidf_ble_keyboard {

// A press that is a macro's own text: what the web page's macro buttons and a
// macro run by its number send, rather than macro:<name>. A fired timer's press
// is "<timer_job><slot>:<text>". Blanks at the ends don't count.
inline bool press_is_body(const std::string &press, const std::string &body, char timer_job) {
  if (body.empty()) return false;
  size_t from = 0;
  if (!press.empty() && press[0] == timer_job) {
    const size_t c = press.find(':');
    if (c == std::string::npos) return false;
    from = c + 1;
  }
  return once_trim(press.substr(from)) == once_trim(body);
}

// A press as press_is_body compares it, as 32 bits (FNV-1a), so the book keeps
// four bytes of a macro's text rather than the text. 0 for nothing.
inline uint32_t press_hash(const std::string &press, char timer_job) {
  size_t from = 0;
  if (!press.empty() && press[0] == timer_job) {
    const size_t c = press.find(':');
    if (c == std::string::npos) return 0;
    from = c + 1;
  }
  const std::string t = once_trim(press.substr(from));
  if (t.empty()) return 0;
  uint32_t h = 2166136261u;
  for (char c : t) {
    h ^= (uint8_t) c;
    h *= 16777619u;
  }
  return h != 0 ? h : 1;
}

// Every stop asked for, as counted by `gen`, which rises with each. A running
// macro remembers the count it began at; a stop asked for after that, for its
// name or for all, has reached it. A macro is known by its name when it runs
// as macro:<name>, and by its text when it was pressed as that. The last eight
// names are kept: a macro still running past eight later stops of other macros
// is the only one it can miss.
struct StopBook {
  static const uint8_t NAMED = 8;
  struct Named {
    std::string name;
    uint32_t body{0};  // press_hash of the macro's text when the stop was asked for
    uint32_t gen{0};
  };
  uint32_t gen{0};
  uint32_t all_gen{0};  // when stop:all was last asked for
  Named named[NAMED];
  uint8_t next{0};

  uint32_t request_all() {
    all_gen = ++gen;
    return gen;
  }
  // The same name asked for again takes its old place. `body` is press_hash of
  // the macro's text, 0 for none.
  uint32_t request_named(const std::string &name, uint32_t body) {
    ++gen;
    for (auto &e : named) {
      if (e.gen != 0 && e.name == name) {
        e.body = body;
        e.gen = gen;
        return gen;
      }
    }
    named[next].name = name;
    named[next].body = body;
    named[next].gen = gen;
    next = (uint8_t) ((next + 1) % NAMED);
    return gen;
  }
  // Whether a frame that began at `frame_gen` has been stopped since, and by
  // what: "all", or the macro's name. A macro's frame has its `name`; a chain's
  // own has none, and its `press`, which may be a macro's text.
  bool stopped(const std::string *name, const std::string *press, uint32_t frame_gen, char timer_job,
               std::string *by = nullptr) const {
    if (all_gen > frame_gen) {
      if (by != nullptr) *by = "all";
      return true;
    }
    const uint32_t ph = press != nullptr ? press_hash(*press, timer_job) : 0;
    for (const auto &e : named) {
      if (e.gen <= frame_gen) continue;
      if ((name != nullptr && e.name == *name) || (ph != 0 && e.body == ph)) {
        if (by != nullptr) *by = e.name;
        return true;
      }
    }
    return false;
  }
};

// The first step of an action string: up to its first '|', a once: group whole.
inline std::string stop_first_step(const std::string &action) {
  return once_trim(action.substr(0, once_step_end(action, 0)));
}

// What follows "macro:" or "stop:", without the blanks around it.
inline std::string stop_name_after(const std::string &step, size_t prefix) {
  return once_trim(step.substr(prefix));
}

// The stop: step a press runs first, or "" when it doesn't: the press's own first
// step, else that of the macro it names, else that of the Host Action it runs —
// through `macro_body(name, out)` and `override_body(slot, name, out, nested)` (slot
// -1: the active host; nested: a step of another Host Action, where only a spare
// has one), each false when there is none. At most four lookups deep. So a Stop
// pressed while something runs never waits in the queue behind it.
template<typename MacroBody, typename OverrideBody>
inline std::string leading_stop(const std::string &action, MacroBody macro_body, OverrideBody override_body) {
  std::string step = stop_first_step(action);
  bool nested = false;
  int page = -1;   // of a Host Action run as host_action:<slot>:, whose spares come first in it
  for (int level = 0; level < 5; level++) {
    if (step.rfind("stop:", 0) == 0) return step;
    if (level == 4 || step.empty()) break;
    std::string body;
    if (step.rfind("macro:", 0) == 0) {
      if (!macro_body(stop_name_after(step, 6), body)) break;
      nested = false;
      page = -1;
    } else if (step.rfind("host_action:", 0) == 0) {
      // host_action:<slot>:<name>
      const size_t c = step.find(':', 12);
      if (c == std::string::npos || c == 12) break;
      char *end = nullptr;
      const long slot = strtol(step.c_str() + 12, &end, 10);
      if (end != step.c_str() + c || slot < 0 || slot > 9) break;
      if (!override_body((int) slot, step.substr(c + 1), body, nested)) break;
      nested = true;
      page = (int) slot;
    } else if (page < 0 || !override_body(page, step, body, nested)) {
      if (!override_body(-1, step, body, nested)) break;
      nested = true;
      page = -1;
    }
    step = stop_first_step(body);
  }
  return std::string();
}

// Whether a queued job, or a timer's action, runs the macro `name`: macro:<name>,
// blanks after the colon allowed as macro: allows them, or a fired timer of it
// ("<timer_job><slot>:macro:<name>").
inline bool job_runs_macro(const std::string &job, const std::string &name, char timer_job) {
  size_t from = 0;
  if (!job.empty() && job[0] == timer_job) {
    const size_t c = job.find(':');
    if (c == std::string::npos) return false;
    from = c + 1;
  }
  const std::string a = once_trim(job.substr(from));
  return a.rfind("macro:", 0) == 0 && stop_name_after(a, 6) == name;
}

}  // namespace espidf_ble_keyboard
}  // namespace esphome
