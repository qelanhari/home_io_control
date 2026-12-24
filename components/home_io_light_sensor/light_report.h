#pragma once

/// @file light_report.h
/// @brief The measurement of a Somfy outdoor light sensor. Pure logic, without radio or ESPHome (tests/zone_control).

#include <cstddef>
#include <cstdint>
#include <optional>

namespace esphome {
namespace home_io_light_sensor {

/// Lux of a sensor report: `00 05 <decimals> <u16 big-endian> ...`, the value being the number divided by ten to the
/// signed decimals: 02 68 B0 is 268.00 lx, 01 82 64 is 3338.0 lx, FF 1F 86 is 80700 lx. The first two were checked
/// against the vendor hub, as was zero decimals. Empty for anything else, and above what daylight reaches.
inline std::optional<float> lux_of(const uint8_t *data, size_t len) {
  constexpr size_t REPORT_SIZE = 8;
  constexpr float DAYLIGHT_MAX = 200000.0f;
  if (len != REPORT_SIZE || data[0] != 0x00 || data[1] != 0x05)
    return std::nullopt;
  const int decimals = static_cast<int8_t>(data[2]);
  if (decimals < -4 || decimals > 4)
    return std::nullopt;
  float lux = static_cast<float>(static_cast<uint32_t>(data[3]) << 8 | data[4]);
  for (int i = 0; i < decimals; i++)
    lux /= 10.0f;
  for (int i = 0; i > decimals; i--)
    lux *= 10.0f;
  return lux <= DAYLIGHT_MAX ? std::optional<float>(lux) : std::nullopt;
}

/// The report's last two bytes, read as the battery's millivolts (2882 on a sensor in service). Not confirmed: seen at
/// one value only. Empty outside what a battery can give.
inline std::optional<float> battery_volts_of(const uint8_t *data, size_t len) {
  if (len != 8 || data[0] != 0x00 || data[1] != 0x05)
    return std::nullopt;
  const uint32_t millivolts = static_cast<uint32_t>(data[6]) << 8 | data[7];
  return millivolts >= 1500 && millivolts <= 4500 ? std::optional<float>(millivolts / 1000.0f) : std::nullopt;
}

}  // namespace home_io_light_sensor
}  // namespace esphome
