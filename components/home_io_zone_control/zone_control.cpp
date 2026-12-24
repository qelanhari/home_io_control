#include "zone_control.h"

#include "esphome/components/home_io_control/proto_frame.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#include <algorithm>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <utility>

namespace esphome {
namespace home_io_zone_control {

using home_io_control::IoFrame;
using home_io_control::IOHomeControlComponent;
using home_io_control::RecordedAnswer;

namespace {

const char *const TAG = "home_io_zone_control";
constexpr int MAX_OFFSET = 0x03FF;
constexpr size_t BYTES_PER_LINE = 32;
/// Pause between two sessions, so the unit can serve its thermostats and another controller.
constexpr uint32_t SESSION_GAP_MS = 300;
/// A session the radio does not let through is abandoned, then closed as soon as the radio is free.
constexpr uint32_t SESSION_TIMEOUT_MS = 20000;
constexpr uint32_t CLOSE_TIMEOUT_MS = 30000;
/// CMD_TRANSFER_WRITE_OPEN: originator, class, 0, object (2), entry (2), 0, length.
constexpr size_t WRITE_OPEN_SIZE = 9;
constexpr size_t WRITE_OFFSET_AT = 5;

/// The hub's recorded exchange is protected; a derived class may name its address.
struct HubAccess : IOHomeControlComponent {
  static constexpr auto EXCHANGE = &HubAccess::exchange_recorded_;
  static constexpr auto RADIO_ALLOWED = &HubAccess::background_radio_allowed_;
  static constexpr auto NODE_ID = &HubAccess::node_id_;
};

}  // namespace

// === ZoneControl ===

// Not registered with the hub: without a supported type, the hub could start polling it.
void ZoneControl::set_device_id(const std::string &device_id) {
  this->device_id_ = device_id;
  home_io_control::hex_to_bytes(device_id, this->node_, home_io_control::NODE_ID_SIZE);
}

void ZoneControl::setup() {
  this->hub_->add_frame_listener([this](const IoFrame &frame, int16_t rssi_dbm) { this->on_foreign_frame_(frame, rssi_dbm); });
}

// A room thermostat, or the vendor hub, opening a write to the unit.
void ZoneControl::on_foreign_frame_(const IoFrame &frame, int16_t rssi_dbm) {
  for (ThermostatSilence *silence : this->silences_)
    silence->on_frame(frame.src, rssi_dbm, millis());
  const bool ours = std::equal(std::begin(frame.src), std::end(frame.src), this->hub_->*HubAccess::NODE_ID);
  if (frame.cmd != home_io_control::CMD_TRANSFER_WRITE_OPEN || ours ||
      !std::equal(std::begin(this->node_), std::end(this->node_), frame.dst) ||
      frame.data_len < WRITE_OPEN_SIZE)
    return;
  this->planner_.on_foreign_write(frame.data[WRITE_OFFSET_AT] << 8 | frame.data[WRITE_OFFSET_AT + 1], millis());
}

void ZoneControl::dump_config() {
  ESP_LOGCONFIG(TAG, "Zone Control %s, %u room(s)", this->device_id_.c_str(),
                static_cast<unsigned>(this->climates_.size()));
}

void ZoneControl::request(uint8_t zone, Setting setting, int16_t value) {
  if (!this->planner_.request(zone, setting, value, millis()))
    ESP_LOGW(TAG, "Room %u: value %d refused, out of range", zone, value);
  this->refresh_();
}

void ZoneControl::request_mode(MasterMode mode) {
  this->planner_.request_mode(mode, millis());
  this->refresh_();
}

void ZoneControl::read_entry(const std::string &tag, int offset) {
  if (offset < 0 || offset > MAX_OFFSET || this->asked_.has_value()) {
    ESP_LOGW(TAG, "RESULT tag=%s op=read offset=%04X outcome=%s status=FF length=0", tag.c_str(),
             static_cast<unsigned>(offset), this->asked_.has_value() ? "busy" : "refused");
    return;
  }
  this->asked_ = Operation{false, static_cast<uint16_t>(offset), {}};
  this->asked_tag_ = tag;
}

void ZoneControl::loop() {
  if (static_cast<int32_t>(millis() - this->next_step_ms_) < 0 || this->hub_->is_failed() || !this->hub_->is_ready())
    return;
  if (!this->session_.has_value()) {
    this->start_next_();
    return;
  }
  const uint32_t age = millis() - this->started_ms_;
  if (age > SESSION_TIMEOUT_MS)
    this->session_->abandon();
  if (this->session_->done() || age > CLOSE_TIMEOUT_MS) {
    this->finish_();
  } else if (!this->hub_->radio_work_running() && (this->hub_->*HubAccess::RADIO_ALLOWED)()) {
    this->step_();
  }
}

void ZoneControl::start_next_() {
  // An explored entry gives way to nothing but a running session: it is a person waiting at a tool.
  this->exploring_ = this->asked_.has_value();
  this->operation_ = this->exploring_ ? this->asked_ : this->planner_.next(millis());
  if (!this->operation_.has_value())
    return;
  this->session_ = this->operation_->write ? ZoneSession::write(this->operation_->offset, this->operation_->value)
                                           : ZoneSession::read(this->operation_->offset);
  this->started_ms_ = millis();
}

void ZoneControl::step_() {
  Request request;
  IoFrame frame{};
  home_io_control::init_frame(frame, true, true, false, false);
  home_io_control::set_dst(frame, this->node_);
  home_io_control::set_src(frame, this->hub_->*HubAccess::NODE_ID);
  if (!this->session_->next(request) ||
      !home_io_control::set_cmd(frame, request.cmd, request.data.data(), request.data.size())) {
    this->finish_();
    return;
  }
  IoFrame reply{};
  const bool answered = (this->hub_->*HubAccess::EXCHANGE)(this->device_id_, frame, reply) == RecordedAnswer::REPLY;
  this->session_->on_answer(reply.cmd, answered ? reply.data : nullptr, answered ? reply.data_len : 0);
  this->next_step_ms_ = millis() + this->session_->gap_ms();
  if (this->session_->done())
    this->finish_();
}

void ZoneControl::finish_() {
  const ZoneSession session = std::move(*this->session_);
  const Operation operation = std::move(*this->operation_);
  this->session_.reset();
  this->operation_.reset();
  this->next_step_ms_ = millis() + SESSION_GAP_MS;
  const Outcome outcome = session.done() ? session.outcome() : Outcome::ABORTED;
  if (this->exploring_) {
    this->log_entry_(outcome, session);
    this->asked_.reset();
    return;
  }
  ESP_LOGD(TAG, "%s %04X: %s, status %02X", operation.write ? "write" : "read", operation.offset, outcome_name(outcome),
           session.status());
  this->planner_.on_result(operation, outcome, session.value(), millis());
  if (this->planner_.failures() != this->failures_) {
    this->failures_ = this->planner_.failures();
    ESP_LOGE(TAG, "Entry %04X: the unit never took the requested value, given up", operation.offset);
  }
  this->refresh_();
}

void ZoneControl::refresh_() {
  for (ZoneClimate *climate : this->climates_)
    climate->refresh();
  if (this->mode_select_ != nullptr)
    this->mode_select_->refresh();
  if (this->master_climate_ != nullptr)
    this->master_climate_->refresh();
}

void ZoneControl::log_entry_(Outcome outcome, const ZoneSession &session) const {
  const std::vector<uint8_t> &value = session.value();
  for (size_t pos = 0; pos < value.size(); pos += BYTES_PER_LINE) {
    std::string hex;
    for (size_t i = pos; i < std::min(value.size(), pos + BYTES_PER_LINE); i++) {
      char byte[4];
      snprintf(byte, sizeof(byte), "%02X.", value[i]);
      hex += byte;
    }
    ESP_LOGI(TAG, "DATA tag=%s pos=%u hex=%s", this->asked_tag_.c_str(), static_cast<unsigned>(pos), hex.c_str());
  }
  ESP_LOGI(TAG, "RESULT tag=%s op=read offset=%04X outcome=%s status=%02X length=%u", this->asked_tag_.c_str(),
           session.offset(), outcome_name(outcome), session.status(), static_cast<unsigned>(value.size()));
}

// === ZoneClimate ===

void ZoneClimate::dump_config() {
  LOG_CLIMATE("", "Zone Control room", this);
  ESP_LOGCONFIG(TAG, "  Room number: %u", this->zone_);
}

climate::ClimateTraits ZoneClimate::traits() {
  climate::ClimateTraits traits;
  traits.add_feature_flags(climate::CLIMATE_SUPPORTS_CURRENT_TEMPERATURE | climate::CLIMATE_SUPPORTS_ACTION);
  traits.add_supported_mode(climate::CLIMATE_MODE_OFF);
  traits.add_supported_mode(climate::CLIMATE_MODE_AUTO);
  traits.set_visual_min_temperature(TARGET_MIN_DC / 10.0f);
  traits.set_visual_max_temperature(TARGET_MAX_DC / 10.0f);
  traits.set_visual_target_temperature_step(0.5f);
  traits.set_visual_current_temperature_step(0.1f);
  return traits;
}

// The request shows at once (refresh()), and goes back to what the unit reports if it is given up.
void ZoneClimate::control(const climate::ClimateCall &call) {
  const std::optional<MasterMode> master = this->parent_->intended_mode();
  if (!master.has_value()) {
    ESP_LOGW(TAG, "Room %u: the unit's mode is not known yet, request refused", this->zone_);
    this->publish_real_();
    return;
  }
  const bool cooling = master == MasterMode::COOLING;
  if (call.get_target_temperature().has_value()) {
    this->parent_->request(this->zone_, cooling ? Setting::COOLING_TARGET : Setting::HEATING_TARGET,
                           static_cast<int16_t>(std::lround(*call.get_target_temperature() * 2.0f) * 5));
  }
  if (!call.get_mode().has_value())
    return;
  const bool on = *call.get_mode() != climate::CLIMATE_MODE_OFF;
  if (master == MasterMode::STOP) {
    ESP_LOGW(TAG, "Room %u: the whole unit is stopped, request refused", this->zone_);
    this->publish_real_();
    return;
  }
  this->parent_->request(this->zone_, cooling ? Setting::COOLING_ON : Setting::HEATING_ON, on ? 1 : 0);
}

/// Takes back what the caller shows after a refusal, but never shows a room that was not read yet.
void ZoneClimate::publish_real_() {
  if (this->shown_.has_value())
    this->publish_state();
}

void ZoneClimate::refresh() {
  if (this->waiting_ != nullptr)
    this->waiting_->publish_state(this->parent_->waiting(this->zone_));
  const ZoneState real = this->parent_->zone(this->zone_);
  const ZoneState state = this->parent_->shown_zone(this->zone_);
  this->calling_ = zone_calling(real, this->calling_);
  const auto running = real.mode == MasterMode::COOLING ? climate::CLIMATE_ACTION_COOLING : climate::CLIMATE_ACTION_HEATING;
  const auto idle = real.on == true ? climate::CLIMATE_ACTION_IDLE : climate::CLIMATE_ACTION_OFF;
  const climate::ClimateAction action = this->calling_ ? running : idle;
  if (this->shown_ == state && this->shown_action_ == action)
    return;
  // Nothing before the first full read: a room shown "off" because it was not read yet would be a lie.
  if (!this->shown_.has_value() && !(state.on.has_value() && state.target_dc.has_value() && state.room_dc.has_value()))
    return;
  // A climate has no unknown mode: while the unit cannot be read, the temperatures go and the mode keeps its last value.
  this->shown_ = state;
  this->shown_action_ = action;
  this->current_temperature = state.room_dc.has_value() ? *state.room_dc / 10.0f : NAN;
  this->target_temperature = state.target_dc.has_value() ? *state.target_dc / 10.0f : NAN;
  if (state.on.has_value()) {
    this->mode = *state.on ? climate::CLIMATE_MODE_AUTO : climate::CLIMATE_MODE_OFF;
    this->action = action;
  }
  this->publish_state();
}

// === MasterClimate ===

climate::ClimateTraits MasterClimate::traits() {
  climate::ClimateTraits traits;
  traits.add_supported_mode(climate::CLIMATE_MODE_OFF);
  traits.add_supported_mode(climate::CLIMATE_MODE_HEAT);
  traits.add_supported_mode(climate::CLIMATE_MODE_COOL);
  return traits;
}

void MasterClimate::control(const climate::ClimateCall &call) {
  if (!call.get_mode().has_value())
    return;
  switch (*call.get_mode()) {
    case climate::CLIMATE_MODE_OFF:
      this->parent_->request_mode(MasterMode::STOP);
      break;
    case climate::CLIMATE_MODE_HEAT:
      this->parent_->request_mode(MasterMode::HEATING);
      break;
    case climate::CLIMATE_MODE_COOL:
      this->parent_->request_mode(MasterMode::COOLING);
      break;
    default:
      break;
  }
}

void MasterClimate::refresh() {
  static constexpr climate::ClimateMode MODES[] = {climate::CLIMATE_MODE_OFF, climate::CLIMATE_MODE_HEAT,
                                                   climate::CLIMATE_MODE_COOL};
  if (this->waiting_ != nullptr)
    this->waiting_->publish_state(this->parent_->mode_waiting());
  const std::optional<MasterMode> master = this->parent_->intended_mode();
  if (!master.has_value())
    return;
  const climate::ClimateMode mode = MODES[static_cast<size_t>(*master)];
  if (this->shown_ && this->mode == mode)
    return;
  this->shown_ = true;
  this->mode = mode;
  this->publish_state();
}

// === ThermostatSilence ===

void ThermostatSilence::set_device_id(const std::string &device_id) {
  home_io_control::hex_to_bytes(device_id, this->node_, home_io_control::NODE_ID_SIZE);
}

void ThermostatSilence::on_frame(const uint8_t *src, int16_t rssi_dbm, uint32_t now) {
  if (!std::equal(std::begin(this->node_), std::end(this->node_), src))
    return;
  this->heard_ms_ = now;
  if (rssi_dbm != ::RSSI_UNKNOWN_DBM)
    this->rssi_dbm_ = rssi_dbm;
}

void ThermostatSilence::update() {
  static constexpr uint32_t LONGEST_MS = 40u * 24 * 3600 * 1000;  // held there, so the clock's wrap cannot clear it
  const uint32_t now = millis();
  if (now - this->heard_ms_ > LONGEST_MS)
    this->heard_ms_ = now - LONGEST_MS;
  this->publish_state((now - this->heard_ms_) / 60000);
  if (this->rssi_ != nullptr && this->rssi_dbm_ != ::RSSI_UNKNOWN_DBM)
    this->rssi_->publish_state(this->rssi_dbm_);
}

// === MasterModeSelect ===

// Shown at once, like a room.
void MasterModeSelect::control(size_t index) { this->parent_->request_mode(static_cast<MasterMode>(index)); }

void MasterModeSelect::refresh() {
  const std::optional<MasterMode> mode = this->parent_->intended_mode();
  if (!mode.has_value())
    return;
  const size_t index = static_cast<size_t>(*mode);
  if (this->active_index() != std::optional<size_t>(index))
    this->publish_state(index);
}

}  // namespace home_io_zone_control
}  // namespace esphome
