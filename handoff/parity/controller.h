#pragma once

/// What a version of the Zone Control support must offer the parity tests: the entities Home Assistant sees, and one
/// pass of the main loop. adapters/<version>.cpp implements make_controller().

#include "esphome/components/climate/climate.h"
#include "hub_rig.h"

#include <memory>
#include <optional>
#include <string>

namespace parity {

class Controller {
 public:
  virtual ~Controller() = default;
  virtual esphome::climate::Climate &room(int zone) = 0;  ///< 1 to 5.
  virtual esphome::climate::Climate &master() = 0;
  virtual bool waiting(int zone) const = 0;
  virtual bool master_waiting() const = 0;
  virtual std::optional<size_t> mode_option() const = 0;  ///< The select: 0 stop, 1 heating, 2 cooling.
  virtual void select_mode(size_t option) = 0;
  virtual float silence_minutes(int zone) const = 0;
  virtual float thermostat_rssi(int zone) const = 0;
  /// One pass of the main loop, hub included.
  virtual void loop() = 0;
};

/// Rooms 1 to 5, refreshed every 30 s, as in esphome/io-homecontrol.yaml.
std::unique_ptr<Controller> make_controller(test::TestableHub &hub);

}  // namespace parity
