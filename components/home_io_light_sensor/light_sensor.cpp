#include "light_sensor.h"

#include "light_report.h"

#include "esphome/components/home_io_control/proto_frame.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace esphome {
namespace home_io_light_sensor {

namespace {

const char *const TAG = "home_io_light_sensor";
/// The sensor reports about every three minutes, and one report in a few is missed.
constexpr uint32_t SILENCE_MS = 20 * 60 * 1000;

}  // namespace

void LightSensor::set_device_id(const std::string &device_id) {
  home_io_control::hex_to_bytes(device_id, this->node_, home_io_control::NODE_ID_SIZE);
}

void LightSensor::setup() {
  this->hub_->add_frame_listener([this](const home_io_control::IoFrame &frame, int16_t rssi_dbm) {
    this->on_frame_(frame, rssi_dbm);
  });
}

void LightSensor::on_frame_(const home_io_control::IoFrame &frame, int16_t rssi_dbm) {
  if (frame.cmd != home_io_control::CMD_SENSOR_REPORT ||
      !std::equal(std::begin(this->node_), std::end(this->node_), frame.src))
    return;
  const auto lux = lux_of(frame.data, frame.data_len);
  if (!lux.has_value())
    return;
  const uint32_t now = millis();
  // The same report comes several times in a row.
  const bool repeated = this->heard_ && now - this->heard_ms_ < 5000 && this->lux_ == *lux;
  this->heard_ = true;
  this->heard_ms_ = now;
  this->lux_ = *lux;
  this->rssi_dbm_ = rssi_dbm;
  this->volts_ = battery_volts_of(frame.data, frame.data_len).value_or(0.0f);
  // Published from loop(): this runs in the middle of a reception.
  this->to_publish_ = this->to_publish_ || !repeated;
}

void LightSensor::loop() {
  if (this->to_publish_) {
    this->to_publish_ = false;
    this->publish_state(static_cast<float>(this->lux_));
    if (this->rssi_ != nullptr && this->rssi_dbm_ != ::RSSI_UNKNOWN_DBM)
      this->rssi_->publish_state(this->rssi_dbm_);
    if (this->battery_ != nullptr && this->volts_ > 0.0f)
      this->battery_->publish_state(this->volts_);
  }
  if (this->heard_ && millis() - this->heard_ms_ > SILENCE_MS) {
    this->heard_ = false;
    this->publish_state(NAN);
  }
}

void LightSensor::dump_config() { LOG_SENSOR("", "Overheard light sensor", this); }

}  // namespace home_io_light_sensor
}  // namespace esphome
