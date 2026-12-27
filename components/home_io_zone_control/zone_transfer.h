#pragma once

/// @file zone_transfer.h
/// @brief One planned read or write of a Zone Control entry, over the hub's transfer sessions.

#include "zone_planner.h"

#include "../home_io_control/hub_hooks.h"
#include "../home_io_control/transfer_session.h"
#include "../home_io_control/transfer_write_session.h"

#include <cstdint>
#include <optional>
#include <span>
#include <variant>
#include <vector>

namespace esphome {
namespace home_io_zone_control {

class ZoneTransfer {
 public:
  explicit ZoneTransfer(Operation operation);
  /// A read of an entry outside the unit's recipe, to explore its table. The recipe must outlive the transfer.
  ZoneTransfer(uint16_t offset, std::span<const home_io_control::TransferRecipe, 1> recipe)
      : operation_{false, offset, {}}, session_(home_io_control::TransferSession(recipe[0], offset, recipe)) {}

  /// The next request to send; false once the transfer is over.
  bool next_request(const uint8_t *own, const uint8_t *dst, home_io_control::IoFrame &request);
  void on_answer(home_io_control::RecordedAnswer answer, const home_io_control::IoFrame &reply);
  /// Stops here; a transfer the device opened is closed first.
  void abandon();

  [[nodiscard]] uint32_t gap_ms() const;
  [[nodiscard]] bool done() const;
  [[nodiscard]] Outcome outcome() const;
  [[nodiscard]] const char *outcome_name() const;
  [[nodiscard]] uint8_t status() const;
  /// The bytes read; empty for a write.
  [[nodiscard]] std::vector<uint8_t> value() const;
  [[nodiscard]] const Operation &operation() const { return this->operation_; }

 private:
  using Session = std::variant<home_io_control::TransferSession, home_io_control::TransferWriteSession>;
  static Session session_for_(const Operation &operation);

  Operation operation_;
  Session session_;
  bool silent_{false};  ///< The device did not answer the first open: nothing more is sent.
};

}  // namespace home_io_zone_control
}  // namespace esphome
