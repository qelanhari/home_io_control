/// Host tests of the Zone Control planner, against a unit that behaves like the recorded one: it declines while busy,
/// answers the first read after a write with one byte, and shows an accepted value late.
#include "zone_planner.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <string>

using namespace esphome::home_io_zone_control;
using Bytes = std::vector<uint8_t>;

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

}  // namespace

TEST(ZonePlanner, ReadsEveryTableThenWaitsForTheRefresh) {
  ZonePlanner planner;
  Unit unit;
  uint32_t now = run(planner, unit, 1000, 5000);
  EXPECT_TRUE(unit.log.size() == 4);
  EXPECT_TRUE(planner.zone(1).room_dc == 225 && planner.zone(1).target_dc == 220 && planner.zone(1).on == false);
  EXPECT_TRUE(planner.zone(4).room_dc == 232);
  EXPECT_TRUE(!planner.zone(6).room_dc.has_value());
  run(planner, unit, now, 30000);
  EXPECT_TRUE(unit.log.size() == 8);
}

TEST(ZonePlanner, ARequestIsWrittenReadBackAndShown) {
  ZonePlanner planner;
  Unit unit;
  uint32_t now = run(planner, unit, 0, 5000);
  unit.log.clear();
  EXPECT_TRUE(planner.request(4, Setting::HEATING_TARGET, 200, now));
  EXPECT_TRUE(planner.request(4, Setting::HEATING_ON, 1, now));
  run(planner, unit, now, 8000);
  EXPECT_TRUE(unit.log[0].write && unit.log[0].offset == 0x01E8 && unit.log[0].value == (Bytes{0, 200}));
  EXPECT_TRUE(unit.log[1].write && unit.log[1].offset == 0x01BF && unit.log[1].value == (Bytes{1}));
  EXPECT_TRUE(planner.zone(4).target_dc == 200 && planner.zone(4).on == true);
  EXPECT_TRUE(!planner.pending(4, Setting::HEATING_TARGET) && !planner.pending(4, Setting::HEATING_ON));
  EXPECT_TRUE(planner.zone(3).target_dc == 190 && planner.zone(5).target_dc == 190);
}

TEST(ZonePlanner, ALateValueIsNotWrittenAgainAtOnce) {
  ZonePlanner planner;
  Unit unit;
  unit.delay = 4000;
  uint32_t now = run(planner, unit, 0, 5000);
  unit.log.clear();
  planner.request(4, Setting::HEATING_TARGET, 200, now);
  run(planner, unit, now, 12000);
  EXPECT_TRUE(planner.zone(4).target_dc == 200 && !planner.pending(4, Setting::HEATING_TARGET));
  size_t writes = 0;
  for (const Operation &op : unit.log)
    writes += op.write;
  EXPECT_TRUE(writes == 1);
}

TEST(ZonePlanner, ABusyUnitIsAskedUntilItTakesTheValue) {
  ZonePlanner planner;
  Unit unit;
  uint32_t now = run(planner, unit, 0, 5000);
  unit.busy_until = now + 60000;
  planner.request(4, Setting::HEATING_TARGET, 200, now);
  now = run(planner, unit, now, 55000);
  EXPECT_TRUE(planner.zone(4).target_dc == 190 && planner.pending(4, Setting::HEATING_TARGET));
  size_t writes = 0;
  for (const Operation &op : unit.log)
    writes += op.write;
  EXPECT_TRUE(writes >= 5 && writes <= 9);  // spaced out, not every 1.5 s
  run(planner, unit, now, 15000);
  EXPECT_TRUE(planner.zone(4).target_dc == 200 && planner.failures() == 0);
}

TEST(ZonePlanner, AUnitThatNeverTakesItIsGivenUpAndGoesUnknown) {
  ZonePlanner planner;
  Unit unit;
  uint32_t now = run(planner, unit, 0, 5000);
  unit.busy_until = now + 1000000;
  planner.request(4, Setting::HEATING_TARGET, 200, now);
  now = run(planner, unit, now, 135000);  // the budget, then the last spaced retry
  EXPECT_TRUE(planner.failures() == 1 && !planner.pending(4, Setting::HEATING_TARGET));
  run(planner, unit, now, 200000);
  EXPECT_TRUE(planner.zone(4) == ZoneState{});
}

TEST(ZonePlanner, TheLastRequestWinsEvenDuringAWrite) {
  ZonePlanner planner;
  Unit unit;
  uint32_t now = run(planner, unit, 0, 5000);
  planner.request(4, Setting::HEATING_TARGET, 200, now);
  const auto op = planner.next(now);
  EXPECT_TRUE(op.has_value() && op->write);
  Bytes value;
  const Outcome outcome = unit.run(*op, value, now);
  planner.request(4, Setting::HEATING_TARGET, 180, now);
  planner.on_result(*op, outcome, value, now + 600);
  run(planner, unit, now + 600, 10000);
  EXPECT_TRUE(planner.zone(4).target_dc == 180);
}

TEST(ZonePlanner, AValueSetOnTheWallWins) {
  ZonePlanner planner;
  Unit unit;
  uint32_t now = run(planner, unit, 0, 5000);
  unit.log.clear();
  planner.request(4, Setting::HEATING_TARGET, 200, now);
  now = run(planner, unit, now, 600);
  EXPECT_TRUE(unit.log.size() == 1 && unit.log[0].write);
  unit.late.push_back({now, 0x01E8, {0, 220}});
  run(planner, unit, now, 40000);
  EXPECT_TRUE(planner.zone(4).target_dc == 220 && !planner.pending(4, Setting::HEATING_TARGET) &&
              planner.failures() == 0);
  for (size_t i = 1; i < unit.log.size(); i++)
    EXPECT_TRUE(!unit.log[i].write);
}

TEST(ZonePlanner, AReplacedRequestIsNotTakenForSomebodyElse) {
  ZonePlanner planner;
  Unit unit;
  unit.delay = 3000;
  uint32_t now = run(planner, unit, 0, 5000);
  planner.request(4, Setting::HEATING_TARGET, 200, now);
  now = run(planner, unit, now, 600);
  planner.request(4, Setting::HEATING_TARGET, 180, now);
  run(planner, unit, now, 15000);
  EXPECT_TRUE(planner.zone(4).target_dc == 180 && !planner.pending(4, Setting::HEATING_TARGET));
}

TEST(ZonePlanner, ASilentUnitIsLeftUntilTheNextRefresh) {
  ZonePlanner planner;
  size_t asked = 0;
  for (uint32_t now = 0; now < 29000; now += 50) {
    if (const auto op = planner.next(now)) {
      asked++;
      planner.on_result(*op, Outcome::NO_ANSWER, {}, now);
    }
  }
  EXPECT_TRUE(asked == 4);
}

TEST(ZonePlanner, OutOfRangeRequestsAreRefused) {
  ZonePlanner planner;
  EXPECT_TRUE(!planner.request(4, Setting::HEATING_TARGET, 159, 0));
  EXPECT_TRUE(!planner.request(4, Setting::HEATING_TARGET, 301, 0));
  EXPECT_TRUE(!planner.request(4, Setting::COOLING_TARGET, 175, 0)) << "cooling starts at 18.0";
  EXPECT_TRUE(planner.request(4, Setting::COOLING_TARGET, 180, 0));
  EXPECT_TRUE(!planner.request(4, Setting::HEATING_ON, 2, 0));
  EXPECT_TRUE(!planner.request(0, Setting::HEATING_ON, 1, 0));
  EXPECT_TRUE(!planner.request(9, Setting::HEATING_ON, 1, 0));
}

TEST(ZonePlanner, AForeignWriteReadsWhatItChanged) {
  ZonePlanner planner;
  Unit unit;
  uint32_t now = run(planner, unit, 0, 5000);
  unit.log.clear();
  unit.tables[0x01BB][5] = 1;
  planner.on_foreign_write(0x01C0, now);
  run(planner, unit, now, 1000);
  EXPECT_TRUE(unit.log.empty());  // their session first
  run(planner, unit, now, 4000);
  EXPECT_TRUE(unit.log.size() == 1 && unit.log[0].offset == 0x01BB);
  EXPECT_TRUE(planner.zone(5).on == true);
}

TEST(ZonePlanner, ThermostatMeasurementsAddNoReads) {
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
  EXPECT_TRUE(reads[1] <= reads[0] + 4);
}

TEST(ZonePlanner, CoolingShowsAndSetsItsOwnSide) {
  ZonePlanner planner;
  Unit unit;
  unit.tables[0x0027][1] = 2;
  uint32_t now = run(planner, unit, 0, 6000);
  EXPECT_TRUE(planner.mode() == MasterMode::COOLING);
  EXPECT_TRUE(planner.zone(4).target_dc == 270 && planner.zone(4).on == false);
  unit.log.clear();
  planner.request(4, Setting::COOLING_TARGET, 275, now);
  planner.request(4, Setting::COOLING_ON, 1, now);
  now = run(planner, unit, now, 8000);
  EXPECT_TRUE(unit.log[0].offset == 0x01F9 && unit.log[0].value == (Bytes{1, 19}));
  EXPECT_TRUE(unit.log[1].offset == 0x01D0 && unit.log[1].value == (Bytes{1}));
  EXPECT_TRUE(planner.zone(4).target_dc == 275 && planner.zone(4).on == true);
  EXPECT_TRUE(unit.tables[0x01BB][4] == 0 && unit.tables[0x01E4][8] == 0xBE);
}

TEST(ZonePlanner, AModeChangeIsVerifiedAndShowsTheOtherSide) {
  ZonePlanner planner;
  Unit unit;
  unit.delay = 2000;
  uint32_t now = run(planner, unit, 0, 5000);
  unit.log.clear();
  planner.request_mode(MasterMode::COOLING, now);
  now = run(planner, unit, now, 12000);
  EXPECT_TRUE(unit.log[0].write && unit.log[0].offset == 0x0027 && unit.log[0].value == (Bytes{2}));
  size_t writes = 0;
  for (const Operation &op : unit.log)
    writes += op.write;
  EXPECT_TRUE(writes == 1 && unit.log.size() < 14);  // verified without a flood of reads
  EXPECT_TRUE(planner.mode() == MasterMode::COOLING && planner.zone(1).target_dc == 260 && planner.failures() == 0);
}

TEST(ZonePlanner, StopShowsEveryRoomOff) {
  ZonePlanner planner;
  Unit unit;
  unit.tables[0x01BB][4] = 1;
  uint32_t now = run(planner, unit, 0, 5000);
  EXPECT_TRUE(planner.zone(4).on == true);
  planner.request_mode(MasterMode::STOP, now);
  run(planner, unit, now, 8000);
  EXPECT_TRUE(planner.mode() == MasterMode::STOP && planner.zone(4).on == false && planner.zone(4).target_dc == 190);
}

TEST(ZonePlanner, ARequestForTheSideThatStoppedIsDropped) {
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
  EXPECT_TRUE(!planner.pending(4, Setting::HEATING_ON) && planner.failures() == 1);  // dropped, and said
}

TEST(ZonePlanner, ARequestAfterAModeRequestGoesToTheNewSide) {
  ZonePlanner planner;
  Unit unit;
  unit.delay = 2000;
  uint32_t now = run(planner, unit, 0, 5000);
  unit.log.clear();
  planner.request_mode(MasterMode::COOLING, now);
  EXPECT_TRUE(planner.intended_mode() == MasterMode::COOLING && planner.mode() == MasterMode::HEATING);
  planner.request(1, Setting::COOLING_TARGET, 255, now);
  now = run(planner, unit, now, 15000);
  EXPECT_TRUE(planner.mode() == MasterMode::COOLING && planner.zone(1).target_dc == 255);
  EXPECT_TRUE(unit.tables[0x01E4][2] == 0xDC && planner.failures() == 0);
}

TEST(ZonePlanner, RoomsAreFollowedAndLeftAloneWhileTheUnitStarts) {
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
  EXPECT_TRUE(planner.zone(1).on == true);
  now = run(planner, unit, now, 15000);
  EXPECT_TRUE(unit.tables[0x01BB][2] == 0 && planner.zone(2).on == false && planner.zone(1).on == true);
  EXPECT_TRUE(planner.failures() == 0);
}

TEST(ZonePlanner, SilenceNeverMakesItWriteOverTheWall) {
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
  EXPECT_TRUE(writes == 1 && planner.zone(1).target_dc == 210);
}

TEST(ZonePlanner, AWallSettingMadeWhileTheUnitRefusesOursStays) {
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
      EXPECT_TRUE(unit.tables[0x01E4][2] == 0xD2 && planner.zone(1).target_dc == 210);
      EXPECT_TRUE(!planner.waiting(1) && planner.failures() == 0);
    }
  }
}

TEST(ZonePlanner, AForeignWriteTheUnitRefusedDoesNotStopOurs) {
  ZonePlanner planner;
  Unit unit;
  uint32_t now = run(planner, unit, 0, 5000);
  unit.busy_until = now + 20000;
  planner.request(1, Setting::HEATING_TARGET, 190, now);
  now = run(planner, unit, now, 10000);
  planner.on_foreign_write(0x01E5, now);
  run(planner, unit, now, 60000);
  EXPECT_TRUE(unit.tables[0x01E4][2] == 190 && !planner.waiting(1) && planner.failures() == 0);
}

TEST(ZonePlanner, ARequestThatReplacesATakenOneIsNotLost) {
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
  EXPECT_TRUE(unit.tables[0x01E4][2] == 190 && planner.zone(1).target_dc == 190 && planner.failures() == 0);
}

TEST(ZonePlanner, AStartDuringTheChecksLeavesTheWholeBudget) {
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
  EXPECT_TRUE(planner.zone(1).target_dc == 190 && planner.failures() == 0);
}

TEST(ZonePlanner, AnEntryWithoutAValueIsNoSetting) {
  ZonePlanner planner;
  Unit unit;
  uint32_t now = run(planner, unit, 0, 5000);
  planner.request(1, Setting::HEATING_TARGET, 190, now);
  const Operation write = *planner.next(now);
  planner.on_result(write, Outcome::OK, {}, now);
  planner.on_result({false, write.offset, {}}, Outcome::OK, {0x80, 0xFF, 0xFF}, now + 700);
  EXPECT_TRUE(planner.waiting(1) && planner.zone(1).target_dc == 220);
}

TEST(ZonePlanner, AWriteHeardDuringOurReadIsReadAgainSoon) {
  ZonePlanner planner;
  Unit unit;
  uint32_t now = run(planner, unit, 0, 5000) + 30000;
  const Bytes old = unit.tables[0x01E4];
  planner.on_foreign_write(0x01E5, now);  // our read of the table is under way
  unit.tables[0x01E4][2] = 0xD2;
  planner.on_result({false, 0x01E4, {}}, Outcome::OK, old, now + 300);
  run(planner, unit, now + 300, 6000);
  EXPECT_TRUE(planner.zone(1).target_dc == 210);
}

TEST(ZonePlanner, ARoomCallsWithHysteresis) {
  ZoneState room{MasterMode::HEATING, 190, 193, true};
  EXPECT_TRUE(zone_calling(room, false));
  room.room_dc = 194;
  EXPECT_TRUE(zone_calling(room, true) && !zone_calling(room, false));
  room.room_dc = 195;
  EXPECT_TRUE(!zone_calling(room, true));
  room.mode = MasterMode::COOLING;
  room.room_dc = 196;
  EXPECT_TRUE(zone_calling(room, false));
  room.on = false;
  EXPECT_TRUE(!zone_calling(room, true));
}

TEST(ZonePlanner, WorksAcrossTheClockWrap) {
  ZonePlanner planner;
  Unit unit;
  unit.busy_until = 0xFFFFFFFFu - 20000;
  uint32_t now = run(planner, unit, 0xFFFFFFFFu - 20000, 5000);
  unit.log.clear();
  now = run(planner, unit, now, 34000);
  EXPECT_TRUE(unit.log.size() == 4);
  planner.request(4, Setting::HEATING_ON, 1, now);
  run(planner, unit, now, 5000);
  EXPECT_TRUE(planner.zone(4).on == true);
}

TEST(ZonePlanner, ARequestShowsAtOnceAndGoesBackWhenRefused) {
  ZonePlanner planner;
  Unit unit;
  uint32_t now = run(planner, unit, 0, 5000);
  unit.busy_until = now + 200000;
  const ZoneState before = planner.zone(4);
  planner.request(4, Setting::HEATING_TARGET, 215, now);
  planner.request(4, Setting::HEATING_ON, before.on == true ? 0 : 1, now);
  EXPECT_TRUE(planner.shown_zone(4).target_dc == 215 && planner.shown_zone(4).on != before.on);
  EXPECT_TRUE(planner.zone(4) == before && planner.waiting(4) && !planner.waiting(3));
  now = run(planner, unit, now, 150000);
  EXPECT_TRUE(!planner.waiting(4) && planner.failures() == 2);
  EXPECT_TRUE(planner.shown_zone(4) == planner.zone(4) && planner.shown_zone(4).target_dc != 215);
}

TEST(ZonePlanner, AModeRequestShowsTheSideItGoesTo) {
  ZonePlanner planner;
  Unit unit;
  uint32_t now = run(planner, unit, 0, 5000);
  planner.request_mode(MasterMode::STOP, now);
  EXPECT_TRUE(planner.mode_waiting() && planner.shown_zone(1).on == false && planner.mode() == MasterMode::HEATING);
  planner.request_mode(MasterMode::COOLING, now);
  planner.request(1, Setting::COOLING_TARGET, 255, now);
  EXPECT_TRUE(planner.shown_zone(1).target_dc == 255);
  run(planner, unit, now, 15000);
  EXPECT_TRUE(!planner.mode_waiting() && !planner.waiting(1) && planner.zone(1).target_dc == 255);
}
