#pragma once

/// @file light_sensor.h
/// @brief A Somfy outdoor light sensor paired with another hub: its reports are overheard, nothing is ever sent to it.

#include "esphome/components/home_io_control/hub_core.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/core/component.h"

#include <string>

namespace esphome {
namespace home_io_light_sensor {

class LightSensor : public sensor::Sensor, public Component {
 public:
  void set_hub(home_io_control::IOHomeControlComponent *hub) { this->hub_ = hub; }
  void set_device_id(const std::string &device_id);

  void set_rssi(sensor::Sensor *sensor) { this->rssi_ = sensor; }
  void set_battery_voltage(sensor::Sensor *sensor) { this->battery_ = sensor; }

  void setup() override;
  void loop() override;
  void dump_config() override;

 protected:
  void on_frame_(const home_io_control::IoFrame &frame, int16_t rssi_dbm);

  home_io_control::IOHomeControlComponent *hub_{nullptr};
  uint8_t node_[home_io_control::NODE_ID_SIZE]{};
  uint32_t heard_ms_{0};
  bool heard_{false};
  sensor::Sensor *rssi_{nullptr};
  sensor::Sensor *battery_{nullptr};
  int16_t rssi_dbm_{::RSSI_UNKNOWN_DBM};
  float volts_{0.0f};
  float lux_{0.0f};
  bool to_publish_{false};
};

}  // namespace home_io_light_sensor
}  // namespace esphome
