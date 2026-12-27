#include "zone_transfer.h"

#include "../home_io_control/device_transfer_tables.h"
#include "../home_io_control/proto_value_codecs.h"

#include <algorithm>
#include <utility>

namespace esphome {
namespace home_io_zone_control {

using home_io_control::IoFrame;
using home_io_control::RecordedAnswer;
using home_io_control::TransferOutcome;
using home_io_control::TransferSession;
using home_io_control::TransferWriteEntry;
using home_io_control::TransferWriteOutcome;
using home_io_control::TransferWriteSession;

namespace {

constexpr const auto &RECIPE = home_io_control::TRANSFER_RECIPES[home_io_control::TRANSFER_RECIPE_ZONE_CONTROL];

/// The row of the write table; one that is not in the table gives an entry the session refuses.
TransferWriteEntry write_entry(uint16_t offset) {
  const auto &entries = home_io_control::TRANSFER_ZONE_CONTROL_WRITES;
  const auto *const found = std::find_if(entries.begin(), entries.end(),
                                         [offset](const TransferWriteEntry &entry) { return entry.offset == offset; });
  return found != entries.end() ? *found : TransferWriteEntry{};
}

Outcome outcome_of(TransferOutcome outcome) {
  switch (outcome) {
    case TransferOutcome::READ:
      return Outcome::OK;
    case TransferOutcome::DECLINED:
      return Outcome::DECLINED;
    case TransferOutcome::NO_ANSWER:
      return Outcome::NO_ANSWER;
    default:
      return Outcome::FAILED;
  }
}

Outcome outcome_of(TransferWriteOutcome outcome) {
  switch (outcome) {
    case TransferWriteOutcome::WRITTEN:
      return Outcome::OK;
    case TransferWriteOutcome::DECLINED:
      return Outcome::DECLINED;
    case TransferWriteOutcome::NO_ANSWER:
      return Outcome::NO_ANSWER;
    default:
      return Outcome::FAILED;
  }
}

}  // namespace

ZoneTransfer::ZoneTransfer(Operation operation)
    : operation_(std::move(operation)), session_(session_for_(this->operation_)) {}

ZoneTransfer::Session ZoneTransfer::session_for_(const Operation &operation) {
  if (!operation.write)
    return TransferSession(RECIPE, operation.offset);
  const TransferWriteEntry entry = write_entry(operation.offset);
  // The planner's bytes are the entry's own encoding; the session wants the value they stand for.
  const std::optional<float> value = home_io_control::decode_value(entry.form, operation.value);
  return TransferWriteSession(value.has_value() ? entry : TransferWriteEntry{}, value.value_or(0.0F));
}

bool ZoneTransfer::next_request(const uint8_t *own, const uint8_t *dst, IoFrame &request) {
  return !this->silent_ &&
         std::visit([&](auto &session) { return session.next_request(own, dst, /*low_power=*/false, request); },
                    this->session_);
}

void ZoneTransfer::on_answer(RecordedAnswer answer, const IoFrame &reply) {
  const IoFrame *const received = answer == RecordedAnswer::REPLY ? &reply : nullptr;
  if (auto *const reading = std::get_if<TransferSession>(&this->session_)) {
    // A unit that is off answers no open: the second one would only block the loop for some seconds more.
    this->silent_ = received == nullptr && reading->gap_before_request_ms() == RECIPE.open_gap_ms;
    reading->on_answer(received, answer == RecordedAnswer::ACCEPTED_NO_REPLY);
  } else {
    std::get<TransferWriteSession>(this->session_).on_answer(received);
  }
}

void ZoneTransfer::abandon() {
  std::visit([](auto &session) { session.abandon(); }, this->session_);
}

uint32_t ZoneTransfer::gap_ms() const {
  const auto *const reading = std::get_if<TransferSession>(&this->session_);
  return reading != nullptr ? reading->gap_before_request_ms() : RECIPE.step_gap_ms;
}

bool ZoneTransfer::done() const {
  return this->silent_ || std::visit([](const auto &session) { return session.done(); }, this->session_);
}

Outcome ZoneTransfer::outcome() const {
  if (this->silent_)
    return Outcome::NO_ANSWER;
  return std::visit([](const auto &session) { return outcome_of(session.outcome()); }, this->session_);
}

const char *ZoneTransfer::outcome_name() const {
  if (this->silent_)
    return home_io_control::transfer_outcome_name(TransferOutcome::NO_ANSWER);
  if (const auto *const reading = std::get_if<TransferSession>(&this->session_))
    return home_io_control::transfer_outcome_name(reading->outcome());
  return home_io_control::transfer_write_outcome_name(std::get<TransferWriteSession>(this->session_).outcome());
}

uint8_t ZoneTransfer::status() const {
  return std::visit([](const auto &session) { return session.open().status; }, this->session_);
}

std::vector<uint8_t> ZoneTransfer::value() const {
  const auto *const reading = std::get_if<TransferSession>(&this->session_);
  return reading != nullptr ? reading->data() : std::vector<uint8_t>{};
}

}  // namespace home_io_zone_control
}  // namespace esphome
