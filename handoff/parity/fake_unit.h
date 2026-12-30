#pragma once

/// A simulated Atlantic Zone Control, answering the hub frame by frame. The answers copy the ones recorded on the real
/// unit (claude-ha/esphome/observe/*.log): empty prepare, blocks numbered downwards, status 6 while it serves another
/// controller, 41 FF FF then 40 when an entry is read back after a write, 81 FF FF for the side that does not run.

#include "proto_frame.h"
#include "stubs/radio_test_common.h"
#include "test_helpers.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <deque>
#include <map>
#include <string>
#include <vector>

namespace parity {

using namespace esphome::home_io_control;
using Bytes = std::vector<uint8_t>;

constexpr uint8_t HUB_ID[NODE_ID_SIZE] = {0xC0, 0xFF, 0xEE};
constexpr uint8_t UNIT_ID[NODE_ID_SIZE] = {0xA1, 0xB2, 0xC3};
constexpr uint8_t OTHER_ID[NODE_ID_SIZE] = {0x12, 0x34, 0x56};
constexpr int ROOMS = 5;
constexpr uint8_t THERMOSTATS[ROOMS][NODE_ID_SIZE] = {
    {0xD0, 0, 1}, {0xD0, 0, 2}, {0xD0, 0, 3}, {0xD0, 0, 4}, {0xD0, 0, 5}};

constexpr uint16_t MODE = 0x0027, ROOM_TEMP = 0x0189, HEAT_ON = 0x01BB, COOL_ON = 0x01CC, HEAT_TARGET = 0x01E4,
                   COOL_TARGET = 0x01F5, MEASUREMENT = 0x019F;

class FakeUnit : public MockRadio {
 public:
  struct Write {
    uint32_t at;
    uint16_t entry;
    int value;
  };

  FakeUnit() {
    this->set_model_tx_airtime(true);
    this->set_rx_latency_ms(20);
    const int heat[] = {220, 160, 190, 190, 190}, cool[] = {260, 265, 265, 270, 260}, room[] = {225, 216, 209, 232, 210};
    this->values_[MODE] = 1;
    for (int i = 1; i <= 8; i++) {
      const bool real = i <= ROOMS;
      this->values_[HEAT_ON + i] = this->values_[COOL_ON + i] = 0;
      this->values_[HEAT_TARGET + i] = real ? heat[i - 1] : 0;
      this->values_[COOL_TARGET + i] = real ? cool[i - 1] : 0;
      this->values_[ROOM_TEMP + i] = real ? room[i - 1] : 0;
    }
  }

  // --- What happens in the house ---
  int get(uint16_t entry) {
    this->settle_();
    return this->values_.at(entry);
  }
  /// Set by the unit itself, or by somebody the hub does not hear.
  void set(uint16_t entry, int value) {
    this->settle_();
    this->store_(entry, value);
  }
  void busy_for(uint32_t ms) {
    this->busy_ = true;
    this->busy_until_ = now_() + ms;
  }
  void silent(bool on) { this->silent_ = on; }
  /// How long an accepted value keeps reading as the old one.
  void set_delay(uint32_t ms) { this->delay_ = ms; }
  /// Lose the unit's answer to the next request with this command, `times` times.
  void lose_answers(uint8_t cmd, int times) { this->lost_[cmd] = times; }

  /// A frame of another controller, heard while the hub is idle.
  void overhear(const uint8_t *src, const uint8_t *dst, uint8_t cmd, const Bytes &data, int16_t rssi = -70) {
    IoFrame frame{};
    init_frame(frame, true, true, false, false);
    set_dst(frame, dst);
    set_src(frame, src);
    if (!set_cmd(frame, cmd, data.data(), data.size()))
      this->faults.push_back("bad overheard frame");
    this->heard_.push_back({test::make_rx_packet(frame), rssi});
  }
  /// The frame that opens a write of `entry`, as a room thermostat sends it.
  static Bytes write_open(uint16_t entry, uint8_t length) {
    return {0x00, 0x0C, 0x00, 0x10, 0x01, static_cast<uint8_t>(entry >> 8), static_cast<uint8_t>(entry), 0x00, length};
  }

  bool check_for_packet(RadioRxPacket &packet) override {
    if (this->heard_.empty())
      return false;
    packet = this->heard_.front().first;
    this->set_last_capture_rssi(this->heard_.front().second);
    this->heard_.pop_front();
    return true;
  }

  // --- What the hub did ---
  std::vector<Write> writes;
  size_t opens{0}, unclosed{0};
  std::vector<std::string> faults;  ///< Requests the real unit would not understand.

  TxResult send_packet(const uint8_t *data, uint8_t len, const RadioTxConfig &config) override {
    const TxResult result = MockRadio::send_packet(data, len, config);
    IoFrame request{};
    if (parse(data, len, request) && std::equal(UNIT_ID, UNIT_ID + NODE_ID_SIZE, request.dst))
      this->answer_(request);
    return result;
  }

 private:
  static uint32_t now_() { return esphome::test_clock::peek_ms(); }
  static bool due_(uint32_t at) { return static_cast<int32_t>(now_() - at) >= 0; }
  static bool wide_(uint16_t entry) {
    return entry >= HEAT_TARGET || (entry >= ROOM_TEMP && entry <= ROOM_TEMP + 8);
  }
  static bool table_(uint16_t entry) {
    return entry == ROOM_TEMP || entry == HEAT_ON || entry == COOL_ON || entry == HEAT_TARGET || entry == COOL_TARGET;
  }

  void store_(uint16_t entry, int value) {
    if (entry == MODE && this->values_[MODE] == 0 && value != 0) {
      const uint16_t side = value == 2 ? COOL_ON : HEAT_ON;
      this->rooms_on_at_ = now_() + 15000;  // the unit's own doing
      this->rooms_on_side_ = side;
    }
    if (entry == MODE && value == 0)
      this->rooms_on_side_ = 0;
    this->values_[entry] = value;
  }
  void settle_() {
    while (!this->late_.empty() && due_(this->late_.front().at)) {
      const Write write = this->late_.front();
      this->late_.pop_front();
      this->store_(write.entry, write.value);
    }
    if (this->rooms_on_side_ != 0 && due_(this->rooms_on_at_)) {
      for (int i = 1; i <= ROOMS; i++)
        this->values_[this->rooms_on_side_ + i] = 1;
      this->rooms_on_side_ = 0;
    }
  }

  Bytes read_(uint16_t entry) {
    const bool cooling = this->values_[MODE] == 2;
    if ((cooling && entry >= HEAT_TARGET && entry <= HEAT_TARGET + 8) || (!cooling && entry >= COOL_TARGET))
      return {0x81, 0xFF, 0xFF};
    if (!table_(entry) && this->receipt_ > 0 && entry == this->receipt_entry_)
      return this->receipt_-- == 2 ? (wide_(entry) ? Bytes{0x41, 0xFF, 0xFF} : Bytes{0x41, 0xFF}) : Bytes{0x40};
    Bytes out{0x80};
    const auto add = [&](int value) {
      if (wide_(entry + (table_(entry) ? 1 : 0)))
        out.push_back(static_cast<uint8_t>(value >> 8));
      out.push_back(static_cast<uint8_t>(value));
    };
    if (table_(entry)) {
      for (int i = 1; i <= 8; i++)
        add(this->values_[entry + i]);
      out.resize(1 + 16 * (out.size() - 1) / 8, 0xFF);  // sixteen entries, eight of them rooms
    } else if (this->values_.count(entry) != 0) {
      add(this->values_[entry]);
    } else {
      return {};
    }
    return out;
  }

  void reply_(const IoFrame &request, const Bytes &data) {
    const auto lost = this->lost_.find(request.cmd);
    if (lost != this->lost_.end() && lost->second > 0) {
      lost->second--;
      return;
    }
    IoFrame reply{};
    init_frame(reply, false, true, false, false);
    set_dst(reply, request.src);
    set_src(reply, UNIT_ID);
    if (!set_cmd(reply, request.cmd + 1, data.data(), data.size()))
      this->faults.push_back("reply too long");
    this->queue_rx(test::make_rx_packet(reply));
  }

  void answer_(const IoFrame &request) {
    this->settle_();
    if (this->silent_)
      return;
    const uint8_t *d = request.data;
    if (request.cmd == 0x46 || request.cmd == 0x48) {
      if (request.data_len != 9 || d[1] != 0x0C || d[3] != 0x10 || d[4] < 1 || d[4] > 2) {
        this->faults.push_back("bad open");
        return;
      }
      this->opens++;
      this->busy_ = this->busy_ && !due_(this->busy_until_);
      if (this->busy_) {
        this->reply_(request, {0x00, 0x06, 0x00, 0x00});
        return;
      }
      if (this->open_ && request.cmd == 0x46 && d[4] == 1)
        this->unclosed++;
      this->entry_ = d[5] << 8 | d[6];
      this->writing_ = request.cmd == 0x48;
      if (this->writing_) {
        this->begin_();
        this->reply_(request, {this->handle_, 0x00, 0x00, d[8]});
      } else if (d[4] == 1) {
        this->reply_(request, {0x00, 0x00, 0x00, 0x00});
      } else {
        this->value_ = this->read_(this->entry_);
        this->begin_();
        const uint8_t status = this->value_.empty() ? 7 : 1;
        this->reply_(request, {this->handle_, status, 0x00, static_cast<uint8_t>(this->value_.size())});
      }
      return;
    }
    if (request.cmd != 0x4A || request.data_len < 3 || d[0] != this->handle_) {
      this->faults.push_back("unknown request or handle");
      return;
    }
    const int block = d[1] << 8 | d[2];
    if (block == 0) {
      this->open_ = false;
      this->reply_(request, {d[0], 0, 0});
    } else if (this->writing_) {
      this->take_(d + 3, request.data_len - 3);
      this->reply_(request, {d[0], d[1], d[2]});
    } else {
      const size_t blocks = (this->value_.size() + 17) / 18, from = (blocks - block) * 18;
      Bytes out{d[0], d[1], d[2]};
      out.insert(out.end(), this->value_.begin() + from,
                 this->value_.begin() + std::min(from + 18, this->value_.size()));
      this->reply_(request, out);
    }
  }
  void begin_() {
    this->open_ = true;
    this->handle_ = this->handle_ % 0x7F + 1;
  }
  void take_(const uint8_t *data, size_t length) {
    const bool known = this->entry_ == MODE || (this->values_.count(this->entry_) != 0 && this->entry_ > HEAT_ON);
    if (!known || length != (wide_(this->entry_) ? 2u : 1u)) {
      this->faults.push_back("bad write");
      return;
    }
    const int value = length == 2 ? data[0] << 8 | data[1] : data[0];
    this->writes.push_back({now_(), this->entry_, value});
    this->late_.push_back({now_() + this->delay_, this->entry_, value});
    this->receipt_ = 2;
    this->receipt_entry_ = this->entry_;
  }

  std::map<uint16_t, int> values_;
  std::map<uint8_t, int> lost_;
  std::deque<Write> late_;
  std::deque<std::pair<RadioRxPacket, int16_t>> heard_;
  Bytes value_;
  uint32_t busy_until_{0}, delay_{0}, rooms_on_at_{0};
  uint16_t rooms_on_side_{0}, entry_{0}, receipt_entry_{0};
  int receipt_{0};
  uint8_t handle_{0x20};
  bool busy_{false}, silent_{false}, open_{false}, writing_{false};
};

}  // namespace parity
