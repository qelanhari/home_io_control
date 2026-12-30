#include "io_zone.h"

#include "esphome/components/home_io_control/proto_frame.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <algorithm>
#include <cinttypes>

namespace esphome {
namespace io_zone {

using home_io_control::IoFrame;
using home_io_control::IOHomeControlComponent;
using home_io_control::RecordedAnswer;

namespace {

const char *const TAG = "io_zone";
constexpr int MAX_OFFSET = 0x03FF;
constexpr size_t BYTES_PER_LINE = 32;
/// Une session que la radio ne laisse pas avancer est abandonnée, puis fermée dès que la radio se libère.
constexpr uint32_t SESSION_TIMEOUT_MS = 20000;
constexpr uint32_t CLOSE_TIMEOUT_MS = 30000;

/// L'échange journalisé du hub est protégé : une classe dérivée peut en nommer l'adresse, sans fork du composant.
struct HubAccess : IOHomeControlComponent {
  static constexpr auto EXCHANGE = &HubAccess::exchange_recorded_;
  static constexpr auto RADIO_ALLOWED = &HubAccess::background_radio_allowed_;
  static constexpr auto NODE_ID = &HubAccess::node_id_;
};

bool parse_hex_value(const std::string &hex, std::vector<uint8_t> &out) {
  if (hex.empty() || hex.size() % 2 != 0 || hex.size() > 2 * sizeof(uint32_t))
    return false;
  out.resize(hex.size() / 2);
  return parse_hex(hex, out.data(), out.size());  // faux si un caractère n'est pas hexadécimal
}

}  // namespace

// L'appareil n'est pas inscrit au hub : sans type connu, le hub pourrait se mettre à l'interroger.
void IoZone::set_device_id(const std::string &device_id) {
  this->device_id_ = device_id;
  home_io_control::hex_to_bytes(device_id, this->node_, home_io_control::NODE_ID_SIZE);
}

bool IoZone::radio_free_() const {
  return !this->hub_->radio_work_running() && (this->hub_->*HubAccess::RADIO_ALLOWED)();
}

void IoZone::dump_config() {
  ESP_LOGCONFIG(TAG, "Zone Control %s, %u entrée(s) inscriptible(s)", this->device_id_.c_str(),
                static_cast<unsigned>(this->writable_.size()));
  for (const WritableEntry &entry : this->writable_) {
    ESP_LOGCONFIG(TAG, "  %04X longueur %u, %" PRIu32 " à %" PRIu32, entry.offset, entry.length, entry.min, entry.max);
  }
}

void IoZone::start_read(const std::string &tag, int offset) {
  if (offset < 0 || offset > MAX_OFFSET) {
    this->refuse_(tag, "read", offset, "refused");
    return;
  }
  this->start_(tag, "read", ZoneSession::read(offset));
}

void IoZone::start_write(const std::string &tag, int offset, const std::string &hex) {
  std::vector<uint8_t> value;
  if (offset < 0 || offset > MAX_OFFSET || !parse_hex_value(hex, value) ||
      !write_allowed(this->writable_, offset, value)) {
    this->refuse_(tag, "write", offset, "refused");
    return;
  }
  this->start_(tag, "write", ZoneSession::write(offset, value));
}

void IoZone::refuse_(const std::string &tag, const char *op, int offset, const char *reason) {
  ESP_LOGW(TAG, "RESULT tag=%s op=%s offset=%04X outcome=%s status=FF length=0", tag.c_str(), op, offset, reason);
}

void IoZone::start_(const std::string &tag, const char *op, ZoneSession session) {
  if (this->session_.has_value() || this->hub_->is_failed() || !this->hub_->is_ready()) {
    this->refuse_(tag, op, session.offset(), this->session_.has_value() ? "busy" : "radio_down");
    return;
  }
  this->tag_ = tag;
  this->op_ = op;
  this->session_ = std::move(session);
  this->started_ms_ = this->next_step_ms_ = millis();
}

void IoZone::loop() {
  if (!this->session_.has_value() || static_cast<int32_t>(millis() - this->next_step_ms_) < 0)
    return;
  const uint32_t age = millis() - this->started_ms_;
  if (age > SESSION_TIMEOUT_MS)
    this->session_->abandon();
  if (this->session_->done() || age > CLOSE_TIMEOUT_MS) {
    this->report_();
  } else if (this->radio_free_()) {
    this->step_();
  }
}

void IoZone::step_() {
  Request request;
  if (!this->session_->next(request)) {
    this->report_();
    return;
  }
  IoFrame frame{};
  home_io_control::init_frame(frame, true, true, false, false);
  home_io_control::set_dst(frame, this->node_);
  home_io_control::set_src(frame, this->hub_->*HubAccess::NODE_ID);
  if (!home_io_control::set_cmd(frame, request.cmd, request.data.data(), request.data.size())) {
    this->report_();
    return;
  }
  IoFrame reply{};
  const bool answered = (this->hub_->*HubAccess::EXCHANGE)(this->device_id_, frame, reply) == RecordedAnswer::REPLY;
  this->session_->on_answer(reply.cmd, answered ? reply.data : nullptr, answered ? reply.data_len : 0);
  this->next_step_ms_ = millis() + this->session_->gap_ms();
  if (this->session_->done())
    this->report_();
}

void IoZone::report_() {
  const ZoneSession session = std::move(*this->session_);
  this->session_.reset();
  const Outcome outcome = session.done() ? session.outcome() : Outcome::ABORTED;
  const std::vector<uint8_t> &value = session.value();
  for (size_t pos = 0; pos < value.size(); pos += BYTES_PER_LINE) {
    std::string hex;
    for (size_t i = pos; i < std::min(value.size(), pos + BYTES_PER_LINE); i++) {
      char byte[4];
      snprintf(byte, sizeof(byte), "%02X.", value[i]);
      hex += byte;
    }
    ESP_LOGI(TAG, "DATA tag=%s pos=%u hex=%s", this->tag_.c_str(), static_cast<unsigned>(pos), hex.c_str());
  }
  ESP_LOGI(TAG, "RESULT tag=%s op=%s offset=%04X outcome=%s status=%02X length=%u", this->tag_.c_str(), this->op_,
           session.offset(), outcome_name(outcome), session.status(), static_cast<unsigned>(value.size()));
}

}  // namespace io_zone
}  // namespace esphome
