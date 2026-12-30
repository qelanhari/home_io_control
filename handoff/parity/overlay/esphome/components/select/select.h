#pragma once

/// Host stub of ESPHome's select with the index API the Zone Control uses, next to what the project's own stub offers.

#include "esphome/core/component.h"

#include <optional>
#include <string>
#include <vector>

namespace esphome {
namespace select {

class SelectTraits {
 public:
  void set_options(const std::vector<std::string> &) {}
};

class Select {
 public:
  virtual ~Select() = default;
  virtual void control(const std::string &) {}
  virtual void control(size_t) {}
  void publish_state(const std::string &value) { this->state_ = value; }
  void publish_state(size_t index) { this->index_ = index; }
  std::optional<size_t> active_index() const { return this->index_; }
  const std::string &get_state() const { return this->state_; }
  SelectTraits traits;

 protected:
  std::string state_;
  std::optional<size_t> index_;
};

}  // namespace select
}  // namespace esphome
