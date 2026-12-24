/// Host tests of the Zone Control planner, against a unit that behaves like the recorded one: it declines while busy,
/// answers the first read after a write with one byte, and shows an accepted value late.
/// Plain asserts, so it builds with a compiler alone.
#include "zone_planner.h"

#include "light_report.h"
#include "lock_answer.h"
#include "press_watch.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>

using namespace esphome::home_io_zone_control;
using Bytes = std::vector<uint8_t>;

#define CHECK(condition) \
  do { \
    if (!(condition)) { \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
      std::exit(1); \
    } \
  } while (0)

namespace {

struct Unit {
  std::map<uint16_t, Bytes> tables{
      {0x0027, {0x80, 1}},
      {0x01BB, Bytes(9)},
      {0x01CC, Bytes(9)},
      {0x01F5, {0x80, 1, 4, 1, 9, 1, 9, 1, 14, 1, 4, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF}},
      {0x01E4, {0x80, 0, 0xDC, 0, 0xA0, 0, 0xBE, 0, 0xBE, 0, 0xBE, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF}},
      {0x0189, {0x80, 0, 0xE1, 0, 0xD8, 0, 0xD1, 0, 0xE8, 0, 0xD2, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF}}};
  std::vector<Operation> log;
  uint32_t busy_until{0};
  uint32_t delay{0};  // how long an accepted value keeps reading as the old one
  bool receipt{false};
  struct Late {
    uint32_t at;
    uint16_t offset;
    Bytes value;
  };
  std::vector<Late> late;

  Unit() { tables[0x01BB][0] = tables[0x01CC][0] = 0x80; }
  static uint16_t table_of(uint16_t entry) {
    for (const uint16_t table : {0x01F5, 0x01E4, 0x01CC, 0x01BB}) {
      if (entry > table)
        return table;
    }
    return entry;
  }
  static size_t width_of(uint16_t table) { return table >= 0x01E4 ? 2 : 1; }
  uint8_t *cell(uint16_t entry) {
    const uint16_t table = table_of(entry);
    return &tables[table][entry == table ? 1 : 1 + (entry - table - 1) * width_of(table)];
  }

  Outcome run(const Operation &op, Bytes &out, uint32_t now) {
    log.push_back(op);
    out.clear();
    for (const Late &item : late) {
      if (static_cast<int32_t>(now - item.at) >= 0)
        std::copy(item.value.begin(), item.value.end(), cell(item.offset));
    }
    if (static_cast<int32_t>(now - busy_until) < 0)
      return Outcome::DECLINED;
    if (op.write) {
      late.push_back({now + delay, op.offset, op.value});
      receipt = true;
      return Outcome::OK;
    }
    const bool other_side = tables[0x0027][1] == 2 ? op.offset == 0x01E4 : op.offset == 0x01F5;
    if (other_side) {
      out = {0x81, 0xFF, 0xFF};
      return Outcome::OK;
    }
    if (const auto table = tables.find(op.offset); table != tables.end()) {
      out = table->second;
      return Outcome::OK;
    }
    if (receipt) {
      receipt = false;
      out = {0x40};
      return Outcome::OK;
    }
    out = {0x80};
    const size_t width = width_of(table_of(op.offset));
    out.insert(out.end(), cell(op.offset), cell(op.offset) + width);
    return Outcome::OK;
  }
};

/// Runs planner and unit for `duration` ms; returns the time the clock reached.
uint32_t run(ZonePlanner &planner, Unit &unit, uint32_t now, uint32_t duration) {
  for (const uint32_t end = now + duration; static_cast<int32_t>(end - now) > 0; now += 50) {
    if (const auto op = planner.next(now)) {
      Bytes value;
      const Outcome outcome = unit.run(*op, value, now);
      now += 600;
      planner.on_result(*op, outcome, value, now);
    }
  }
  return now;
}

void reads_every_table_then_waits_for_the_refresh() {
  ZonePlanner planner;
  Unit unit;
  uint32_t now = run(planner, unit, 1000, 5000);
  CHECK(unit.log.size() == 4);
  CHECK(planner.zone(1).room_dc == 225 && planner.zone(1).target_dc == 220 && planner.zone(1).on == false);
  CHECK(planner.zone(4).room_dc == 232);
  CHECK(!planner.zone(6).room_dc.has_value());
  run(planner, unit, now, 30000);
  CHECK(unit.log.size() == 8);
}

void a_request_is_written_read_back_and_shown() {
  ZonePlanner planner;
  Unit unit;
  uint32_t now = run(planner, unit, 0, 5000);
  unit.log.clear();
  CHECK(planner.request(4, Setting::HEATING_TARGET, 200, now));
  CHECK(planner.request(4, Setting::HEATING_ON, 1, now));
  run(planner, unit, now, 8000);
  CHECK(unit.log[0].write && unit.log[0].offset == 0x01E8 && unit.log[0].value == (Bytes{0, 200}));
  CHECK(unit.log[1].write && unit.log[1].offset == 0x01BF && unit.log[1].value == (Bytes{1}));
  CHECK(planner.zone(4).target_dc == 200 && planner.zone(4).on == true);
  CHECK(!planner.pending(4, Setting::HEATING_TARGET) && !planner.pending(4, Setting::HEATING_ON));
  CHECK(planner.zone(3).target_dc == 190 && planner.zone(5).target_dc == 190);
}

void a_late_value_is_not_written_again_at_once() {
  ZonePlanner planner;
  Unit unit;
  unit.delay = 4000;
  uint32_t now = run(planner, unit, 0, 5000);
  unit.log.clear();
  planner.request(4, Setting::HEATING_TARGET, 200, now);
  run(planner, unit, now, 12000);
  CHECK(planner.zone(4).target_dc == 200 && !planner.pending(4, Setting::HEATING_TARGET));
  size_t writes = 0;
  for (const Operation &op : unit.log)
    writes += op.write;
  CHECK(writes == 1);
}

void a_busy_unit_is_asked_until_it_takes_the_value() {
  ZonePlanner planner;
  Unit unit;
  uint32_t now = run(planner, unit, 0, 5000);
  unit.busy_until = now + 60000;
  planner.request(4, Setting::HEATING_TARGET, 200, now);
  now = run(planner, unit, now, 55000);
  CHECK(planner.zone(4).target_dc == 190 && planner.pending(4, Setting::HEATING_TARGET));
  size_t writes = 0;
  for (const Operation &op : unit.log)
    writes += op.write;
  CHECK(writes >= 5 && writes <= 9);  // spaced out, not every 1.5 s
  run(planner, unit, now, 15000);
  CHECK(planner.zone(4).target_dc == 200 && planner.failures() == 0);
}

void a_unit_that_never_takes_it_is_given_up_and_goes_unknown() {
  ZonePlanner planner;
  Unit unit;
  uint32_t now = run(planner, unit, 0, 5000);
  unit.busy_until = now + 1000000;
  planner.request(4, Setting::HEATING_TARGET, 200, now);
  now = run(planner, unit, now, 135000);  // the budget, then the last spaced retry
  CHECK(planner.failures() == 1 && !planner.pending(4, Setting::HEATING_TARGET));
  run(planner, unit, now, 200000);
  CHECK(planner.zone(4) == ZoneState{});
}

void the_last_request_wins_even_during_a_write() {
  ZonePlanner planner;
  Unit unit;
  uint32_t now = run(planner, unit, 0, 5000);
  planner.request(4, Setting::HEATING_TARGET, 200, now);
  const auto op = planner.next(now);
  CHECK(op.has_value() && op->write);
  Bytes value;
  const Outcome outcome = unit.run(*op, value, now);
  planner.request(4, Setting::HEATING_TARGET, 180, now);
  planner.on_result(*op, outcome, value, now + 600);
  run(planner, unit, now + 600, 10000);
  CHECK(planner.zone(4).target_dc == 180);
}

void a_value_set_on_the_wall_wins() {
  ZonePlanner planner;
  Unit unit;
  uint32_t now = run(planner, unit, 0, 5000);
  unit.log.clear();
  planner.request(4, Setting::HEATING_TARGET, 200, now);
  now = run(planner, unit, now, 600);
  CHECK(unit.log.size() == 1 && unit.log[0].write);
  unit.late.push_back({now, 0x01E8, {0, 220}});
  run(planner, unit, now, 40000);
  CHECK(planner.zone(4).target_dc == 220 && !planner.pending(4, Setting::HEATING_TARGET) && planner.failures() == 0);
  for (size_t i = 1; i < unit.log.size(); i++)
    CHECK(!unit.log[i].write);
}

void a_replaced_request_is_not_taken_for_somebody_else() {
  ZonePlanner planner;
  Unit unit;
  unit.delay = 3000;
  uint32_t now = run(planner, unit, 0, 5000);
  planner.request(4, Setting::HEATING_TARGET, 200, now);
  now = run(planner, unit, now, 600);
  planner.request(4, Setting::HEATING_TARGET, 180, now);
  run(planner, unit, now, 15000);
  CHECK(planner.zone(4).target_dc == 180 && !planner.pending(4, Setting::HEATING_TARGET));
}

void a_silent_unit_is_left_until_the_next_refresh() {
  ZonePlanner planner;
  size_t asked = 0;
  for (uint32_t now = 0; now < 29000; now += 50) {
    if (const auto op = planner.next(now)) {
      asked++;
      planner.on_result(*op, Outcome::NO_ANSWER, {}, now);
    }
  }
  CHECK(asked == 4);
}

void a_silent_prepare_ends_the_session() {
  ZoneSession session = ZoneSession::read(0x01BB);
  session.on_answer(0, nullptr, 0);
  CHECK(session.done() && session.outcome() == Outcome::NO_ANSWER);
}

void out_of_range_requests_are_refused() {
  ZonePlanner planner;
  CHECK(!planner.request(4, Setting::HEATING_TARGET, 159, 0));
  CHECK(!planner.request(4, Setting::HEATING_TARGET, 301, 0));
  CHECK(!planner.request(4, Setting::HEATING_ON, 2, 0));
  CHECK(!planner.request(0, Setting::HEATING_ON, 1, 0));
  CHECK(!planner.request(9, Setting::HEATING_ON, 1, 0));
}

void a_foreign_write_reads_what_it_changed() {
  ZonePlanner planner;
  Unit unit;
  uint32_t now = run(planner, unit, 0, 5000);
  unit.log.clear();
  unit.tables[0x01BB][5] = 1;
  planner.on_foreign_write(0x01C0, now);
  run(planner, unit, now, 1000);
  CHECK(unit.log.empty());  // their session first
  run(planner, unit, now, 4000);
  CHECK(unit.log.size() == 1 && unit.log[0].offset == 0x01BB);
  CHECK(planner.zone(5).on == true);
}

void thermostat_measurements_add_no_reads() {
  size_t reads[2];
  for (const bool foreign : {false, true}) {
    ZonePlanner planner;
    Unit unit;
    uint32_t now = 0;
    for (int i = 0; i < 50; i++) {
      now = run(planner, unit, now, 12000);
      if (foreign)
        planner.on_foreign_write(0x019F, now);
    }
    reads[foreign] = unit.log.size();
  }
  CHECK(reads[1] <= reads[0] + 4);
}

void cooling_shows_and_sets_its_own_side() {
  ZonePlanner planner;
  Unit unit;
  unit.tables[0x0027][1] = 2;
  uint32_t now = run(planner, unit, 0, 6000);
  CHECK(planner.mode() == MasterMode::COOLING);
  CHECK(planner.zone(4).target_dc == 270 && planner.zone(4).on == false);
  unit.log.clear();
  planner.request(4, Setting::COOLING_TARGET, 275, now);
  planner.request(4, Setting::COOLING_ON, 1, now);
  now = run(planner, unit, now, 8000);
  CHECK(unit.log[0].offset == 0x01F9 && unit.log[0].value == (Bytes{1, 19}));
  CHECK(unit.log[1].offset == 0x01D0 && unit.log[1].value == (Bytes{1}));
  CHECK(planner.zone(4).target_dc == 275 && planner.zone(4).on == true);
  CHECK(unit.tables[0x01BB][4] == 0 && unit.tables[0x01E4][8] == 0xBE);
}

void a_mode_change_is_verified_and_shows_the_other_side() {
  ZonePlanner planner;
  Unit unit;
  unit.delay = 2000;
  uint32_t now = run(planner, unit, 0, 5000);
  unit.log.clear();
  planner.request_mode(MasterMode::COOLING, now);
  now = run(planner, unit, now, 12000);
  CHECK(unit.log[0].write && unit.log[0].offset == 0x0027 && unit.log[0].value == (Bytes{2}));
  size_t writes = 0;
  for (const Operation &op : unit.log)
    writes += op.write;
  CHECK(writes == 1 && unit.log.size() < 14);  // verified without a flood of reads
  CHECK(planner.mode() == MasterMode::COOLING && planner.zone(1).target_dc == 260 && planner.failures() == 0);
}

void stop_shows_every_room_off() {
  ZonePlanner planner;
  Unit unit;
  unit.tables[0x01BB][4] = 1;
  uint32_t now = run(planner, unit, 0, 5000);
  CHECK(planner.zone(4).on == true);
  planner.request_mode(MasterMode::STOP, now);
  run(planner, unit, now, 8000);
  CHECK(planner.mode() == MasterMode::STOP && planner.zone(4).on == false && planner.zone(4).target_dc == 190);
}

void a_request_for_the_side_that_stopped_is_dropped() {
  ZonePlanner planner;
  Unit unit;
  uint32_t now = run(planner, unit, 0, 5000);
  unit.busy_until = now + 3000;
  planner.request(4, Setting::HEATING_ON, 1, now);
  now = run(planner, unit, now, 700);
  unit.busy_until = 0;
  planner.request_mode(MasterMode::COOLING, now - 5000);
  planner.on_result({false, 0x0027, {}}, Outcome::OK, {0x80, 2}, now);
  run(planner, unit, now, 8000);
  CHECK(!planner.pending(4, Setting::HEATING_ON) && planner.failures() == 1);  // dropped, and said
}

void a_request_after_a_mode_request_goes_to_the_new_side() {
  ZonePlanner planner;
  Unit unit;
  unit.delay = 2000;
  uint32_t now = run(planner, unit, 0, 5000);
  unit.log.clear();
  planner.request_mode(MasterMode::COOLING, now);
  CHECK(planner.intended_mode() == MasterMode::COOLING && planner.mode() == MasterMode::HEATING);
  planner.request(1, Setting::COOLING_TARGET, 255, now);
  now = run(planner, unit, now, 15000);
  CHECK(planner.mode() == MasterMode::COOLING && planner.zone(1).target_dc == 255);
  CHECK(unit.tables[0x01E4][2] == 0xDC && planner.failures() == 0);
}

void rooms_are_followed_and_left_alone_while_the_unit_starts() {
  ZonePlanner planner;
  Unit unit;
  unit.tables[0x0027][1] = 0;
  uint32_t now = run(planner, unit, 0, 5000);
  planner.request_mode(MasterMode::HEATING, now);
  now = run(planner, unit, now, 3000);
  planner.request(2, Setting::HEATING_ON, 0, now);
  now = run(planner, unit, now, 12000);
  for (int room = 1; room <= 5; room++)
    unit.tables[0x01BB][room] = 1;  // the unit's own doing
  now = run(planner, unit, now, 6000);
  CHECK(planner.zone(1).on == true);
  now = run(planner, unit, now, 15000);
  CHECK(unit.tables[0x01BB][2] == 0 && planner.zone(2).on == false && planner.zone(1).on == true);
  CHECK(planner.failures() == 0);
}

void silence_never_makes_it_write_over_the_wall() {
  ZonePlanner planner;
  Unit unit;
  uint32_t now = run(planner, unit, 0, 5000);
  unit.log.clear();
  planner.request(1, Setting::HEATING_TARGET, 200, now);
  now = run(planner, unit, now, 400);
  unit.busy_until = now + 90000;
  now = run(planner, unit, now, 60000);
  unit.tables[0x01E4][2] = 0xD2;  // 21.0 set on the wall
  unit.late.clear();
  now = run(planner, unit, now, 60000);
  size_t writes = 0;
  for (const Operation &op : unit.log)
    writes += op.write;
  CHECK(writes == 1 && planner.zone(1).target_dc == 210);
}

void a_wall_setting_made_while_the_unit_refuses_ours_stays() {
  for (const bool heard : {true, false}) {
    for (const bool replaced : {true, false}) {
      ZonePlanner planner;
      Unit unit;
      uint32_t now = run(planner, unit, 0, 5000);
      unit.busy_until = now + 40000;
      if (replaced) {
        planner.request(1, Setting::HEATING_TARGET, 195, now);
        now = run(planner, unit, now, 3000);
      }
      planner.request(1, Setting::HEATING_TARGET, 190, now);
      now = run(planner, unit, now, 36000);
      unit.tables[0x01E4][2] = 0xD2;  // 21.0 set on the wall
      if (heard) {
        planner.on_foreign_write(0x01E5, now);
      } else {
        Bytes table = unit.tables[0x01E4];  // the ordinary refresh gets through first
        planner.on_result({false, 0x01E4, {}}, Outcome::OK, table, now);
      }
      now = run(planner, unit, now, 60000);
      CHECK(unit.tables[0x01E4][2] == 0xD2 && planner.zone(1).target_dc == 210);
      CHECK(!planner.waiting(1) && planner.failures() == 0);
    }
  }
}

void a_foreign_write_the_unit_refused_does_not_stop_ours() {
  ZonePlanner planner;
  Unit unit;
  uint32_t now = run(planner, unit, 0, 5000);
  unit.busy_until = now + 20000;
  planner.request(1, Setting::HEATING_TARGET, 190, now);
  now = run(planner, unit, now, 10000);
  planner.on_foreign_write(0x01E5, now);
  run(planner, unit, now, 60000);
  CHECK(unit.tables[0x01E4][2] == 190 && !planner.waiting(1) && planner.failures() == 0);
}

void a_request_that_replaces_a_taken_one_is_not_lost() {
  ZonePlanner planner;
  Unit unit;
  uint32_t now = run(planner, unit, 0, 5000);
  planner.request(1, Setting::HEATING_TARGET, 195, now);
  const Operation first = *planner.next(now);
  planner.request(1, Setting::HEATING_TARGET, 190, now);  // while the first is being written
  Bytes value;
  const Outcome outcome = unit.run(first, value, now);
  planner.on_result(first, outcome, value, now + 600);
  run(planner, unit, now + 600, 30000);
  CHECK(unit.tables[0x01E4][2] == 190 && planner.zone(1).target_dc == 190 && planner.failures() == 0);
}

void a_start_during_the_checks_leaves_the_whole_budget() {
  ZonePlanner planner;
  Unit unit;
  unit.tables[0x0027][1] = 0;
  uint32_t now = run(planner, unit, 0, 5000);
  unit.delay = 40000;
  planner.request(1, Setting::HEATING_TARGET, 190, now);
  now = run(planner, unit, now, 8000);
  unit.tables[0x0027][1] = 1;
  planner.on_foreign_write(0x0027, now);
  run(planner, unit, now, 90000);
  CHECK(planner.zone(1).target_dc == 190 && planner.failures() == 0);
}

void an_entry_without_a_value_is_no_setting() {
  ZonePlanner planner;
  Unit unit;
  uint32_t now = run(planner, unit, 0, 5000);
  planner.request(1, Setting::HEATING_TARGET, 190, now);
  const Operation write = *planner.next(now);
  planner.on_result(write, Outcome::OK, {}, now);
  planner.on_result({false, write.offset, {}}, Outcome::OK, {0x80, 0xFF, 0xFF}, now + 700);
  CHECK(planner.waiting(1) && planner.zone(1).target_dc == 220);
}

void a_write_heard_during_our_read_is_read_again_soon() {
  ZonePlanner planner;
  Unit unit;
  uint32_t now = run(planner, unit, 0, 5000) + 30000;
  const Bytes old = unit.tables[0x01E4];
  planner.on_foreign_write(0x01E5, now);  // our read of the table is under way
  unit.tables[0x01E4][2] = 0xD2;
  planner.on_result({false, 0x01E4, {}}, Outcome::OK, old, now + 300);
  run(planner, unit, now + 300, 6000);
  CHECK(planner.zone(1).target_dc == 210);
}

void a_room_calls_with_hysteresis() {
  ZoneState room{MasterMode::HEATING, 190, 193, true};
  CHECK(zone_calling(room, false));
  room.room_dc = 194;
  CHECK(zone_calling(room, true) && !zone_calling(room, false));
  room.room_dc = 195;
  CHECK(!zone_calling(room, true));
  room.mode = MasterMode::COOLING;
  room.room_dc = 196;
  CHECK(zone_calling(room, false));
  room.on = false;
  CHECK(!zone_calling(room, true));
}

void lock_answers_are_read() {
  using namespace esphome::home_io_priority_lock;
  const Bytes locked{0x05, 0x04, 0x02};
  const auto lock = lock_of(0x1A, locked.data(), locked.size());
  CHECK(lock.has_value() && lock->remaining_s == 150 && std::string(origin_name(*lock)) == "rain");
  const Bytes rain{0x05, 0xFF, 0x02};
  const auto endless = lock_of(0x1A, rain.data(), rain.size());
  CHECK(endless->locked && endless->endless && endless->remaining_s == 0);
  const Bytes free{0x05};
  CHECK(std::string(origin_name(*lock_of(0xFE, free.data(), free.size()))) == "none");
  const Bytes error{0x08};
  CHECK(!lock_of(0xFE, error.data(), error.size()).has_value());
}

void light_reports_are_read_in_lux() {
  using esphome::home_io_light_sensor::lux_of;
  const Bytes report{0x00, 0x05, 0x00, 0xCF, 0x85, 0x01, 0x0B, 0x42};
  CHECK(lux_of(report.data(), report.size()) == 53125.0f);
  const Bytes dusk{0x00, 0x05, 0x02, 0x68, 0xB0, 0x01, 0x0B, 0x42};
  CHECK(std::abs(lux_of(dusk.data(), dusk.size()).value_or(0) - 268.0f) < 0.01f);
  const Bytes evening{0x00, 0x05, 0x01, 0x82, 0x64, 0x01, 0x0B, 0x42};
  CHECK(std::abs(lux_of(evening.data(), evening.size()).value_or(0) - 3338.0f) < 0.1f);
  const Bytes sun{0x00, 0x05, 0xFF, 0x1F, 0x86, 0x01, 0x0B, 0x42};
  CHECK(lux_of(sun.data(), sun.size()) == 80700.0f);
  const Bytes absurd{0x00, 0x05, 0xFD, 0x1F, 0x86, 0x01, 0x0B, 0x42};
  CHECK(esphome::home_io_light_sensor::battery_volts_of(report.data(), report.size()) == 2.882f);
  CHECK(!lux_of(absurd.data(), absurd.size()).has_value());
  CHECK(!lux_of(report.data(), 4).has_value());
}

void works_across_the_clock_wrap() {
  ZonePlanner planner;
  Unit unit;
  unit.busy_until = 0xFFFFFFFFu - 20000;
  uint32_t now = run(planner, unit, 0xFFFFFFFFu - 20000, 5000);
  unit.log.clear();
  now = run(planner, unit, now, 34000);
  CHECK(unit.log.size() == 4);
  planner.request(4, Setting::HEATING_ON, 1, now);
  run(planner, unit, now, 5000);
  CHECK(planner.zone(4).on == true);
}

void a_request_shows_at_once_and_goes_back_when_refused() {
  ZonePlanner planner;
  Unit unit;
  uint32_t now = run(planner, unit, 0, 5000);
  unit.busy_until = now + 200000;
  const ZoneState before = planner.zone(4);
  planner.request(4, Setting::HEATING_TARGET, 215, now);
  planner.request(4, Setting::HEATING_ON, before.on == true ? 0 : 1, now);
  CHECK(planner.shown_zone(4).target_dc == 215 && planner.shown_zone(4).on != before.on);
  CHECK(planner.zone(4) == before && planner.waiting(4) && !planner.waiting(3));
  now = run(planner, unit, now, 150000);
  CHECK(!planner.waiting(4) && planner.failures() == 2);
  CHECK(planner.shown_zone(4) == planner.zone(4) && planner.shown_zone(4).target_dc != 215);
}

void a_mode_request_shows_the_side_it_goes_to() {
  ZonePlanner planner;
  Unit unit;
  uint32_t now = run(planner, unit, 0, 5000);
  planner.request_mode(MasterMode::STOP, now);
  CHECK(planner.mode_waiting() && planner.shown_zone(1).on == false && planner.mode() == MasterMode::HEATING);
  planner.request_mode(MasterMode::COOLING, now);
  planner.request(1, Setting::COOLING_TARGET, 255, now);
  CHECK(planner.shown_zone(1).target_dc == 255);
  run(planner, unit, now, 15000);
  CHECK(!planner.mode_waiting() && !planner.waiting(1) && planner.zone(1).target_dc == 255);
}

using esphome::home_io_control::PressWatch;

constexpr float NOWHERE = 212;  // the hub's unknown position

void a_gate_is_not_believed_in_its_first_seconds() {
  PressWatch gate;
  CHECK(!gate.on_report(100, 100, true, 0));  // no press yet
  gate.begin(false, 100, false, 0xFFFFFF00u);
  CHECK(gate.on_report(100, 100, true, 0xFFFFFF00u + 2000));  // repeats the old position
  CHECK(gate.on_report(100, 0, true, 0xFFFFFF00u + 7000) && gate.on_report(100, 0, true, 0xFFFFFF00u + 18000));
  CHECK(!gate.on_report(0, 0, true, 0xFFFFFF00u + 21000) && !gate.held());
  gate.begin(false, NOWHERE, true, 1000);
  CHECK(!gate.on_report(NOWHERE, 100, false, 3000));  // says itself that it moves
}

void a_closing_gate_is_closed_only_after_its_travel() {
  PressWatch gate;
  gate.begin(false, NOWHERE, true, 1000);  // from the pedestrian opening
  CHECK(gate.on_report(100, 100, true, 3000) && gate.on_report(100, 100, true, 21900));
  CHECK(!gate.on_report(100, 100, true, 22000));
  gate.begin(false, 0, true, 1000);  // from fully open
  CHECK(gate.on_report(100, 100, true, 26900) && !gate.on_report(100, 100, true, 27000));
  gate.begin(false, 100, false, 1000);  // a press the gate did not take
  CHECK(!gate.on_report(100, 100, true, 10000));
}

void a_gate_that_left_with_no_press_heard_is_noticed() {
  PressWatch gate;
  CHECK(!gate.left_unheard(false, NOWHERE, NOWHERE, 100, 100, 100, false));  // first report after a restart
  gate.on_report(100, 100, true, 0);
  CHECK(gate.left_unheard(false, 100, 100, 100, 0, 100, false));       // opens
  CHECK(!gate.left_unheard(false, 100, 0, 100, 0, 100, false));        // blocked: still names the same target
  CHECK(gate.left_unheard(false, 0, 0, 100, 100, 100, false));         // closes from open
  CHECK(gate.left_unheard(false, NOWHERE, NOWHERE, 100, 100, 100, false));  // from the pedestrian opening
  CHECK(!gate.left_unheard(false, NOWHERE, 100, 100, 100, 100, true));  // the hub's own command is over
  CHECK(!gate.left_unheard(false, 100, 100, 100, 100, 100, false));
}

void copies_of_a_press_count_once() {
  PressWatch gate;
  CHECK(!gate.repeats(0xA1B2C301F7) && gate.repeats(0xA1B2C301F7) && !gate.repeats(0xA1B2C301F8));
}

void a_garage_door_names_its_end_at_once() {
  PressWatch garage;
  garage.begin(true, 100, false, 0);
  CHECK(!garage.on_report(100, 100, true, 2000));  // three quick presses: it stayed
  garage.begin(true, 0, true, 0);
  CHECK(garage.on_report(100, 100, true, 2000) && garage.on_report(100, 100, true, 23999));
  CHECK(!garage.on_report(100, 100, true, 24000));
}

void a_garage_door_that_left_with_no_press_heard_is_noticed() {
  PressWatch garage;
  CHECK(garage.left_unheard(true, 0, 0, 100, 100, 100, false));
  CHECK(!garage.left_unheard(true, 100, 100, 100, 100, 100, false));          // still there
  CHECK(!garage.left_unheard(true, NOWHERE, NOWHERE, 100, 100, 100, false));  // first report after a restart
  CHECK(!garage.left_unheard(true, 0, 0, 100, 100, 100, true));               // already over
  garage.begin(true, 0, true, 0);
  CHECK(!garage.left_unheard(true, 0, 0, 100, 100, 100, false));  // a press was heard
}

}  // namespace

int main() {
  a_gate_is_not_believed_in_its_first_seconds();
  a_closing_gate_is_closed_only_after_its_travel();
  a_gate_that_left_with_no_press_heard_is_noticed();
  copies_of_a_press_count_once();
  a_garage_door_names_its_end_at_once();
  a_garage_door_that_left_with_no_press_heard_is_noticed();
  a_request_shows_at_once_and_goes_back_when_refused();
  a_mode_request_shows_the_side_it_goes_to();
  reads_every_table_then_waits_for_the_refresh();
  a_request_is_written_read_back_and_shown();
  a_late_value_is_not_written_again_at_once();
  a_busy_unit_is_asked_until_it_takes_the_value();
  a_unit_that_never_takes_it_is_given_up_and_goes_unknown();
  the_last_request_wins_even_during_a_write();
  a_value_set_on_the_wall_wins();
  a_replaced_request_is_not_taken_for_somebody_else();
  a_silent_unit_is_left_until_the_next_refresh();
  a_silent_prepare_ends_the_session();
  out_of_range_requests_are_refused();
  a_foreign_write_reads_what_it_changed();
  thermostat_measurements_add_no_reads();
  a_request_after_a_mode_request_goes_to_the_new_side();
  rooms_are_followed_and_left_alone_while_the_unit_starts();
  silence_never_makes_it_write_over_the_wall();
  a_wall_setting_made_while_the_unit_refuses_ours_stays();
  a_foreign_write_the_unit_refused_does_not_stop_ours();
  a_request_that_replaces_a_taken_one_is_not_lost();
  a_start_during_the_checks_leaves_the_whole_budget();
  an_entry_without_a_value_is_no_setting();
  a_write_heard_during_our_read_is_read_again_soon();
  a_room_calls_with_hysteresis();
  lock_answers_are_read();
  cooling_shows_and_sets_its_own_side();
  a_mode_change_is_verified_and_shows_the_other_side();
  stop_shows_every_room_off();
  a_request_for_the_side_that_stopped_is_dropped();
  light_reports_are_read_in_lux();
  works_across_the_clock_wrap();
  std::puts("zone planner: 38 tests passed");
}
