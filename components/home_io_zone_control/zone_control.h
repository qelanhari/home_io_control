#pragma once

/// @file zone_control.h
/// @brief An Atlantic Zone Control (ducted air conditioning) and its room thermostats, next to the home_io_control hub.
///
/// One radio exchange per pass of loop(). The unit is addressed with the hub's own node id and asks for no
/// authentication, so it needs no pairing.

#include "zone_planner.h"
#include "zone_transfer.h"

#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/climate/climate.h"
#include "esphome/components/select/select.h"
#include "esphome/components/sensor/sensor.h"
#include "../home_io_control/hub_core.h"
#include "esphome/core/component.h"

#include <array>
#include <optional>
#include <string>
#include <vector>

namespace esphome {
namespace home_io_zone_control {

class ZoneClimate;
class MasterModeSelect;
class MasterClimate;
class ThermostatSilence;

class ZoneControl : public Component {
 public:
  void set_hub(home_io_control::IOHomeControlComponent *hub) { this->hub_ = hub; }
  void set_device_id(const std::string &device_id);
  void set_refresh_interval(uint32_t refresh_ms) { this->planner_.set_refresh_ms(refresh_ms); }
  void add_climate(ZoneClimate *climate) { this->climates_.push_back(climate); }
  void set_mode_select(MasterModeSelect *select) { this->mode_select_ = select; }
  void set_master_climate(MasterClimate *climate) { this->master_climate_ = climate; }
  void add_silence(ThermostatSilence *silence) { this->silences_.push_back(silence); }

  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::DATA; }

  void request(uint8_t zone, Setting setting, int16_t value);
  void request_mode(MasterMode mode);
  /// Reads one entry and logs it (`DATA` and `RESULT` lines), to explore the unit's table from a YAML action.
  void read_entry(const std::string &tag, int offset);

  ZoneState zone(uint8_t zone) const { return this->planner_.zone(zone); }
  ZoneState shown_zone(uint8_t zone) const { return this->planner_.shown_zone(zone); }
  bool waiting(uint8_t zone) const { return this->planner_.waiting(zone); }
  bool mode_waiting() const { return this->planner_.mode_waiting(); }
  std::optional<MasterMode> intended_mode() const { return this->planner_.intended_mode(); }

 protected:
  void on_foreign_frame_(const home_io_control::IoFrame &frame, int16_t rssi_dbm);
  void start_next_();
  void step_();
  void finish_();
  void refresh_();
  void log_entry_(const ZoneTransfer &transfer) const;

  home_io_control::IOHomeControlComponent *hub_{nullptr};
  home_io_control::TransferPort port_;
  std::string device_id_;
  uint8_t node_[home_io_control::NODE_ID_SIZE]{};
  ZonePlanner planner_;
  std::vector<ZoneClimate *> climates_;
  MasterModeSelect *mode_select_{nullptr};
  MasterClimate *master_climate_{nullptr};
  std::vector<ThermostatSilence *> silences_;
  std::optional<ZoneTransfer> transfer_;
  bool asked_{false};      ///< read_entry() waits for its entry.
  bool exploring_{false};  ///< The running transfer is read_entry()'s, not the planner's.
  std::string asked_tag_;
  std::array<uint16_t, 1> asked_offset_{};
  std::array<home_io_control::TransferRecipe, 1> asked_recipe_{};
  uint32_t next_step_ms_{0};
  uint32_t started_ms_{0};
  uint32_t failures_{0};
};

/// One room: off, or on (AUTO: heating or cooling as the whole unit does), with the target and the temperature the unit
/// reports.
class ZoneClimate : public climate::Climate, public Component {
 public:
  void set_parent(ZoneControl *parent) { this->parent_ = parent; }
  void set_zone(uint8_t zone) { this->zone_ = zone; }
  void set_waiting_sensor(binary_sensor::BinarySensor *sensor) { this->waiting_ = sensor; }
  void dump_config() override;

  /// Publishes what was asked for, or else what the unit reports, when it changed. The action is always the unit's.
  void refresh();

 protected:
  void publish_real_();
  climate::ClimateTraits traits() override;
  void control(const climate::ClimateCall &call) override;

  ZoneControl *parent_{nullptr};
  uint8_t zone_{0};
  std::optional<ZoneState> shown_;
  climate::ClimateAction shown_action_{climate::CLIMATE_ACTION_OFF};
  bool calling_{false};
  binary_sensor::BinarySensor *waiting_{nullptr};
};

/// Stop, heating or cooling, for the whole unit, as a climate without temperatures.
class MasterClimate : public climate::Climate, public Component {
 public:
  void set_waiting_sensor(binary_sensor::BinarySensor *sensor) { this->waiting_ = sensor; }
  void set_parent(ZoneControl *parent) { this->parent_ = parent; }
  void refresh();

 protected:
  void control(const climate::ClimateCall &call) override;
  climate::ClimateTraits traits() override;

  ZoneControl *parent_{nullptr};
  bool shown_{false};
  binary_sensor::BinarySensor *waiting_{nullptr};
};

/// Minutes since a room's thermostat was last heard. It writes to the unit about once a minute; one with empty
/// batteries goes silent while the unit keeps repeating its last temperature.
class ThermostatSilence : public sensor::Sensor, public PollingComponent {
 public:
  void set_device_id(const std::string &device_id);
  void set_rssi(sensor::Sensor *sensor) { this->rssi_ = sensor; }
  void on_frame(const uint8_t *src, int16_t rssi_dbm, uint32_t now);
  void setup() override { this->heard_ms_ = millis(); }
  void update() override;

 protected:
  uint8_t node_[home_io_control::NODE_ID_SIZE]{};
  sensor::Sensor *rssi_{nullptr};
  int16_t rssi_dbm_{::RSSI_UNKNOWN_DBM};
  uint32_t heard_ms_{0};
};

/// Stop, heating or cooling, for the whole unit. The options follow MasterMode's order.
class MasterModeSelect : public select::Select, public Component {
 public:
  void set_parent(ZoneControl *parent) { this->parent_ = parent; }
  void refresh();

 protected:
  void control(size_t index) override;

  ZoneControl *parent_{nullptr};
};

}  // namespace home_io_zone_control
}  // namespace esphome
