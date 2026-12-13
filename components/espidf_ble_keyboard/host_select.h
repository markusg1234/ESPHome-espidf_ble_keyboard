#pragma once
// The active host as a select entity (select: platform, type active_host).
// esphome.h includes every header of this component, and the select component
// is only there when a config declares a select, hence the guard; select.py
// turns the host events on for it.
#include "esphome/core/defines.h"

#if defined(USE_SELECT) && defined(USE_BLE_KB_HOST_EVENTS)

#include "esphome/core/component.h"
#include "esphome/core/version.h"
#include "esphome/components/select/select.h"
#include "espidf_ble_keyboard.h"

#include <string>
#include <vector>

namespace esphome {
namespace espidf_ble_keyboard {

class EspidfBleKeyboardHostSelect : public select::Select, public Component {
 public:
  void set_parent(EspidfBleKeyboard *parent) { parent_ = parent; }
  // After the keyboard's -200, which loads the active slot.
  float get_setup_priority() const override { return -210.0f; }

  void setup() override {
    if (parent_ == nullptr) return;
    // One option per slot, named the way the host bar names it. Two hosts called
    // the same would make the pick ambiguous, so a repeat carries its number.
    const uint8_t n = parent_->host_slots();
    labels_.reserve(n);
    for (uint8_t i = 0; i < n; i++) {
      std::string label = parent_->host_label(i);
      for (const auto &prev : labels_) {
        if (prev == label) {
          label += " (" + std::to_string((unsigned) i + 1) + ")";
          break;
        }
      }
      labels_.push_back(label);
    }
#if ESPHOME_VERSION_CODE >= VERSION_CODE(2025, 11, 0)
    // The traits keep the pointers, not the text: labels_ owns it, and is
    // never resized after this.
    FixedVector<const char *> options;
    options.init(labels_.size());
    for (const auto &label : labels_) options.push_back(label.c_str());
    this->traits.set_options(options);
#else
    this->traits.set_options(labels_);
#endif
    publish_slot_(parent_->active_host_slot());
    parent_->add_host_switch_callback([this](uint8_t, uint8_t to) { this->publish_slot_(to); });
  }

 protected:
  // Option i is slot i. Not the action form of a switch: a host picked while it
  // is active reconnects, as the host bar's does.
#if ESPHOME_VERSION_CODE >= VERSION_CODE(2025, 11, 0)
  void control(size_t index) override {
    if (index < labels_.size()) parent_->switch_host((uint8_t) index);
  }
#else
  void control(const std::string &value) override {
    for (size_t i = 0; i < labels_.size(); i++) {
      if (labels_[i] == value) {
        parent_->switch_host((uint8_t) i);
        return;
      }
    }
  }
#endif
  // A slot saved before host_slots was lowered has no option to show.
  void publish_slot_(uint8_t slot) {
    if (slot < labels_.size()) this->publish_state(labels_[slot]);
  }

  EspidfBleKeyboard *parent_{nullptr};
  std::vector<std::string> labels_;
};

}  // namespace espidf_ble_keyboard
}  // namespace esphome

#endif  // USE_SELECT && USE_BLE_KB_HOST_EVENTS
