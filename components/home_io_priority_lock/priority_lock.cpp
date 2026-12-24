#include "priority_lock.h"

#include "lock_answer.h"

#include "esphome/components/home_io_control/proto_commands.h"
#include "esphome/components/home_io_control/proto_frame.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <cmath>

namespace esphome {
namespace home_io_priority_lock {

using home_io_control::IoFrame;
using home_io_control::IOHomeControlComponent;
using home_io_control::RecordedAnswer;

namespace {

const char *const TAG = "home_io_priority_lock";
/// The level of automatic moves. The rain locks a pergola at this level and leaves the user's own (3) free.
constexpr uint8_t COMFORT_LEVEL = 5;
constexpr uint8_t MAX_MISSES = 5;

/// The hub's recorded exchange is protected; a derived class may name its address.
struct HubAccess : IOHomeControlComponent {
  static constexpr auto EXCHANGE = &HubAccess::exchange_recorded_;
  static constexpr auto RADIO_ALLOWED = &HubAccess::background_radio_allowed_;
  static constexpr auto NODE_ID = &HubAccess::node_id_;
};

}  // namespace

void PriorityLock::set_device_id(const std::string &device_id) {
  this->device_id_ = device_id;
  home_io_control::hex_to_bytes(device_id, this->node_, home_io_control::NODE_ID_SIZE);
}

void PriorityLock::loop() {
  if (!this->due_ || this->hub_->is_failed() || !this->hub_->is_ready() || this->hub_->radio_work_running() ||
      !(this->hub_->*HubAccess::RADIO_ALLOWED)())
    return;
  this->due_ = false;
  IoFrame request{};
  if (!home_io_control::create_priority_level_request(request, this->hub_->*HubAccess::NODE_ID, this->node_, false,
                                                      COMFORT_LEVEL))
    return;
  IoFrame reply{};
  const bool answered = (this->hub_->*HubAccess::EXCHANGE)(this->device_id_, request, reply) == RecordedAnswer::REPLY;
  const auto lock = answered ? lock_of(reply.cmd, reply.data, reply.data_len) : std::nullopt;
  if (!lock.has_value()) {
    ESP_LOGD(TAG, "%s: no lock answer (cmd %02X, first byte %02X)", this->device_id_.c_str(), reply.cmd, reply.data[0]);
    if (this->misses_ < MAX_MISSES && ++this->misses_ == MAX_MISSES)
      this->publish_("unknown", NAN);
    return;
  }
  this->misses_ = 0;
  ESP_LOGD(TAG, "%s: answer %02X, first byte %02X", this->device_id_.c_str(), reply.cmd, reply.data[0]);
  if (lock->locked) {
    ESP_LOGI(TAG, "%s: locked, data %02X %02X %02X", this->device_id_.c_str(), reply.data[0], reply.data[1],
             reply.data[2]);
  }
  this->publish_(origin_name(*lock), lock->endless ? NAN : static_cast<float>(lock->remaining_s));
}

void PriorityLock::publish_(const char *origin, float remaining_s) {
  if (this->origin_ != nullptr && (!this->origin_->has_state() || this->origin_->state != origin))
    this->origin_->publish_state(origin);
  const bool both_unknown = this->remaining_ != nullptr && this->remaining_->has_state() &&
                            std::isnan(remaining_s) && std::isnan(this->remaining_->state);
  if (this->remaining_ != nullptr && !both_unknown && !(this->remaining_->state == remaining_s))
    this->remaining_->publish_state(remaining_s);
}

void PriorityLock::dump_config() { ESP_LOGCONFIG(TAG, "Priority lock of %s", this->device_id_.c_str()); }

}  // namespace home_io_priority_lock
}  // namespace esphome
