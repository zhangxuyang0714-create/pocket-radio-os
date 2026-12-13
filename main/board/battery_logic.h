#pragma once

#include <algorithm>
#include <cstdint>

namespace board {

enum class ChargeState : uint8_t {
  Unknown = 0,
  Charging,
  Discharging,
};

struct BatteryInfo {
  bool valid = false;
  int32_t voltage_mv = 0;
  int32_t level_pct = -1;  // -1 when invalid/unknown; 0..100 estimated from ADC voltage
  ChargeState charge_state = ChargeState::Unknown;
  bool charging_known = false;
  bool is_charging = false;
  bool usb_connected = false;  // USB Serial/JTAG host connection (NOT equivalent to charging)
};

// Pure host-testable classifier for raw M5.Power / ADC readings.
// raw_chg_state: 0 = is_discharging, 1 = is_charging, other (e.g. 2 / -1) = charge_unknown.
inline BatteryInfo classify_battery_reading(int32_t raw_mv,
                                            int32_t raw_level,
                                            int raw_chg_state,
                                            bool usb_connected) {
  BatteryInfo info{};
  // Single-cell LiPo valid measurement window: 2000 mV .. 5200 mV
  const bool mv_ok = (raw_mv >= 2000 && raw_mv <= 5200);
  const bool lvl_ok = (raw_level >= 0);
  if (mv_ok && lvl_ok) {
    info.valid = true;
    info.voltage_mv = raw_mv;
    info.level_pct = std::clamp<int32_t>(raw_level, 0, 100);
  } else {
    info.valid = false;
    info.voltage_mv = 0;
    info.level_pct = -1;
  }

  if (raw_chg_state == 1) {
    info.charge_state = ChargeState::Charging;
    info.charging_known = true;
    info.is_charging = true;
  } else if (raw_chg_state == 0) {
    info.charge_state = ChargeState::Discharging;
    info.charging_known = true;
    info.is_charging = false;
  } else {
    info.charge_state = ChargeState::Unknown;
    info.charging_known = false;
    info.is_charging = false;
  }

  // Strictly separate USB data connection from battery charging status.
  info.usb_connected = usb_connected;
  return info;
}

inline bool is_effective_charging(const BatteryInfo& bat) {
  return bat.charge_state == ChargeState::Charging ||
         bat.usb_connected ||
         (bat.valid && bat.voltage_mv >= 4210);
}

inline bool should_refresh_battery_screen(bool screen_on,
                                          bool in_help,
                                          bool is_battery_screen,
                                          int64_t now_ms,
                                          int64_t last_refresh_ms,
                                          int64_t interval_ms = 1500) {
  if (!screen_on || in_help || !is_battery_screen) {
    return false;
  }
  return (now_ms - last_refresh_ms) >= interval_ms;
}

}  // namespace board
