#pragma once

/// @file press_watch.h
/// @brief What to show of a gate or garage door after a press on a one-button remote.

#include <cstdint>

namespace esphome {
namespace home_io_control {

/// @brief Keeps the movement predicted from a press while the door's own answers cannot be believed yet.
/// @details Heard on hardware. Moved by its remote, a gate always answers "stopped": at its old position, or already at
///          the closed end, for the first seconds; a full opening answers closed with target open until it is there; it
///          closes in 21 s from its pedestrian opening and 26 s from fully open. A garage door names its final position
///          from the first answer; the old position means it did not move. Moved by the hub, both report it properly.
class PressWatch {
 public:
  static constexpr uint32_t GATE_DOUBT_MS = 9000;
  static constexpr uint32_t GATE_CLOSING_MS = 26000;
  static constexpr uint32_t GATE_CLOSING_PARTLY_OPEN_MS = 21000;
  static constexpr uint32_t GATE_TRAVEL_MS = 45000;
  static constexpr uint32_t GARAGE_TRAVEL_MS = 24000;

  /// @param garage True for a garage door, false for a gate.
  /// @param position The position reported before the departure.
  /// @param closing True when it is thought to close.
  void begin(bool garage, float position, bool closing, uint32_t now) {
    this->held_ = true;
    this->garage_ = garage;
    this->closing_ = closing;
    this->position_ = position;
    this->since_ms_ = now;
  }
  void clear() { this->held_ = false; }
  /// The door named the other end: it goes that way.
  void set_closing(bool closing) { this->closing_ = closing; }

  /// @brief Whether this is another copy of the press counted last (a held button, or copies mixed with other remotes').
  /// @param key The sender and its rolling sequence, which every copy of a press shares.
  bool repeats(uint64_t key) {
    const bool same = this->key_ == key;
    this->key_ = key;
    return same;
  }

  /// @brief Whether the door just left with no press heard.
  /// @param before The position of the previous report; outside 0-100 when unknown, as after a restart.
  /// @param before_target The target of the previous report.
  /// @param closed The closed end on the device's scale.
  /// @param done True when the device says its last movement is over.
  [[nodiscard]] bool left_unheard(bool garage, float before, float before_target, float position, float target,
                                  float closed, bool done) const {
    if (this->held_ || done || !known_(position) || !known_(target))
      return false;
    if (garage)
      return known_(before) && before != position;
    // A gate that never left keeps naming the same target: only a new one is a departure.
    if (position != target)
      return target != before_target;
    return this->read_once_ && position == closed && before != position;
  }

  /// @return true while the predicted movement is shown instead of the reports.
  [[nodiscard]] bool held() const { return this->held_; }

  /// @brief Take a report.
  /// @param said_stopped The device's own word, not what the hub makes of it.
  /// @return true while the predicted movement stays.
  bool on_report(float position, float target, bool said_stopped, uint32_t now) {
    const uint32_t age = now - this->since_ms_;
    this->read_once_ = true;
    if (!said_stopped) {
      this->held_ = false;  // the door says itself that it moves, and where to
    } else if (this->garage_) {
      this->held_ = this->held_ && position != this->position_ && age < GARAGE_TRAVEL_MS;
    } else {
      this->held_ = this->held_ && age < this->gate_limit_(position, target);
    }
    return this->held_;
  }

 private:
  static bool known_(float position) { return position >= 0.0F && position <= 100.0F; }
  [[nodiscard]] uint32_t gate_limit_(float position, float target) const {
    if (position != target)
      return GATE_TRAVEL_MS;
    if (this->closing_ && known_(position) && position != this->position_)
      return known_(this->position_) ? GATE_CLOSING_MS : GATE_CLOSING_PARTLY_OPEN_MS;
    return GATE_DOUBT_MS;
  }

  uint64_t key_{0};
  uint32_t since_ms_{0};
  float position_{0.0F};
  bool garage_{false};
  bool closing_{false};
  bool held_{false};
  bool read_once_{false};  ///< The door was read since the restart.
};

}  // namespace home_io_control
}  // namespace esphome
