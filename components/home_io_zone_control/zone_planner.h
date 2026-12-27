#pragma once

/// @file zone_planner.h
/// @brief What the hub knows of an Atlantic Zone Control's rooms, and which entry to read or write next.
///
/// Pure logic, without radio or ESPHome (tests/zone_control). zone() is what the device reports, shown_zone() the same
/// with the values still being asked for in place, until the device takes or refuses them: a
/// requested value is written, read back, and written again until the device reports it or WRITE_BUDGET_MS is spent.
/// This is needed because the device serves one session at a time and declines ours while a TaHoma polls it, and
/// because a write it accepted can still read as the old value for a few seconds. A value set meanwhile on the room
/// thermostat or in the vendor app wins over ours.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace esphome {
namespace home_io_zone_control {

static constexpr uint8_t ZONE_COUNT = 8;
static constexpr int16_t TARGET_MIN_DC = 160;  ///< Tenths of a degree, the limits the device declares.
static constexpr int16_t TARGET_MAX_DC = 300;
static constexpr int16_t COOLING_TARGET_MIN_DC = 180;  ///< Cooling starts higher than heating.

/// How a read or a write ended, as far as the planner cares.
enum class Outcome : uint8_t {
  OK,         ///< The value was read, or the write acknowledged.
  DECLINED,   ///< The device answered that it does not take it now.
  NO_ANSWER,  ///< The device stayed silent.
  FAILED,     ///< Anything else: cut short, empty or unexpected.
};

/// What a room can be asked. Heating and cooling keep a target and a switch of their own.
enum class Setting : uint8_t { HEATING_TARGET, HEATING_ON, COOLING_TARGET, COOLING_ON };
static constexpr size_t SETTING_COUNT = 4;

/// What the whole unit does. Leaving STOP switches every room on, by the unit's own doing.
enum class MasterMode : uint8_t { STOP = 0, HEATING = 1, COOLING = 2 };

/// A room as the running mode shows it: the cooling side while the unit cools, the heating side otherwise.
struct ZoneState {
  std::optional<MasterMode> mode;
  std::optional<int16_t> room_dc;    ///< Room temperature, tenths of a degree.
  std::optional<int16_t> target_dc;  ///< Target of the running side.
  std::optional<bool> on;            ///< Whether the room heats or cools; false in STOP whatever its switch says.
  bool operator==(const ZoneState &) const = default;
};

struct Operation {
  bool write;
  uint16_t offset;
  std::vector<uint8_t> value;
};

/// How far a room falls short of its target when it starts, and goes past it when it stops, in tenths of a degree.
/// Fitted on the unit's own meter over 10 days.
static constexpr int16_t ZONE_START_DC = 3;
static constexpr int16_t ZONE_STOP_DC = 2;

/// Whether a room asks for heat (or cold) now; the unit does not say it. In between, what it did last holds.
inline bool zone_calling(const ZoneState &state, bool previous) {
  if (state.on != true || !state.room_dc.has_value() || !state.target_dc.has_value())
    return false;
  const int16_t rise = *state.target_dc - *state.room_dc;
  const int16_t missing = state.mode == MasterMode::COOLING ? -rise : rise;
  return missing >= ZONE_START_DC || (missing > -ZONE_STOP_DC && previous);
}

class ZonePlanner {
 public:
  static constexpr uint32_t VERIFY_DELAY_MS = 700;
  static constexpr uint32_t FOREIGN_WRITE_DELAY_MS = 1500;
  /// The unit switches every room on by itself about 15 s after it leaves STOP.
  static constexpr uint32_t ROOMS_ON_MS = 25000;
  static constexpr uint32_t START_REFRESH_MS = 5000;
  static constexpr uint32_t RETRY_DELAY_MS = 1500;  ///< Doubled at each refusal, up to RETRY_DELAY_MAX_MS.
  static constexpr uint32_t RETRY_DELAY_MAX_MS = 10000;
  static constexpr uint32_t WRITE_BUDGET_MS = 120000;
  static constexpr uint8_t VERIFY_READS = 5;
  static constexpr uint8_t TABLE_ATTEMPTS = 4;
  static constexpr uint8_t STALE_CYCLES = 6;  ///< Missed refreshes after which a table's values are dropped.

  explicit ZonePlanner(uint32_t refresh_ms = 30000) : refresh_ms_(refresh_ms) {}
  void set_refresh_ms(uint32_t refresh_ms) { this->refresh_ms_ = refresh_ms; }

  /// Asks a room (1 to 8) for a value; a later request for the same setting replaces it. False when out of range.
  bool request(uint8_t zone, Setting setting, int16_t value, uint32_t now) {
    if (zone < 1 || zone > ZONE_COUNT)
      return false;
    const size_t slot = index_(zone, setting);
    const int16_t lowest = setting == Setting::COOLING_TARGET ? COOLING_TARGET_MIN_DC : TARGET_MIN_DC;
    if (is_target_(slot) ? value < lowest || value > TARGET_MAX_DC : value != 0 && value != 1)
      return false;
    this->ask_(slot, value, now);
    return true;
  }

  void request_mode(MasterMode mode, uint32_t now) { this->ask_(MODE_SLOT, static_cast<int16_t>(mode), now); }

  /// The mode the unit is in, or is going to: the side a new request is meant for.
  std::optional<MasterMode> intended_mode() const {
    const std::optional<Pending> &asked = this->pending_[MODE_SLOT];
    return asked.has_value() ? std::optional<MasterMode>(static_cast<MasterMode>(asked->value)) : this->mode();
  }

  /// The operation that is due, if any: requested values first, oldest first, then the table waiting the longest.
  std::optional<Operation> next(uint32_t now) const {
    if (this->quiet_ && !due_(this->quiet_until_ms_, now))
      return std::nullopt;
    const Pending *oldest = nullptr;
    size_t slot = 0;
    for (size_t i = 0; i < this->pending_.size(); i++) {
      const auto &pending = this->pending_[i];
      if (pending.has_value() && due_(pending->next_ms, now) && !this->held_(i, now) &&
          (oldest == nullptr || static_cast<int32_t>(pending->sequence - oldest->sequence) < 0)) {
        oldest = &*pending;
        slot = i;
      }
    }
    if (oldest != nullptr) {
      if (oldest->reads_left > 0)
        return Operation{false, entry_(slot), {}};
      return Operation{true, entry_(slot), encode_(slot, oldest->value)};
    }
    const Table *table = nullptr;
    for (const Table &candidate : this->tables_) {
      // While a mode is asked for, its own reads tell what the unit does.
      if (candidate.offset == ENTRY_MODE && this->pending_[MODE_SLOT].has_value())
        continue;
      if (!this->needed_(candidate.offset) || (candidate.started && !due_(candidate.next_ms, now)))
        continue;
      if (table == nullptr || (table->started && !candidate.started) ||
          (table->started == candidate.started && static_cast<int32_t>(candidate.next_ms - table->next_ms) < 0))
        table = &candidate;
    }
    if (table == nullptr)
      return std::nullopt;
    return Operation{false, table->offset, {}};
  }

  /// The result of an operation next() returned. A request made meanwhile for the same setting is left alone.
  void on_result(const Operation &operation, Outcome outcome, const std::vector<uint8_t> &value, uint32_t now) {
    // Forgotten once past, so the clock's wrap cannot bring them back.
    this->quiet_ = this->quiet_ && !due_(this->quiet_until_ms_, now);
    this->started_up_ = this->starting_(now);
    const bool asked_mode = operation.offset == ENTRY_MODE && this->pending_[MODE_SLOT].has_value();
    for (Table &table : this->tables_) {
      if (table.offset == operation.offset && !operation.write && !asked_mode) {
        this->on_table_(table, outcome, value, now);
        return;
      }
    }
    for (size_t slot = 0; slot < this->pending_.size(); slot++) {
      if (entry_(slot) == operation.offset && this->pending_[slot].has_value())
        this->on_entry_(slot, operation, outcome, value, now);
    }
  }

  /// Somebody else is writing the entry `offset`: stay out of their session, then read what they changed. The room
  /// thermostats also write their measurements, about once a minute each: those wait for the ordinary refresh.
  void on_foreign_write(uint16_t offset, uint32_t now) {
    this->quiet_ = true;
    this->quiet_until_ms_ = now + FOREIGN_WRITE_DELAY_MS;
    for (Table &table : this->tables_) {
      const bool written = offset == table.offset || (offset > table.offset && offset <= table.offset + ZONE_COUNT);
      if (written && table.offset != TABLE_ROOM && table.started) {
        table.next_ms = this->quiet_until_ms_;
        table.reread = true;
      }
    }
    // A request still under way looks before it writes: theirs is the later one.
    for (size_t slot = 0; slot < this->pending_.size(); slot++) {
      std::optional<Pending> &pending = this->pending_[slot];
      if (pending.has_value() && pending->before.has_value() && entry_(slot) == offset) {
        pending->reads_left = std::max<uint8_t>(pending->reads_left, 1);
        pending->next_ms = this->quiet_until_ms_;
      }
    }
  }

  ZoneState zone(uint8_t zone) const {
    const std::optional<MasterMode> mode = this->mode();
    const bool cooling = mode == MasterMode::COOLING;
    ZoneState state{mode, this->rooms_[zone - 1],
                    this->shown_[index_(zone, cooling ? Setting::COOLING_TARGET : Setting::HEATING_TARGET)],
                    std::nullopt};
    const std::optional<int16_t> on = this->shown_[index_(zone, cooling ? Setting::COOLING_ON : Setting::HEATING_ON)];
    if (mode == MasterMode::STOP) {
      state.on = false;
    } else if (mode.has_value() && on.has_value()) {
      state.on = *on != 0;
    }
    return state;
  }
  /// The room as it will be once the requests under way are taken; back to zone() when one is given up.
  ZoneState shown_zone(uint8_t zone) const {
    ZoneState state = this->zone(zone);
    const std::optional<MasterMode> mode = this->intended_mode();
    const bool cooling = mode == MasterMode::COOLING;
    const auto &target = this->pending_[index_(zone, cooling ? Setting::COOLING_TARGET : Setting::HEATING_TARGET)];
    const auto &on = this->pending_[index_(zone, cooling ? Setting::COOLING_ON : Setting::HEATING_ON)];
    if (target.has_value())
      state.target_dc = target->value;
    if (mode == MasterMode::STOP) {
      state.on = false;
    } else if (on.has_value()) {
      state.on = on->value != 0;
    }
    return state;
  }
  /// Whether a request for this room is still waiting for the device to take it.
  bool waiting(uint8_t zone) const {
    const auto first = this->pending_.begin() + (zone - 1) * SETTING_COUNT;
    return std::any_of(first, first + SETTING_COUNT, [](const auto &pending) { return pending.has_value(); });
  }
  bool mode_waiting() const { return this->pending_[MODE_SLOT].has_value(); }
  std::optional<MasterMode> mode() const {
    const std::optional<int16_t> &mode = this->shown_[MODE_SLOT];
    return mode.has_value() ? std::optional<MasterMode>(static_cast<MasterMode>(*mode)) : std::nullopt;
  }
  bool pending(uint8_t zone, Setting setting) const { return this->pending_[index_(zone, setting)].has_value(); }
  /// Requests given up because the device never reported the value.
  uint32_t failures() const { return this->failures_; }

 private:
  static constexpr uint8_t PRESENT = 0x80;  ///< First byte of an answer that carries a value (0x81: none for now).
  static constexpr uint16_t TABLE_ROOM = 0x0189;
  static constexpr uint16_t ENTRY_MODE = 0x0027;
  static constexpr uint16_t TABLE_HEAT_ON = 0x01BB;
  static constexpr uint16_t TABLE_COOL_ON = 0x01CC;
  static constexpr uint16_t TABLE_HEAT_TARGET = 0x01E4;
  static constexpr uint16_t TABLE_COOL_TARGET = 0x01F5;
  static constexpr size_t MODE_SLOT = ZONE_COUNT * SETTING_COUNT;  ///< After the rooms' settings.

  struct Pending {
    int16_t value;
    uint32_t since_ms;
    uint32_t next_ms;
    uint32_t sequence;
    uint8_t reads_left;  ///< 0: write next; otherwise the reads left before writing again.
    uint8_t refusals{0};
    std::optional<int16_t> before;  ///< What the unit showed when asked; empty when that says nothing.
    bool declined{false};           ///< The unit refused it at least once.
    bool maybe_taken{false};        ///< A write was accepted, or its answer was lost.
  };
  struct Table {
    uint16_t offset;
    bool started{false};
    uint32_t next_ms{0};
    uint32_t read_ms{0};
    uint8_t attempts{0};
    bool reread{false};  ///< Written by somebody else: a read under way may have missed it.
  };

  /// A room's request waits for the mode asked before it, and its switch for the unit to have switched the rooms on.
  bool held_(size_t slot, uint32_t now) const {
    if (slot == MODE_SLOT)
      return false;
    return this->pending_[MODE_SLOT].has_value() || (!is_target_(slot) && this->starting_(now));
  }
  bool starting_(uint32_t now) const { return this->started_up_ && now - this->started_up_ms_ < ROOMS_ON_MS; }

  static bool due_(uint32_t when, uint32_t now) { return static_cast<int32_t>(now - when) >= 0; }
  static size_t index_(uint8_t zone, Setting setting) {
    return (zone - 1) * SETTING_COUNT + static_cast<size_t>(setting);
  }
  static bool is_target_(size_t slot) {
    const auto setting = static_cast<Setting>(slot % SETTING_COUNT);
    return slot != MODE_SLOT && (setting == Setting::HEATING_TARGET || setting == Setting::COOLING_TARGET);
  }
  static uint16_t table_of_(size_t slot) {
    static constexpr uint16_t TABLES[SETTING_COUNT] = {TABLE_HEAT_TARGET, TABLE_HEAT_ON, TABLE_COOL_TARGET,
                                                       TABLE_COOL_ON};
    return slot == MODE_SLOT ? ENTRY_MODE : TABLES[slot % SETTING_COUNT];
  }
  /// The entry of a room follows its table: table + room number.
  static uint16_t entry_(size_t slot) {
    return slot == MODE_SLOT ? ENTRY_MODE : table_of_(slot) + static_cast<uint16_t>(slot / SETTING_COUNT) + 1;
  }
  /// The unit keeps a side's values to itself while the other one runs.
  bool needed_(uint16_t table) const {
    const bool cooling = this->mode() == MasterMode::COOLING;
    if (table == TABLE_COOL_ON || table == TABLE_COOL_TARGET)
      return cooling;
    return (table != TABLE_HEAT_ON && table != TABLE_HEAT_TARGET) || !cooling;
  }

  void ask_(size_t slot, int16_t value, uint32_t now) {
    std::optional<Pending> &pending = this->pending_[slot];
    Pending asked{value, now, now, this->sequence_++, 0, 0, std::nullopt};
    // After a request that replaces one the unit may have taken, the unit may show the first one: only then is a value
    // we do not expect no sign of somebody else.
    if (!pending.has_value()) {
      asked.before = this->shown_[slot];
    } else if (!pending->maybe_taken) {
      asked.before = pending->before;
    }
    pending = asked;
  }
  static std::vector<uint8_t> encode_(size_t slot, int16_t value) {
    if (is_target_(slot))
      return {static_cast<uint8_t>(value >> 8), static_cast<uint8_t>(value)};
    return {static_cast<uint8_t>(value)};
  }

  /// A unit busy with another controller is asked less and less often; one that answers resets the wait.
  static uint32_t retry_delay_(Pending &pending, Outcome outcome) {
    if (outcome == Outcome::OK) {
      pending.refusals = 0;
      return RETRY_DELAY_MS;
    }
    const uint32_t delay = std::min(RETRY_DELAY_MS << pending.refusals, RETRY_DELAY_MAX_MS);
    if (delay < RETRY_DELAY_MAX_MS)
      pending.refusals++;
    return delay;
  }

  void on_entry_(size_t slot, const Operation &operation, Outcome outcome, const std::vector<uint8_t> &value,
                 uint32_t now) {
    Pending &pending = *this->pending_[slot];
    std::vector<uint8_t> wanted = encode_(slot, pending.value);
    if (operation.write) {
      const bool taken = outcome == Outcome::OK && operation.value == wanted;
      if (outcome == Outcome::DECLINED) {
        pending.declined = true;
      } else {
        pending.maybe_taken = true;
        if (operation.value != wanted)
          pending.before.reset();  // the unit may show the value this request replaced
      }
      pending.reads_left = taken ? VERIFY_READS : 0;
      pending.next_ms = now + (taken ? VERIFY_DELAY_MS : retry_delay_(pending, outcome));
      if (outcome == Outcome::OK && !taken)
        pending.next_ms = now;  // another value was asked for during the write: send it at once
    } else {
      wanted.insert(wanted.begin(), PRESENT);
      const std::optional<int16_t> read = outcome == Outcome::OK && value.size() == wanted.size() && value[0] == PRESENT
                                              ? decode_(slot, &value[1])
                                              : std::nullopt;
      if (outcome == Outcome::OK && value == wanted && pending.reads_left > 0) {
        this->confirm_(slot, pending.value, now);
        this->pending_[slot].reset();
        return;
      }
      if (read.has_value() && pending.reads_left > 0 && pending.before.has_value() && *read != *pending.before) {
        this->confirm_(slot, *read, now);  // somebody else set it since: theirs stays
        this->pending_[slot].reset();
        return;
      }
      // Only an answer that shows the old value speaks for writing again: after a silence, somebody may have set it.
      const bool answered = read.has_value();
      if (answered && pending.reads_left > 0)
        pending.reads_left--;
      if (pending.reads_left > 0)
        pending.next_ms = now + retry_delay_(pending, outcome);
      if (!answered && now - pending.since_ms >= WRITE_BUDGET_MS)
        pending.reads_left = 0;
    }
    // An accepted write is always read back; only a further write needs budget.
    if (pending.reads_left == 0 && pending.next_ms - pending.since_ms >= WRITE_BUDGET_MS) {
      this->pending_[slot].reset();
      this->failures_++;
      if (slot == MODE_SLOT)
        this->drop_other_side_();
    }
  }

  void confirm_(size_t slot, int16_t value, uint32_t now) {
    if (slot == MODE_SLOT) {
      this->store_mode_(static_cast<uint8_t>(value), now);
    } else {
      this->shown_[slot] = value;
    }
  }

  /// Another mode shows another side: what was known of the switches and targets may be old, so read them at once.
  void store_mode_(uint8_t mode, uint32_t now) {
    std::optional<int16_t> &shown = this->shown_[MODE_SLOT];
    const std::optional<int16_t> read =
        mode <= static_cast<uint8_t>(MasterMode::COOLING) ? std::optional<int16_t>(mode) : std::nullopt;
    if (shown == read)
      return;
    const bool first = !shown.has_value();
    const bool from_stop = shown == static_cast<int16_t>(MasterMode::STOP);
    shown = read;
    if (first)
      return;
    this->started_up_ = from_stop && read.has_value();
    this->started_up_ms_ = now;
    for (std::optional<Pending> &pending : this->pending_) {
      if (this->started_up_ && pending.has_value())
        pending->since_ms = pending->next_ms = now;  // held until the rooms are on: the budget starts then
    }
    for (Table &table : this->tables_) {
      if (table.offset == TABLE_ROOM || table.offset == ENTRY_MODE)
        continue;
      this->clear_(table.offset);
      table.next_ms = now;
      table.read_ms = now;
      table.attempts = 0;
    }
    this->drop_other_side_();
  }

  /// A request for the side that does not run can neither be checked nor seen.
  void drop_other_side_() {
    for (size_t slot = 0; slot < MODE_SLOT; slot++) {
      if (this->pending_[slot].has_value() && !this->needed_(table_of_(slot))) {
        this->pending_[slot].reset();
        this->failures_++;
      }
    }
  }

  void on_table_(Table &table, Outcome outcome, const std::vector<uint8_t> &value, uint32_t now) {
    const bool wide =
        table.offset == TABLE_ROOM || table.offset == TABLE_HEAT_TARGET || table.offset == TABLE_COOL_TARGET;
    const size_t size = table.offset == ENTRY_MODE ? 1 : ZONE_COUNT * (wide ? 2 : 1);
    const bool complete = outcome == Outcome::OK && value.size() > size && value[0] == PRESENT;
    if (!table.started) {
      table.started = true;
      table.read_ms = now;
    }
    if (complete) {
      table.read_ms = now;
      this->store_(table.offset, &value[1], now);
      this->confirm_from_table_(table.offset);
    } else if (now - table.read_ms >= STALE_CYCLES * this->refresh_ms_) {
      this->clear_(table.offset);
    }
    // A silent unit is off or out of reach: each try blocks the loop for seconds, so it waits for the next refresh.
    table.attempts =
        complete || outcome == Outcome::NO_ANSWER || table.attempts + 1 >= TABLE_ATTEMPTS ? 0 : table.attempts + 1;
    table.next_ms = now + (table.attempts > 0 ? RETRY_DELAY_MS : this->refresh_ms_);
    // The rooms come on by themselves some seconds after the unit starts: follow them.
    const bool switches = table.offset == TABLE_HEAT_ON || table.offset == TABLE_COOL_ON;
    if (switches && this->starting_(now))
      table.next_ms = now + std::min(START_REFRESH_MS, this->refresh_ms_);
    if (table.reread && !due_(this->quiet_until_ms_, now))  // no read starts in the quiet time: this one began before
      table.next_ms = this->quiet_until_ms_;
    table.reread = false;
  }

  /// A table that shows an accepted value confirms it as well as the entry does. One that shows a value set since a
  /// refused request ends that request: the later setting stays.
  void confirm_from_table_(uint16_t table) {
    for (size_t slot = 0; slot < this->pending_.size(); slot++) {
      std::optional<Pending> &pending = this->pending_[slot];
      if (!pending.has_value() || table_of_(slot) != table || !this->shown_[slot].has_value())
        continue;
      const bool confirmed = pending->reads_left > 0 && this->shown_[slot] == pending->value;
      const bool overtaken = pending->declined && pending->before.has_value() &&
                             this->shown_[slot] != pending->before && this->shown_[slot] != pending->value;
      if (confirmed || overtaken)
        pending.reset();
    }
  }

  void store_(uint16_t table, const uint8_t *data, uint32_t now) {
    if (table == ENTRY_MODE) {
      this->store_mode_(data[0], now);
      return;
    }
    if (table == TABLE_ROOM) {
      for (size_t zone = 0; zone < ZONE_COUNT; zone++)
        this->rooms_[zone] = temperature_(data + zone * 2);
      return;
    }
    for (size_t slot = 0; slot < MODE_SLOT; slot++) {
      if (table_of_(slot) != table)
        continue;
      const size_t zone = slot / SETTING_COUNT;
      if (is_target_(slot)) {
        this->shown_[slot] = temperature_(data + zone * 2);
      } else {
        this->shown_[slot] = data[zone] <= 1 ? std::optional<int16_t>(data[zone]) : std::nullopt;
      }
    }
  }

  /// The value of an entry, if it is one the setting can have.
  static std::optional<int16_t> decode_(size_t slot, const uint8_t *data) {
    if (is_target_(slot))
      return temperature_(data);
    const uint8_t last = slot == MODE_SLOT ? static_cast<uint8_t>(MasterMode::COOLING) : 1;
    return data[0] <= last ? std::optional<int16_t>(data[0]) : std::nullopt;
  }

  /// A room the unit does not have reads 0; 0xFFFF is no value.
  static std::optional<int16_t> temperature_(const uint8_t *data) {
    const uint16_t number = data[0] << 8 | data[1];
    return number > 0 && number < 600 ? std::optional<int16_t>(static_cast<int16_t>(number)) : std::nullopt;
  }

  void clear_(uint16_t table) {
    if (table == TABLE_ROOM)
      this->rooms_.fill(std::nullopt);
    for (size_t slot = 0; slot < this->shown_.size(); slot++) {
      if (table_of_(slot) == table)
        this->shown_[slot].reset();
    }
  }

  uint32_t refresh_ms_;
  uint32_t sequence_{0};
  uint32_t failures_{0};
  uint32_t quiet_until_ms_{0};
  uint32_t started_up_ms_{0};
  bool quiet_{false};
  bool started_up_{false};
  std::array<std::optional<int16_t>, ZONE_COUNT> rooms_{};
  std::array<std::optional<int16_t>, MODE_SLOT + 1> shown_{};
  std::array<std::optional<Pending>, MODE_SLOT + 1> pending_{};
  std::array<Table, 6> tables_{
      {{ENTRY_MODE}, {TABLE_HEAT_ON}, {TABLE_COOL_ON}, {TABLE_HEAT_TARGET}, {TABLE_COOL_TARGET}, {TABLE_ROOM}}};
};

}  // namespace home_io_zone_control
}  // namespace esphome
