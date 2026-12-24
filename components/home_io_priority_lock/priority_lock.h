#pragma once

/// @file priority_lock.h
/// @brief Asks a cover's motor what locks it (rain, security...) and for how long.

#include "esphome/components/home_io_control/hub_core.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/core/component.h"

#include <string>

namespace esphome {
namespace home_io_priority_lock {

class PriorityLock : public PollingComponent {
 public:
  void set_hub(home_io_control::IOHomeControlComponent *hub) { this->hub_ = hub; }
  void set_device_id(const std::string &device_id);
  void set_remaining_time(sensor::Sensor *sensor) { this->remaining_ = sensor; }
  void set_origin(text_sensor::TextSensor *sensor) { this->origin_ = sensor; }

  void update() override { this->due_ = true; }
  void loop() override;
  void dump_config() override;

 protected:
  void publish_(const char *origin, float remaining_s);

  home_io_control::IOHomeControlComponent *hub_{nullptr};
  std::string device_id_;
  uint8_t node_[home_io_control::NODE_ID_SIZE]{};
  sensor::Sensor *remaining_{nullptr};
  text_sensor::TextSensor *origin_{nullptr};
  uint8_t misses_{0};
  bool due_{false};
};

}  // namespace home_io_priority_lock
}  // namespace esphome
