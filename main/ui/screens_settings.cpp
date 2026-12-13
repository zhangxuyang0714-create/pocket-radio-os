#include "ui/ui_manager.h"

#include <M5Unified.h>
#include <cstdio>
#include "board/board.h"
#include "board/tca8418_keys.h"
#include "esp_heap_caps.h"
#include "net/wifi_manager.h"
#include "power/power_manager.h"
#include "state/app_state.h"
#include "storage/sd_manager.h"
#include "ui/font/zh_font.h"
#include "ui/i18n_zh.h"
#include "ui/theme.h"

namespace ui {

static constexpr int kSettingsCount = 12;
static int s_settings_sel = 0;

static const char* format_setting_val(int idx, char* buf, size_t len) {
  const auto& st = state::get();
  switch (idx) {
    case 0: {
      const auto w = net::snapshot();
      if (!w.enabled) return i18n::wifi_off;
      if (w.status == net::WifiStatus::ConnectedIp) return i18n::wifi_connected;
      if (w.status == net::WifiStatus::Connecting) return i18n::connecting;
      return i18n::wifi_disconnected;
    }
    case 1:
      return sd::is_mounted() ? i18n::sd_mounted : i18n::sd_unmounted;
    case 2: {
      const auto bat = board::read_battery();
      if (!bat.valid) return i18n::bat_unknown;
      snprintf(buf, len, "%ld%%", static_cast<long>(bat.level_pct));
      return buf;
    }
    case 3:
      if (st.sleep_minutes == 0) return i18n::unlimited;
      snprintf(buf, len, "%u%s", static_cast<unsigned>(st.sleep_minutes), i18n::unit_min);
      return buf;
    case 4:
      if (st.screen_off_sec == 0) return i18n::off;
      snprintf(buf, len, "%u%s", static_cast<unsigned>(st.screen_off_sec), i18n::unit_sec);
      return buf;
    case 5:
      return st.motion_wake ? i18n::on : i18n::off;
    case 6:
      snprintf(buf, len, "%u%%", static_cast<unsigned>(st.brightness_pct));
      return buf;
    case 7:
      if (st.fade_out_sec == 0) return i18n::off;
      snprintf(buf, len, "%u%s", static_cast<unsigned>(st.fade_out_sec), i18n::unit_sec);
      return buf;
    case 8:
      snprintf(buf, len, "%u%%", static_cast<unsigned>(st.default_volume_pct));
      return buf;
    case 9:
      return i18n::confirm_exec;
    case 10:
    case 11:
      return i18n::settings_enter;
    default:
      return "";
  }
}

void render_settings() {
  static const char* const kLabels[kSettingsCount] = {
      i18n::wifi,
      i18n::sd,
      i18n::battery_power,
      i18n::sleep,
      i18n::screen_off,
      i18n::motion_wake,
      i18n::brightness,
      i18n::fade,
      i18n::default_volume,
      i18n::reload,
      i18n::kbd_diag,
      i18n::about,
  };

  const int page = s_settings_sel / theme::kMaxRows;
  const int total_pages = (kSettingsCount + theme::kMaxRows - 1) / theme::kMaxRows;
  char badge[16];
  snprintf(badge, sizeof(badge), "%d/%d", page + 1, total_pages);

  draw_status_bar(i18n::settings, badge);
  clear_content_area();

  const int base = page * theme::kMaxRows;
  for (int i = 0; i < theme::kMaxRows; ++i) {
    int idx = base + i;
    if (idx < kSettingsCount) {
      char val_buf[32]{};
      const char* val = format_setting_val(idx, val_buf, sizeof(val_buf));
      draw_list_row(i, idx == s_settings_sel, nullptr, kLabels[idx], val, 10);
    } else {
      draw_list_row(i, false, nullptr, "", "", 10);
    }
  }

  draw_bottom_bar(i18n::confirm_modify, i18n::back, theme::ACCENT, theme::TEXT_MUTED);
}

static void adjust_setting(int idx, int dir, bool is_confirm) {
  auto& st = state::get();
  switch (idx) {
    case 0:
      if (is_confirm) navigate_to(ScreenId::Wifi);
      break;
    case 1:
      if (is_confirm) navigate_to(ScreenId::SdCard);
      break;
    case 2:
      if (is_confirm) navigate_to(ScreenId::Battery);
      break;
    case 3:
      state::cycle_sleep_minutes(dir);
      break;
    case 4:
      state::cycle_screen_off_sec(dir);
      break;
    case 5:
      st.motion_wake = is_confirm ? !st.motion_wake : (dir > 0);
      power::mark_settings_dirty();
      break;
    case 6:
      state::cycle_brightness_pct(dir);
      break;
    case 7:
      state::cycle_fade_out_sec(dir);
      break;
    case 8:
      state::adjust_default_volume(dir * 5);
      break;
    case 9:
      if (is_confirm) {
        auto r = sd::reload_content();
        state::set_toast(r.ok ? i18n::sd_reload_ok : i18n::sd_reload_fail, 1600, !r.ok);
      }
      break;
    case 10:
      if (is_confirm) {
        st.diag.bat = board::read_battery();
        st.diag.imu = board::read_imu();
        navigate_to(ScreenId::KbdDiag);
      }
      break;
    case 11:
      if (is_confirm) navigate_to(ScreenId::About);
      break;
    default:
      break;
  }
}

void handle_settings(const input::RoutedEvent& ev) {
  if (ev.action == input::Action::Back) {
    go_back();
    return;
  }
  if (ev.action == input::Action::NavUp) {
    s_settings_sel = (s_settings_sel + kSettingsCount - 1) % kSettingsCount;
    mark_dirty(true);
  } else if (ev.action == input::Action::NavDown) {
    s_settings_sel = (s_settings_sel + 1) % kSettingsCount;
    mark_dirty(true);
  } else if (ev.action == input::Action::NavLeft) {
    adjust_setting(s_settings_sel, -1, false);
    mark_dirty(true);
  } else if (ev.action == input::Action::NavRight) {
    adjust_setting(s_settings_sel, 1, false);
    mark_dirty(true);
  } else if (ev.action == input::Action::Confirm) {
    adjust_setting(s_settings_sel, 1, true);
    mark_dirty(true);
  } else if (ev.action == input::Action::Digit) {
    if (ev.digit == 1) {
      s_settings_sel = 0;
      navigate_to(ScreenId::Wifi);
    } else if (ev.digit == 2) {
      s_settings_sel = 1;
      navigate_to(ScreenId::SdCard);
    } else if (ev.digit == 3) {
      s_settings_sel = 2;
      navigate_to(ScreenId::Battery);
    } else if (ev.digit >= 4 && ev.digit <= 9) {
      int target = ev.digit - 1;
      if (target < kSettingsCount) {
        s_settings_sel = target;
        mark_dirty(true);
      }
    } else if (ev.digit == 0) {
      s_settings_sel = 9;
      mark_dirty(true);
    }
  }
}

void render_kbd_diag() {
  draw_status_bar(i18n::kbd_diag);
  clear_content_area();

  auto& d = M5.Display;
  const auto& diag = state::get().diag;
  char line[96];

  if (diag.has_event) {
    const auto& ev = diag.last_ev;
    snprintf(line, sizeof(line), "%s 0x%02X  %s%u  [%s]",
             i18n::kbd_raw_prefix,
             static_cast<unsigned>(ev.raw_byte),
             i18n::kbd_code_prefix,
             static_cast<unsigned>(ev.code),
             ev.pressed ? i18n::kbd_state_down : i18n::kbd_state_up);
    zhfont::draw(d, 9, 24, line, zhfont::Size::S12, theme::ACCENT, theme::BG, zhfont::Align::Left, 222);

    snprintf(line, sizeof(line), "%s %s%u %s%u  %s %s",
             i18n::kbd_pos_prefix,
             i18n::kbd_row, static_cast<unsigned>(ev.row),
             i18n::kbd_col, static_cast<unsigned>(ev.col),
             i18n::kbd_key_prefix, keys::key_label(ev.row, ev.col));
    zhfont::draw(d, 9, 41, line, zhfont::Size::S12, theme::TEXT_PRIMARY, theme::BG, zhfont::Align::Left, 222);
  } else {
    zhfont::draw(d, 9, 24, i18n::kbd_wait_key, zhfont::Size::S12, theme::ACCENT, theme::BG,
                 zhfont::Align::Left, 222);
  }

  const auto m = keys::mod_state();
  snprintf(line, sizeof(line), "%s %s=%d %s=%d %s=%d",
           i18n::kbd_mods_prefix,
           i18n::kbd_fn, m.fn ? 1 : 0,
           i18n::kbd_aa, m.aa ? 1 : 0,
           i18n::kbd_caps, m.caps_lock ? 1 : 0);
  zhfont::draw(d, 9, 58, line, zhfont::Size::S12, theme::TEXT_PRIMARY, theme::BG, zhfont::Align::Left, 222);

  if (diag.imu.valid) {
    snprintf(line, sizeof(line), "%s X%+.2f Y%+.2f Z%+.2f",
             i18n::kbd_imu_prefix,
             static_cast<double>(diag.imu.ax),
             static_cast<double>(diag.imu.ay),
             static_cast<double>(diag.imu.az));
    zhfont::draw(d, 9, 75, line, zhfont::Size::S12, theme::TEXT_MUTED, theme::BG, zhfont::Align::Left, 222);
  } else {
    zhfont::draw(d, 9, 75, i18n::kbd_imu_na, zhfont::Size::S12, theme::TEXT_MUTED, theme::BG,
                 zhfont::Align::Left, 222);
  }

  const auto bat = board::read_battery();
  const bool chg = board::is_effective_charging(bat);
  if (bat.valid) {
    snprintf(line, sizeof(line), "%s %ldmV (%ld%% %s)",
             i18n::kbd_bat_prefix,
             static_cast<long>(bat.voltage_mv),
             static_cast<long>(bat.level_pct),
             chg ? i18n::charging : i18n::kbd_bat_est);
  } else {
    snprintf(line, sizeof(line), "%s %s", i18n::kbd_bat_prefix, i18n::bat_unknown);
  }
  zhfont::draw(d, 9, 92, line, zhfont::Size::S12,
               !bat.valid ? theme::REC_RED : (chg ? theme::CHG_GREEN : theme::TEXT_MUTED),
               theme::BG, zhfont::Align::Left, 222);

  draw_bottom_bar(i18n::kbd_press_any, i18n::kbd_back_hint, theme::TEXT_MUTED, theme::TEXT_PRIMARY);
}

void handle_kbd_diag(const input::RoutedEvent& ev) {
  if (ev.action == input::Action::Back) {
    go_back();
  }
}

void render_about() {
  draw_status_bar(i18n::about);
  clear_content_area();

  auto& d = M5.Display;
  char line[80];
  zhfont::draw(d, 9, 26, i18n::about_model, zhfont::Size::S12, theme::ACCENT, theme::BG, zhfont::Align::Left, 222);
  zhfont::draw(d, 9, 43, i18n::about_fw, zhfont::Size::S12, theme::TEXT_PRIMARY, theme::BG, zhfont::Align::Left, 222);
  zhfont::draw(d, 9, 60, i18n::about_idf, zhfont::Size::S12, theme::TEXT_MUTED, theme::BG, zhfont::Align::Left, 222);

  size_t free_ram = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  size_t min_ram = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
  snprintf(line, sizeof(line), "%s %u KB  %s %u KB",
           i18n::about_heap, static_cast<unsigned>(free_ram / 1024),
           i18n::about_min_heap, static_cast<unsigned>(min_ram / 1024));
  zhfont::draw(d, 9, 77, line, zhfont::Size::S12, theme::TEXT_MUTED, theme::BG, zhfont::Align::Left, 222);

  const auto bat = board::read_battery();
  const bool chg = board::is_effective_charging(bat);
  if (bat.valid) {
    snprintf(line, sizeof(line), "%s %ldmV (%ld%% %s)",
             i18n::kbd_bat_prefix,
             static_cast<long>(bat.voltage_mv),
             static_cast<long>(bat.level_pct),
             chg ? i18n::charging : i18n::kbd_bat_est);
  } else {
    snprintf(line, sizeof(line), "%s %s", i18n::kbd_bat_prefix, i18n::bat_unknown);
  }
  zhfont::draw(d, 9, 94, line, zhfont::Size::S12,
               !bat.valid ? theme::REC_RED : (chg ? theme::CHG_GREEN : theme::TEXT_MUTED),
               theme::BG, zhfont::Align::Left, 222);

  draw_bottom_bar(i18n::home, i18n::back, theme::TEXT_MUTED, theme::TEXT_PRIMARY);
}

void handle_about(const input::RoutedEvent& ev) {
  if (ev.action == input::Action::Back || ev.action == input::Action::Confirm) {
    go_back();
  }
}

int settings_debug_sel() {
  return s_settings_sel;
}

}  // namespace ui
