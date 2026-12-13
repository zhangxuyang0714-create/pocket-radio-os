#pragma once

#include <cstdint>
#include <string>
#include "board/board.h"
#include "board/tca8418_keys.h"

namespace state {

struct KbdDiagSnapshot {
  bool has_event = false;
  keys::RawKeyEvent last_ev{};
  board::ImuData imu{};
  board::BatteryInfo bat{};
};

struct AppState {
  // Audio / UI settings (Stage 1: held in memory + loaded from SD if present)
  uint8_t volume_pct = 50;
  uint8_t default_volume_pct = 50;
  uint8_t brightness_pct = 60;
  uint16_t sleep_minutes = 0;       // 0 = unlimited, 15/30/45/60/90/120
  uint16_t screen_off_sec = 120;    // 0 = off, 60/120/300
  uint16_t dim_after_sec = 60;
  uint8_t fade_out_sec = 10;        // 0/5/10/15
  bool motion_wake = true;
  bool offline_wifi = false;
  bool playback_placeholder = false;

  // Screen power state
  bool screen_on = true;
  bool screen_dimmed = false;
  int64_t last_activity_ms = 0;

  // Transient bottom toast (e.g. volume change, uncommitted password warning)
  std::string toast_msg;
  int64_t toast_expire_ms = 0;
  bool toast_is_warning = false;

  // Placeholder screen selections (Stage 1)
  int radio_slot = 0;      // 0..6 sample stations, 7..9 unconfigured
  int ambient_slot = 0;    // 0..8 sample ambient sounds
  int synth_track = 0;     // 0..2
  uint8_t synth_gains[3] = {70, 30, 20};

  // Reload summary
  int sd_stations_count = 0;
  int sd_ambient_count = 0;
  int sd_presets_count = 0;

  // Keyboard diagnostic snapshot
  KbdDiagSnapshot diag{};
};

AppState& get();
void init();

void set_toast(const char* msg, int duration_ms = 1400, bool is_warning = false);
void clear_toast();
bool has_active_toast(int64_t now_ms);

void adjust_volume(int delta_pct);
void cycle_sleep_minutes(int dir);
void cycle_screen_off_sec(int dir);
void cycle_brightness_pct(int dir);
void cycle_fade_out_sec(int dir);
void adjust_default_volume(int delta_pct);

void touch_activity(int64_t now_ms);
void update_power_timers(int64_t now_ms);

}  // namespace state
