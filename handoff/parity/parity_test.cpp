/// Same house, same events, same display: every version of the Zone Control support must pass this file. The checks
/// written out are the rules of the house; House adds a comparison with the record of the running version.

#include "house.h"

#include <random>

using namespace parity;

namespace {

size_t writes_of(House &house, uint16_t entry) {
  return std::count_if(house.unit.writes.begin(), house.unit.writes.end(),
                       [&](const FakeUnit::Write &write) { return write.entry == entry; });
}

// === Reading ===

TEST(Parity, StartShowsNothingBeforeItIsRead) {
  House house;
  EXPECT_EQ(house.room(1).publish_count_, 0);
  house.boot();
  EXPECT_FLOAT_EQ(house.room(1).current_temperature, 22.5F);
  EXPECT_FLOAT_EQ(house.room(1).target_temperature, 22.0F);
  EXPECT_FLOAT_EQ(house.room(4).current_temperature, 23.2F);
  EXPECT_EQ(house.room(1).mode, CLIMATE_MODE_OFF);
  EXPECT_EQ(house.ha->master().mode, CLIMATE_MODE_HEAT);
  EXPECT_EQ(house.ha->mode_option(), std::optional<size_t>(1));
  EXPECT_TRUE(house.unit.writes.empty());
}

TEST(Parity, StartWithTheUnitOffShowsNothingThenRecovers) {
  House house;
  house.unit.silent(true);
  house.run(60000);
  EXPECT_EQ(house.room(1).publish_count_, 0);
  house.unit.silent(false);
  house.run(45000);
  EXPECT_FLOAT_EQ(house.room(1).target_temperature, 22.0F);
}

TEST(Parity, TenQuietMinutesReadOnlyAndCheaply) {
  House house;
  house.boot();
  house.run(600000);
  EXPECT_TRUE(house.unit.writes.empty());
  EXPECT_EQ(house.unit.unclosed, 0u);
}

TEST(Parity, RoomTemperatureFollows) {
  House house;
  house.boot();
  house.unit.set(ROOM_TEMP + 2, 199);
  EXPECT_LE(house.run_until([&] { return house.room(2).current_temperature < 20.0F; }, 60000), 35000u);
}

TEST(Parity, RoomsOfferOffAndAutoBetween16And30) {
  House house;
  for (int zone = 1; zone <= ROOMS; zone++) {
    const ClimateTraits traits = house.room(zone).get_traits();
    EXPECT_TRUE(traits.supports_mode(CLIMATE_MODE_OFF) && traits.supports_mode(CLIMATE_MODE_AUTO));
    EXPECT_FALSE(traits.supports_mode(CLIMATE_MODE_HEAT) || traits.supports_mode(CLIMATE_MODE_COOL));
    EXPECT_TRUE(traits.get_supports_action() && traits.get_supports_current_temperature());
    EXPECT_FLOAT_EQ(traits.get_visual_min_temperature(), 16.0F);
    EXPECT_FLOAT_EQ(traits.get_visual_max_temperature(), 30.0F);
    EXPECT_FLOAT_EQ(traits.get_visual_target_temperature_step(), 0.5F);
  }
  const ClimateTraits master = house.ha->master().get_traits();
  EXPECT_TRUE(master.supports_mode(CLIMATE_MODE_OFF) && master.supports_mode(CLIMATE_MODE_HEAT) &&
              master.supports_mode(CLIMATE_MODE_COOL));
}

// === Commands from Home Assistant ===

TEST(Parity, TargetShowsAtOnceThenIsConfirmed) {
  House house;
  house.boot();
  house.set_target(4, 20.0F);
  EXPECT_LE(house.run_until([&] { return house.room(4).target_temperature == 20.0F; }, 5000), 400u);
  EXPECT_TRUE(house.ha->waiting(4));
  EXPECT_LE(house.run_until([&] { return house.settled(); }, 20000), 8000u);
  EXPECT_EQ(house.unit.get(HEAT_TARGET + 4), 200);
  house.run(60000);
  EXPECT_FLOAT_EQ(house.room(4).target_temperature, 20.0F);
  EXPECT_EQ(writes_of(house, HEAT_TARGET + 4), 1u);
}

TEST(Parity, EveryRoomReachesItsOwnEntries) {
  House house;
  house.boot();
  for (int zone = 1; zone <= ROOMS; zone++) {
    house.set_target(zone, 17.0F + zone);
    house.set_on(zone, zone % 2 == 1);
  }
  house.run_until([&] { return house.settled(); }, 90000);
  for (int zone = 1; zone <= ROOMS; zone++) {
    EXPECT_EQ(house.unit.get(HEAT_TARGET + zone), 170 + 10 * zone);
    EXPECT_EQ(house.unit.get(HEAT_ON + zone), zone % 2);
  }
  house.run(35000);
}

TEST(Parity, OnThenOff) {
  House house;
  house.boot();
  house.set_on(3, true);
  EXPECT_LE(house.run_until([&] { return house.room(3).mode == CLIMATE_MODE_AUTO; }, 5000), 400u);
  house.run(20000);
  EXPECT_EQ(house.unit.get(HEAT_ON + 3), 1);
  house.set_on(3, false);
  house.run(20000);
  EXPECT_EQ(house.unit.get(HEAT_ON + 3), 0);
  EXPECT_EQ(house.room(3).mode, CLIMATE_MODE_OFF);
}

TEST(Parity, TargetAndModeInOneCall) {
  House house;
  house.boot();
  house.room(2).make_call().set_mode(CLIMATE_MODE_AUTO).set_target_temperature(21.5F).perform();
  house.run(20000);
  EXPECT_EQ(house.unit.get(HEAT_TARGET + 2), 215);
  EXPECT_EQ(house.unit.get(HEAT_ON + 2), 1);
}

TEST(Parity, TargetsAreRoundedToHalfADegreeAndKeptInRange) {
  House house;
  house.boot();
  house.set_target(1, 20.3F);
  house.run(15000);
  EXPECT_EQ(house.unit.get(HEAT_TARGET + 1), 205);
  house.set_target(1, 15.0F);
  house.set_target(2, 30.5F);
  house.run(15000);
  EXPECT_EQ(house.unit.get(HEAT_TARGET + 1), 205);
  EXPECT_EQ(house.unit.get(HEAT_TARGET + 2), 160);
  EXPECT_TRUE(house.settled());
}

TEST(Parity, TheLastOfSeveralQuickRequestsWins) {
  House house;
  house.boot();
  house.unit.set_delay(3000);
  for (const float target : {19.5F, 20.0F, 20.5F, 21.0F}) {
    house.set_target(5, target);
    house.run(500);
  }
  house.run(30000);
  EXPECT_EQ(house.unit.get(HEAT_TARGET + 5), 210);
  EXPECT_FLOAT_EQ(house.room(5).target_temperature, 21.0F);
}

TEST(Parity, ARequestBeforeTheModeIsKnownIsRefused) {
  House house;
  house.set_target(1, 19.0F);
  house.set_on(1, true);
  house.run(15000);
  EXPECT_TRUE(house.unit.writes.empty());
  EXPECT_FLOAT_EQ(house.room(1).target_temperature, 22.0F);
}

// === A unit that is slow, busy or silent ===

TEST(Parity, AValueTheUnitShowsLateIsNotWrittenTwice) {
  House house;
  house.boot();
  house.unit.set_delay(4000);
  house.set_target(4, 20.0F);
  house.run(20000);
  EXPECT_EQ(house.unit.get(HEAT_TARGET + 4), 200);
  EXPECT_EQ(writes_of(house, HEAT_TARGET + 4), 1u);
}

TEST(Parity, ABusyUnitGetsTheRequestWhenItIsFree) {
  House house;
  house.boot();
  house.unit.busy_for(60000);
  house.set_target(4, 20.0F);
  house.run(50000);
  EXPECT_TRUE(house.ha->waiting(4));
  EXPECT_FLOAT_EQ(house.room(4).target_temperature, 20.0F);
  house.run(30000);
  EXPECT_FALSE(house.ha->waiting(4));
  EXPECT_EQ(house.unit.get(HEAT_TARGET + 4), 200);
}

TEST(Parity, ARequestNeverTakenIsGivenUpAndTheRealValueComesBack) {
  House house;
  house.boot();
  house.unit.busy_for(140000);
  house.set_target(4, 20.0F);
  house.run(100000);
  EXPECT_FLOAT_EQ(house.room(4).target_temperature, 20.0F);
  house.run(35000);
  EXPECT_FALSE(house.ha->waiting(4));
  EXPECT_FLOAT_EQ(house.room(4).target_temperature, 19.0F);
  house.run(120000);
  EXPECT_EQ(house.unit.get(HEAT_TARGET + 4), 190);  // and it does not come back later
}

TEST(Parity, ASilentUnitLosesItsTemperaturesThenRecovers) {
  House house;
  house.boot();
  house.unit.silent(true);
  house.run(90000);
  EXPECT_FLOAT_EQ(house.room(1).current_temperature, 22.5F);
  house.run(150000);
  EXPECT_TRUE(std::isnan(house.room(1).current_temperature));
  EXPECT_TRUE(std::isnan(house.room(1).target_temperature));
  house.unit.silent(false);
  house.run(45000);
  EXPECT_FLOAT_EQ(house.room(1).current_temperature, 22.5F);
}

TEST(Parity, ALostAnswerIsRecovered) {
  for (const uint8_t cmd : {0x48, 0x4A, 0x46}) {
    SCOPED_TRACE(static_cast<int>(cmd));
    House house(false);
    house.boot();
    house.unit.lose_answers(cmd, 4);
    house.set_target(4, 20.0F);
    house.run(60000);
    EXPECT_EQ(house.unit.get(HEAT_TARGET + 4), 200);
    EXPECT_FLOAT_EQ(house.room(4).target_temperature, 20.0F);
    EXPECT_TRUE(house.settled());
  }
}

TEST(Parity, ACommandWaitsForTheHubsOtherRadioWork) {
  House house;
  house.boot();
  house.hub.busy_ = true;
  house.set_target(4, 20.0F);
  const size_t opens = house.unit.opens;
  house.run(10000);
  EXPECT_EQ(house.unit.opens, opens);
  EXPECT_FLOAT_EQ(house.room(4).target_temperature, 20.0F);
  house.hub.busy_ = false;
  house.run(10000);
  EXPECT_EQ(house.unit.get(HEAT_TARGET + 4), 200);
}

// === The thermostats on the wall ===

TEST(Parity, AWallSettingHeardShowsWithinSeconds) {
  House house;
  house.boot();
  house.run(3000);
  house.wall(5, HEAT_ON, 1);
  EXPECT_LE(house.run_until([&] { return house.room(5).mode == CLIMATE_MODE_AUTO; }, 60000), 5000u);
  house.wall(5, HEAT_TARGET, 215);
  EXPECT_LE(house.run_until([&] { return house.room(5).target_temperature == 21.5F; }, 60000), 5000u);
  EXPECT_TRUE(house.unit.writes.empty());
}

TEST(Parity, AWallSettingNotHeardShowsAtTheNextRefresh) {
  House house;
  house.boot();
  house.wall(5, HEAT_TARGET, 215, false);
  EXPECT_LE(house.run_until([&] { return house.room(5).target_temperature == 21.5F; }, 90000), 35000u);
}

TEST(Parity, AWallSettingMadeAfterOursStays) {
  for (const bool heard : {true, false}) {
    SCOPED_TRACE(heard);
    House house(false);
    house.boot();
    house.set_target(1, 19.0F);
    house.run_until([&] { return !house.unit.writes.empty(); }, 10000);
    house.wall(1, HEAT_TARGET, 210, heard);
    house.run(60000);
    EXPECT_EQ(house.unit.get(HEAT_TARGET + 1), 210);
    EXPECT_FLOAT_EQ(house.room(1).target_temperature, 21.0F);
    EXPECT_TRUE(house.settled());
  }
}

TEST(Parity, AWallSettingMadeWhileOursIsRefusedStays) {
  House house;
  house.boot();
  house.unit.busy_for(40000);
  house.set_target(1, 19.0F);
  house.run(36000);
  house.wall(1, HEAT_TARGET, 210);
  house.run(60000);
  EXPECT_EQ(house.unit.get(HEAT_TARGET + 1), 210);
  EXPECT_FLOAT_EQ(house.room(1).target_temperature, 21.0F);
  EXPECT_TRUE(house.settled());
}

TEST(Parity, AWallModeChangeShowsTheOtherSide) {
  House house;
  house.boot();
  house.run(3000);
  house.wall(1, MODE, 2);
  EXPECT_LE(house.run_until([&] { return house.room(1).target_temperature == 26.0F; }, 60000), 10000u);
  EXPECT_EQ(house.ha->master().mode, CLIMATE_MODE_COOL);
  EXPECT_EQ(house.ha->mode_option(), std::optional<size_t>(2));
}

TEST(Parity, MeasurementsCostNoReads) {
  House house;
  house.boot();
  for (int i = 0; i < 40; i++) {
    house.measurement(i % ROOMS + 1);
    house.run(12000);
  }
}

TEST(Parity, WritesToAnotherApplianceAreNotOurs) {
  House house;
  house.boot();
  house.run(3000);
  const size_t opens = house.unit.opens;
  house.unit.overhear(THERMOSTATS[0], OTHER_ID, 0x48, FakeUnit::write_open(HEAT_ON + 1, 1));
  house.run(5000);
  EXPECT_EQ(house.unit.opens, opens);
}

TEST(Parity, ASilentThermostatIsCounted) {
  House house;
  house.boot();
  for (int minute = 0; minute < 65; minute++) {
    house.measurement(1, -61);
    house.run(60000);
  }
  EXPECT_LE(house.ha->silence_minutes(1), 1.0F);
  EXPECT_FLOAT_EQ(house.ha->thermostat_rssi(1), -61.0F);
  EXPECT_GE(house.ha->silence_minutes(2), 60.0F);
  EXPECT_TRUE(std::isnan(house.ha->thermostat_rssi(2)));
  house.measurement(2, -80);
  house.run(301000);
  EXPECT_LE(house.ha->silence_minutes(2), 5.0F);
  EXPECT_FLOAT_EQ(house.ha->thermostat_rssi(2), -80.0F);
}

// === The mode of the whole unit ===

TEST(Parity, CoolingHasItsOwnTargetsAndSwitches) {
  House house;
  house.boot();
  house.set_master(CLIMATE_MODE_COOL);
  EXPECT_LE(house.run_until([&] { return house.ha->master().mode == CLIMATE_MODE_COOL; }, 5000), 400u);
  EXPECT_TRUE(house.ha->master_waiting());
  house.run(20000);
  EXPECT_FALSE(house.ha->master_waiting());
  EXPECT_EQ(house.unit.get(MODE), 2);
  EXPECT_FLOAT_EQ(house.room(4).target_temperature, 27.0F);
  house.set_target(4, 27.5F);
  house.set_on(4, true);
  house.run(20000);
  EXPECT_EQ(house.unit.get(COOL_TARGET + 4), 275);
  EXPECT_EQ(house.unit.get(COOL_ON + 4), 1);
  EXPECT_EQ(house.unit.get(HEAT_TARGET + 4), 190);
  EXPECT_EQ(house.unit.get(HEAT_ON + 4), 0);
}

TEST(Parity, ARoomRequestRightAfterAModeRequestGoesToTheNewSide) {
  House house;
  house.boot();
  house.unit.set_delay(2000);
  house.ha->select_mode(2);
  house.set_target(1, 25.5F);
  house.run(30000);
  EXPECT_EQ(house.unit.get(COOL_TARGET + 1), 255);
  EXPECT_EQ(house.unit.get(HEAT_TARGET + 1), 220);
}

TEST(Parity, StopShowsEveryRoomOffAndRefusesToStartOne) {
  House house;
  house.unit.set(HEAT_ON + 4, 1);
  house.boot();
  EXPECT_EQ(house.room(4).mode, CLIMATE_MODE_AUTO);
  house.set_master(CLIMATE_MODE_OFF);
  house.run(15000);
  EXPECT_EQ(house.unit.get(MODE), 0);
  EXPECT_EQ(house.room(4).mode, CLIMATE_MODE_OFF);
  const int published = house.room(4).publish_count_;
  house.set_on(4, true);
  EXPECT_GT(house.room(4).publish_count_, published) << "Home Assistant must be told it stays off";
  house.run(10000);
  EXPECT_EQ(house.room(4).mode, CLIMATE_MODE_OFF);
  EXPECT_EQ(writes_of(house, HEAT_ON + 4), 0u);
  house.set_target(4, 20.0F);  // a target may still be prepared
  house.run(10000);
  EXPECT_EQ(house.unit.get(HEAT_TARGET + 4), 200);
}

TEST(Parity, LeavingStopFollowsTheRoomsTheUnitSwitchesOn) {
  House house;
  house.unit.set(MODE, 0);
  house.boot();
  house.set_master(CLIMATE_MODE_HEAT);
  EXPECT_LE(house.run_until([&] { return house.room(1).mode == CLIMATE_MODE_AUTO; }, 60000), 25000u);
  house.run(30000);
  for (int zone = 1; zone <= ROOMS; zone++)
    EXPECT_EQ(house.room(zone).mode, CLIMATE_MODE_AUTO);
  EXPECT_EQ(house.unit.writes.size(), 1u);
}

TEST(Parity, ARoomTurnedOffWhileTheUnitStartsEndsOff) {
  House house;
  house.unit.set(MODE, 0);
  house.boot();
  house.set_master(CLIMATE_MODE_HEAT);
  house.run(4000);
  house.set_on(2, false);
  house.set_on(3, false);
  house.run(60000);
  EXPECT_EQ(house.unit.get(HEAT_ON + 2), 0);
  EXPECT_EQ(house.unit.get(HEAT_ON + 3), 0);
  EXPECT_EQ(house.unit.get(HEAT_ON + 1), 1);
  EXPECT_EQ(house.room(2).mode, CLIMATE_MODE_OFF);
}

TEST(Parity, AModeNeverTakenComesBack) {
  House house;
  house.boot();
  house.unit.busy_for(150000);
  house.set_master(CLIMATE_MODE_COOL);
  house.run(170000);
  EXPECT_EQ(house.unit.get(MODE), 1);
  EXPECT_EQ(house.ha->master().mode, CLIMATE_MODE_HEAT);
  EXPECT_FLOAT_EQ(house.room(1).target_temperature, 22.0F);
}

// === Heating or resting ===

TEST(Parity, TheActionFollowsTheRoomWithItsMargins) {
  House house;
  house.unit.set(HEAT_ON + 1, 1);
  house.unit.set(ROOM_TEMP + 1, 220);
  house.boot();
  const auto action_at = [&](int tenths) {
    house.unit.set(ROOM_TEMP + 1, tenths);
    house.run(35000);
    return house.room(1).action;
  };
  EXPECT_EQ(house.room(1).action, CLIMATE_ACTION_IDLE);
  EXPECT_EQ(action_at(218), CLIMATE_ACTION_IDLE);
  EXPECT_EQ(action_at(217), CLIMATE_ACTION_HEATING);
  EXPECT_EQ(action_at(221), CLIMATE_ACTION_HEATING);
  EXPECT_EQ(action_at(222), CLIMATE_ACTION_IDLE);
  EXPECT_EQ(house.room(2).action, CLIMATE_ACTION_OFF);
}

TEST(Parity, TheActionWaitsForTheUnitNotForTheRequest) {
  House house;
  house.boot();
  house.unit.busy_for(30000);
  house.room(2).make_call().set_mode(CLIMATE_MODE_AUTO).set_target_temperature(25.0F).perform();
  house.run(20000);
  EXPECT_EQ(house.room(2).mode, CLIMATE_MODE_AUTO);
  EXPECT_EQ(house.room(2).action, CLIMATE_ACTION_OFF);
  house.run(50000);
  EXPECT_EQ(house.room(2).action, CLIMATE_ACTION_HEATING);
}

// === Long runs ===

TEST(Parity, TheClocksWrapChangesNothing) {
  House house(false);
  house.boot();
  // 49 days of uptime, in jumps short enough for the timers to follow.
  for (const uint32_t to : {0x40000000u, 0x80000000u, 0xC0000000u, 0xFFFFFFFFu - 45000}) {
    esphome::test_clock::set_ms(to);
    house.run(40000);
  }
  EXPECT_FLOAT_EQ(house.room(4).target_temperature, 19.0F);
  house.set_target(4, 20.0F);
  house.run(10000);
  house.set_on(4, true);
  house.run(60000);
  EXPECT_EQ(house.unit.get(HEAT_TARGET + 4), 200);
  EXPECT_EQ(house.unit.get(HEAT_ON + 4), 1);
}

/// Hours of random orders, wall settings, busy and silent moments: whoever spoke last wins, and the display agrees with
/// the unit each time things calm down.
TEST(Parity, AfterAnyMixOfEventsTheLastWordWins) {
  for (uint32_t seed = 1; seed <= 12; seed++) {
    SCOPED_TRACE(seed);
    House house(false);
    house.boot();
    std::mt19937 dice(seed);
    const auto roll = [&](int sides) { return static_cast<int>(dice() % sides); };
    std::map<uint16_t, int> last;
    for (int round = 0; round < 25; round++) {
      house.unit.set_delay(roll(4) * 1000);
      for (int event = roll(5) + 1; event > 0; event--) {
        const int zone = roll(ROOMS) + 1;
        const int target = 160 + 5 * roll(20);
        switch (roll(6)) {
          case 0:
          case 1:
            house.set_target(zone, target / 10.0F);
            last[HEAT_TARGET + zone] = target;
            break;
          case 2:
            last[HEAT_ON + zone] = roll(2);
            house.set_on(zone, last[HEAT_ON + zone] == 1);
            break;
          case 3:
            // A wall setting needs the unit free, and what we sent before to be settled.
            house.run_until([&] { return house.settled(); }, 200000);
            house.run(4000);
            last[HEAT_TARGET + zone] = target;
            house.wall(zone, HEAT_TARGET, target, roll(2) == 0);
            break;
          case 4:
            house.unit.busy_for(roll(20) * 1000);
            break;
          default:
            house.measurement(zone);
        }
        house.run(roll(40) * 100);
      }
      house.run_until([&] { return house.settled(); }, 200000);
      house.run(80000);  // a refresh, and one more after a busy moment
      for (const auto &[entry, value] : last)
        ASSERT_EQ(house.unit.get(entry), value) << std::hex << entry << " round " << std::dec << round;
      for (int zone = 1; zone <= ROOMS; zone++) {
        ASSERT_FLOAT_EQ(house.room(zone).target_temperature, house.unit.get(HEAT_TARGET + zone) / 10.0F);
        ASSERT_EQ(house.room(zone).mode == CLIMATE_MODE_AUTO, house.unit.get(HEAT_ON + zone) == 1);
      }
    }
  }
}

}  // namespace
