#pragma once

/// The house as the tests drive it: the fake unit on the radio, the hub, the version under test, and a record of all
/// that Home Assistant is shown. The record of the running version is the reference (reference/*.tsv).

#include "controller.h"
#include "fake_unit.h"

#include <gtest/gtest.h>

#include <cmath>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <map>
#include <sstream>

namespace parity {

using esphome::climate::Climate;
using esphome::climate::ClimateAction;
using esphome::climate::ClimateMode;
using namespace esphome::climate;

constexpr uint32_t PASS_MS = 20;
/// How much later than the running version a value may show.
constexpr uint32_t LATER_MS = 3000;

/// A defect put in on purpose (PARITY_DEFECT), to check that the tests notice it.
inline bool defect(const char *name) {
  const char *wanted = std::getenv("PARITY_DEFECT");
  return wanted != nullptr && std::string(wanted) == name;
}

class House {
 public:
  /// `compare`: hold the record against the reference of the test (or write it, with PARITY_RECORD set).
  explicit House(bool compare = true, uint32_t start_ms = 200000) : clock_(start_ms), start_(start_ms), compare_(compare) {
    static constexpr uint8_t KEY[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    esphome::test_scheduler::clear();
    test::start_hub(this->hub, this->unit, HUB_ID, KEY);
    this->ha = make_controller(this->hub);
  }
  ~House() {
    EXPECT_EQ(this->unit.faults, std::vector<std::string>{});
    if (this->compare_)
      this->check_reference_();
    this->ha.reset();
    esphome::test_scheduler::clear();
  }

  // --- Time ---
  uint32_t now() const { return esphome::test_clock::peek_ms() - this->start_; }
  void run(uint32_t ms) {
    this->run_until([] { return false; }, ms);
  }
  /// Runs until `done` holds; the time it took, or a failure after `limit` ms.
  uint32_t run_until(const std::function<bool()> &done, uint32_t limit) {
    const uint32_t from = this->now();
    this->look_();
    while (!done() && this->now() - from < limit) {
      if (!this->held_(this->now()))
        this->ha->loop();
      esphome::test_scheduler::run_due();
      esphome::test_clock::advance_ms(PASS_MS);
      this->look_();
    }
    return this->now() - from;
  }
  void boot() {
    this->run(8000);
    for (int zone = 1; zone <= ROOMS; zone++)
      ASSERT_GT(this->room(zone).publish_count_, 0) << "room " << zone << " not read after 8 s";
  }

  // --- Home Assistant ---
  Climate &room(int zone) { return this->ha->room(zone); }
  void set_target(int zone, float degrees) {
    if (defect("whole_degrees"))
      degrees = std::round(degrees);
    if (defect("wrong_room"))
      zone = zone % ROOMS + 1;
    this->room(zone).make_call().set_target_temperature(degrees).perform();
  }
  void set_on(int zone, bool on) {
    this->room(zone).make_call().set_mode(on ? CLIMATE_MODE_AUTO : CLIMATE_MODE_OFF).perform();
  }
  void set_master(ClimateMode mode) { this->ha->master().make_call().set_mode(mode).perform(); }
  bool settled() {
    for (int zone = 1; zone <= ROOMS; zone++) {
      if (this->ha->waiting(zone))
        return false;
    }
    return !this->ha->master_waiting();
  }

  // --- The wall ---
  /// Somebody turns a thermostat; `heard`: the hub catches the frame.
  void wall(int zone, uint16_t table, int value, bool heard = true) {
    const uint16_t entry = table == MODE ? MODE : table + zone;
    this->unit.set(entry, value);
    this->last_wall_ = this->now();
    if (heard && !defect("deaf"))
      this->unit.overhear(THERMOSTATS[zone - 1], UNIT_ID, 0x48, FakeUnit::write_open(entry, table >= HEAT_TARGET ? 2 : 1));
  }
  void measurement(int zone, int16_t rssi = -70) {
    this->unit.overhear(THERMOSTATS[zone - 1], UNIT_ID, 0x48, FakeUnit::write_open(MEASUREMENT, 8), rssi);
  }

  test::TestableHub hub;
  FakeUnit unit;
  std::unique_ptr<Controller> ha;

 private:
  /// slow: one pass in four; pause: nothing for 15 s after a wall setting.
  bool held_(uint32_t now) const {
    return (defect("slow") && now / PASS_MS % 4 != 0) ||
           (defect("pause") && this->last_wall_.has_value() && now - *this->last_wall_ < 15000);
  }

  using Record = std::map<std::string, std::vector<std::pair<std::string, uint32_t>>>;

  static std::string degrees_(float value) {
    if (std::isnan(value))
      return "-";
    char text[16];
    snprintf(text, sizeof(text), "%.1f", value);
    return text;
  }
  void note_(const std::string &what, const std::string &value) {
    auto &seen = this->record_[what];
    if (seen.empty() || seen.back().first != value)
      seen.emplace_back(value, this->now());
  }
  void look_() {
    for (int zone = 1; zone <= ROOMS; zone++) {
      const Climate &room = this->room(zone);
      const std::string name = "room" + std::to_string(zone);
      this->note_(name + ".waiting", this->ha->waiting(zone) ? "yes" : "no");
      if (room.publish_count_ == 0)
        continue;
      this->note_(name + ".mode", std::to_string(room.mode));
      this->note_(name + ".action", std::to_string(room.action));
      this->note_(name + ".target", degrees_(room.target_temperature));
      this->note_(name + ".current", degrees_(room.current_temperature));
    }
    this->note_("master.waiting", this->ha->master_waiting() ? "yes" : "no");
    if (this->ha->master().publish_count_ > 0)
      this->note_("master.mode", std::to_string(this->ha->master().mode));
    const auto option = this->ha->mode_option();
    if (option.has_value())
      this->note_("select", std::to_string(*option));
  }

  /// The writes in the order the unit took them, without repeats.
  std::string writes_() const {
    std::ostringstream out;
    for (size_t i = 0; i < this->unit.writes.size(); i++) {
      const auto &write = this->unit.writes[i];
      if (i > 0 && this->unit.writes[i - 1].entry == write.entry && this->unit.writes[i - 1].value == write.value)
        continue;
      out << std::hex << write.entry << '=' << std::dec << write.value << ' ';
    }
    return out.str();
  }

  void check_reference_() {
    const auto *info = ::testing::UnitTest::GetInstance()->current_test_info();
    const std::string path = std::string(PARITY_REFERENCE) + "/" + info->name() + ".tsv";
    if (std::getenv("PARITY_RECORD") != nullptr) {
      std::ofstream file(path);
      for (const auto &[what, values] : this->record_) {
        for (const auto &[value, at] : values)
          file << what << '\t' << value << '\t' << at << '\n';
      }
      file << "writes\t" << this->writes_() << "\t0\n";
      file << "opens\t" << this->unit.opens << "\t0\n";
      return;
    }
    std::ifstream file(path);
    ASSERT_TRUE(file.is_open()) << "no reference " << path;
    Record wanted;
    for (std::string line; std::getline(file, line);) {
      const size_t a = line.find('\t'), b = line.rfind('\t');
      wanted[line.substr(0, a)].emplace_back(line.substr(a + 1, b - a - 1), std::stoul(line.substr(b + 1)));
    }
    EXPECT_EQ(this->writes_(), wanted["writes"].at(0).first) << "writes to the unit";
    EXPECT_LE(this->unit.opens, std::stoul(wanted["opens"].at(0).first) * 5 / 4 + 5) << "radio time";
    wanted.erase("writes");
    wanted.erase("opens");
    for (const auto &[what, values] : wanted) {
      const auto &seen = this->record_[what];
      EXPECT_EQ(line_(seen), line_(values)) << what << " shows something else";
      for (size_t i = 0; i < std::min(seen.size(), values.size()); i++) {
        if (seen[i].first == values[i].first)
          EXPECT_LE(seen[i].second, values[i].second + LATER_MS) << what << " shows " << seen[i].first << " later";
      }
    }
    for (const auto &[what, values] : this->record_)
      EXPECT_TRUE(wanted.count(what) != 0) << what << " was never shown by the running version";
  }
  static std::string line_(const std::vector<std::pair<std::string, uint32_t>> &values) {
    std::string out;
    for (const auto &[value, at] : values)
      out += value + " ";
    return out;
  }

  esphome::test_clock::ManualClock clock_;
  uint32_t start_;
  bool compare_;
  Record record_;
  std::optional<uint32_t> last_wall_;
};

}  // namespace parity
