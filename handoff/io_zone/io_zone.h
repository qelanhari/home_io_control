#pragma once

/// Lecture et écriture locales des entrées de la Zone Control Atlantic, à côté du composant home_io_control.
/// Une opération à la fois, un échange radio par passage de loop(). Les résultats sortent dans le journal :
///   DATA tag=<t> pos=<n> hex=<octets>
///   RESULT tag=<t> op=<read|write> offset=<hhhh> outcome=<nom> status=<hh> length=<n>

#include "zone_session.h"

#include "esphome/components/home_io_control/hub_core.h"
#include "esphome/core/component.h"

#include <optional>
#include <string>
#include <vector>

namespace esphome {
namespace io_zone {

class IoZone : public Component {
 public:
  void set_hub(home_io_control::IOHomeControlComponent *hub) { this->hub_ = hub; }
  void set_device_id(const std::string &device_id);
  void add_writable(uint16_t offset, uint8_t length, uint32_t min, uint32_t max) {
    this->writable_.push_back({offset, length, min, max});
  }

  void loop() override;
  void dump_config() override;

  void start_read(const std::string &tag, int offset);
  void start_write(const std::string &tag, int offset, const std::string &hex);

 protected:
  void start_(const std::string &tag, const char *op, ZoneSession session);
  void refuse_(const std::string &tag, const char *op, int offset, const char *reason);
  [[nodiscard]] bool radio_free_() const;
  void step_();
  void report_();

  home_io_control::IOHomeControlComponent *hub_{nullptr};
  std::string device_id_;
  uint8_t node_[home_io_control::NODE_ID_SIZE]{};
  std::vector<WritableEntry> writable_;
  std::optional<ZoneSession> session_;
  std::string tag_;
  const char *op_{""};
  uint32_t next_step_ms_{0};
  uint32_t started_ms_{0};
};

}  // namespace io_zone
}  // namespace esphome
