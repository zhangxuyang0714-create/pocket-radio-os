#include "state/app_state.h"

#include <algorithm>
#include <cstdio>
#include "audio/audio_engine.h"
#include "esp_timer.h"
#include "power/power_manager.h"
#include "ui/i18n_zh.h"

namespace state {

static AppState s_app;

static int64_t now_ms() {
  return esp_timer_get_time() / 1000;
}

AppState& get() {
  return s_app;
}

void init() {
  s_app = AppState{};
  s_app.last_activity_ms = now_ms();
  s_app.diag.bat = board::read_battery();
  s_app.diag.imu = board::read_imu();
}

void set_toast(const char* msg, int duration_ms, bool is_warning) {
  s_app.toast_msg = msg ? msg : "";
  s_app.toast_expire_ms = now_ms() + duration_ms;
  s_app.toast_is_warning = is_warning;
}

void clear_toast() {
  s_app.toast_msg.clear();
  s_app.toast_expire_ms = 0;
  s_app.toast_is_warning = false;
}

bool has_active_toast(int64_t t_now) {
  if (s_app.toast_msg.empty()) return false;
  if (t_now >= s_app.toast_expire_ms) {
    s_app.toast_msg.clear();
    return false;
  }
  return true;
}

void adjust_volume(int delta_pct) {
  int next = static_cast<int>(s_app.volume_pct) + delta_pct;
  next = std::clamp(next, 0, 100);
  s_app.volume_pct = static_cast<uint8_t>(next);
  audio::AudioEngine::set_volume(s_app.volume_pct);
  power::mark_settings_dirty();
  char buf[40];
  snprintf(buf, sizeof(buf), "%s %u%%", i18n::volume, static_cast<unsigned>(s_app.volume_pct));
  set_toast(buf, 1200, false);
}

static int cycle_list(const int* vals, int count, int cur, int dir) {
  int idx = 0;
  for (int i = 0; i < count; ++i) {
    if (vals[i] == cur) {
      idx = i;
      break;
    }
  }
  idx = (idx + dir + count) % count;
  return vals[idx];
}

void cycle_sleep_minutes(int dir) {
  static constexpr int kVals[] = {0, 15, 30, 45, 60, 90, 120};
  s_app.sleep_minutes = static_cast<uint16_t>(
      cycle_list(kVals, sizeof(kVals) / sizeof(kVals[0]), s_app.sleep_minutes, dir));
  power::on_sleep_minutes_changed();
  power::mark_settings_dirty();
}

void cycle_screen_off_sec(int dir) {
  static constexpr int kVals[] = {60, 120, 300, 0};
  s_app.screen_off_sec = static_cast<uint16_t>(
      cycle_list(kVals, sizeof(kVals) / sizeof(kVals[0]), s_app.screen_off_sec, dir));
  s_app.dim_after_sec = (s_app.screen_off_sec > 0) ? (s_app.screen_off_sec / 2) : 0;
  power::mark_settings_dirty();
}

void cycle_brightness_pct(int dir) {
  static constexpr int kVals[] = {20, 40, 60, 80, 100};
  s_app.brightness_pct = static_cast<uint8_t>(
      cycle_list(kVals, sizeof(kVals) / sizeof(kVals[0]), s_app.brightness_pct, dir));
  board::set_backlight_pct(s_app.brightness_pct);
  power::mark_settings_dirty();
}

void cycle_fade_out_sec(int dir) {
  static constexpr int kVals[] = {0, 5, 10, 15};
  s_app.fade_out_sec = static_cast<uint8_t>(
      cycle_list(kVals, sizeof(kVals) / sizeof(kVals[0]), s_app.fade_out_sec, dir));
  power::mark_settings_dirty();
}

void adjust_default_volume(int delta_pct) {
  int next = static_cast<int>(s_app.default_volume_pct) + delta_pct;
  next = std::clamp(next, 0, 100);
  s_app.default_volume_pct = static_cast<uint8_t>(next);
  s_app.volume_pct = s_app.default_volume_pct;
  audio::AudioEngine::set_volume(s_app.volume_pct);
  power::mark_settings_dirty();
}

void touch_activity(int64_t t_now) {
  s_app.last_activity_ms = t_now;
  if (!s_app.screen_on) {
    s_app.screen_on = true;
    s_app.screen_dimmed = false;
    board::set_screen_power(true, s_app.brightness_pct);
  } else if (s_app.screen_dimmed) {
    s_app.screen_dimmed = false;
    board::set_backlight_pct(s_app.brightness_pct);
  }
}

void update_power_timers(int64_t t_now) {
  if (s_app.screen_off_sec == 0) return;
  const int64_t idle_ms = t_now - s_app.last_activity_ms;
  const int64_t off_ms = static_cast<int64_t>(s_app.screen_off_sec) * 1000;
  const int64_t dim_ms = static_cast<int64_t>(s_app.dim_after_sec) * 1000;

  if (s_app.screen_on && idle_ms >= off_ms) {
    s_app.screen_on = false;
    s_app.screen_dimmed = false;
    board::set_screen_power(false, s_app.brightness_pct);
  } else if (s_app.screen_on && !s_app.screen_dimmed && dim_ms > 0 && idle_ms >= dim_ms) {
    s_app.screen_dimmed = true;
    uint8_t dim_pct = std::max<uint8_t>(10, s_app.brightness_pct / 4);
    board::set_backlight_pct(dim_pct);
  }
}

}  // namespace state
