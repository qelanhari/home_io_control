#pragma once

/// @file lock_answer.h
/// @brief What a motor answers when asked whether a lock keeps commands of a priority level out. Pure logic.
///
/// CMD_PRIORITY_LEVEL_RESP carries `05`, the time left in steps of 30 s and what set the lock (corpus
/// `somfy_awning_probe_priority_level_locked_sx1262`: 04, 03 ... 00 over a lock of 150 s, set by a remote, 01).
/// FF is a lock with no end planned (a pergola in the rain answers `05 FF 02`). `FE 05` says there is no lock.

#include <cstddef>
#include <cstdint>
#include <optional>

namespace esphome {
namespace home_io_priority_lock {

struct Lock {
  bool locked{false};
  uint32_t remaining_s{0};  ///< 0 with `endless`
  bool endless{false};
  uint8_t originator{0};
};

inline std::optional<Lock> lock_of(uint8_t cmd, const uint8_t *data, size_t len) {
  constexpr uint8_t LOCKED = 0x1A;
  constexpr uint8_t ERROR = 0xFE;
  constexpr uint32_t STEP_S = 30;
  constexpr uint8_t ENDLESS = 0xFF;
  if (cmd == ERROR && len == 1 && data[0] == 0x05)
    return Lock{};
  if (cmd == LOCKED && len >= 3)
    return data[1] == ENDLESS ? Lock{true, 0, true, data[2]} : Lock{true, (data[1] + 1) * STEP_S, false, data[2]};
  return std::nullopt;
}

/// The vendor hub's names, so that whoever read them there finds the same.
inline const char *origin_name(const Lock &lock) {
  if (!lock.locked)
    return "none";
  switch (lock.originator) {
    case 0x00:
      return "localUser";
    case 0x01:
      return "user";
    case 0x02:
      return "rain";
    case 0x03:
      return "timer";
    case 0x04:
      return "security";
    case 0x05:
      return "UPS";
    case 0x06:
      return "SFC";
    case 0x07:
      return "LSC";
    case 0x08:
      return "SAAC";
    case 0x09:
      return "wind";
    case 0x10:
      return "myself";
    default:
      return "other";
  }
}

}  // namespace home_io_priority_lock
}  // namespace esphome
