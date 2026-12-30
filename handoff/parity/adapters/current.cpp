/// The version that runs the house: branch zone-control, component home_io_zone_control.

#include "controller.h"
#include "fake_unit.h"
#include "zone_control.h"

#include <array>

namespace parity {
namespace {

using namespace esphome;
using namespace esphome::home_io_zone_control;

class Current : public Controller {
 public:
  explicit Current(test::TestableHub &hub) : hub_(hub) {
    this->zone_.set_hub(&hub);
    this->zone_.set_device_id(node_id_to_string(UNIT_ID));
    this->zone_.set_refresh_interval(30000);
    this->master_.set_parent(&this->zone_);
    this->master_.set_waiting_sensor(&this->master_waiting_);
    this->zone_.set_master_climate(&this->master_);
    for (int i = 0; i < ROOMS; i++) {
      this->rooms_[i].set_parent(&this->zone_);
      this->rooms_[i].set_zone(i + 1);
      this->rooms_[i].set_waiting_sensor(&this->waiting_[i]);
      this->zone_.add_climate(&this->rooms_[i]);
      this->silence_[i].set_device_id(node_id_to_string(THERMOSTATS[i]));
      this->silence_[i].set_rssi(&this->rssi_[i]);
      this->zone_.add_silence(&this->silence_[i]);
      this->silence_[i].setup();
    }
    this->select_.set_parent(&this->zone_);
    this->zone_.set_mode_select(&this->select_);
    this->zone_.setup();
    this->next_update_ = millis() + 300000;
  }
  climate::Climate &room(int zone) override { return this->rooms_[zone - 1]; }
  climate::Climate &master() override { return this->master_; }
  bool waiting(int zone) const override { return this->waiting_[zone - 1].state; }
  bool master_waiting() const override { return this->master_waiting_.state; }
  std::optional<size_t> mode_option() const override { return this->select_.active_index(); }
  void select_mode(size_t option) override { static_cast<select::Select &>(this->select_).control(option); }
  float silence_minutes(int zone) const override { return this->silence_[zone - 1].state; }
  float thermostat_rssi(int zone) const override { return this->rssi_[zone - 1].state; }
  void loop() override {
    this->hub_.loop();
    this->zone_.loop();
    if (static_cast<int32_t>(millis() - this->next_update_) >= 0) {
      this->next_update_ += 300000;
      for (ThermostatSilence &silence : this->silence_)
        silence.update();
    }
  }

 private:
  test::TestableHub &hub_;
  ZoneControl zone_;
  MasterClimate master_;
  MasterModeSelect select_;
  std::array<ZoneClimate, ROOMS> rooms_;
  std::array<ThermostatSilence, ROOMS> silence_;
  std::array<sensor::Sensor, ROOMS> rssi_;
  std::array<binary_sensor::BinarySensor, ROOMS> waiting_;
  binary_sensor::BinarySensor master_waiting_;
  uint32_t next_update_{0};
};

}  // namespace

std::unique_ptr<Controller> make_controller(test::TestableHub &hub) { return std::make_unique<Current>(hub); }

}  // namespace parity
