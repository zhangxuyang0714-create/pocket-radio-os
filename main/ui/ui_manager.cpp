#include "ui/ui_manager.h"

#include <M5Unified.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include "esp_timer.h"
#include "audio/audio_engine.h"
#include "state/app_state.h"
#include "storage/sd_manager.h"
#include "ui/font/zh_font.h"
#include "ui/i18n_zh.h"
#include "ui/theme.h"

namespace ui {

static M5Canvas s_strip(&M5.Display);
static ScreenId s_screen = ScreenId::Home;
static ScreenId s_prev_screen = ScreenId::Home;

static bool s_in_help = false;
static bool s_help_from_input = false;
static int s_help_page = 0;
static int s_help_row = 0;

static std::atomic<bool> s_dirty_full{true};
static std::atomic<bool> s_dirty_status{true};
static bool s_had_toast = false;
static const char* s_last_status_title = nullptr;
static char s_last_status_badge[32]{};
static bool s_has_last_status_badge = false;

M5Canvas& strip() {
  return s_strip;
}

void push_strip(int y, int height) {
  height = std::clamp(height, 1, 24);
  if (y + height > theme::kScreenH) {
    height = theme::kScreenH - y;
  }
  if (height <= 0) return;
  M5.Display.waitDMA();
  M5.Display.setClipRect(0, y, theme::kScreenW, height);
  s_strip.pushSprite(0, y);
  M5.Display.clearClipRect();
}

void init() {
  s_strip.setColorDepth(16);
  s_strip.createSprite(theme::kScreenW, 24);
  M5.Display.fillScreen(theme::BG);
  s_screen = ScreenId::Home;
  s_prev_screen = ScreenId::Home;
  s_in_help = false;
  s_dirty_full = true;
  s_dirty_status = true;
}

void mark_dirty(bool full) {
  if (full) {
    s_dirty_full.store(true, std::memory_order_release);
  }
  s_dirty_status.store(true, std::memory_order_release);
}

void mark_status_dirty() {
  s_dirty_status.store(true, std::memory_order_release);
}

ScreenId current_screen() {
  return s_screen;
}

bool is_in_help() {
  return s_in_help;
}

bool is_in_text_input() {
  if (s_in_help) return false;
  return (s_screen == ScreenId::Wifi) && wifi_screen_in_text_input();
}

void navigate_to(ScreenId scr) {
  if (s_screen == ScreenId::Wifi && scr != ScreenId::Wifi) {
    wifi_screen_reset_buffers();
  }
  s_prev_screen = s_screen;
  s_screen = scr;
  if (scr == ScreenId::Wifi) {
    wifi_screen_enter();
  } else if (scr == ScreenId::SdCard) {
    sd_screen_enter();
  } else if (scr == ScreenId::Ambient) {
    ambient_screen_enter();
  } else if (scr == ScreenId::Recorder) {
    recorder_screen_enter();
  } else if (scr == ScreenId::Battery) {
    battery_screen_enter();
  } else if (scr == ScreenId::Radio) {
    radio_screen_enter();
  } else if (scr == ScreenId::Synth) {
    synth_screen_enter();
  }
  s_dirty_full = true;
  s_dirty_status = true;
}

void go_back() {
  if (s_in_help) {
    s_in_help = false;
    s_dirty_full = true;
    return;
  }
  switch (s_screen) {
    case ScreenId::Home:
      break;
    case ScreenId::Radio:
    case ScreenId::Ambient:
    case ScreenId::Recorder:
    case ScreenId::Synth:
    case ScreenId::Settings:
      navigate_to(ScreenId::Home);
      break;
    case ScreenId::KbdDiag:
    case ScreenId::Wifi:
    case ScreenId::SdCard:
    case ScreenId::Battery:
    case ScreenId::About:
      navigate_to(ScreenId::Settings);
      break;
    case ScreenId::Help:
      s_in_help = false;
      s_screen = s_prev_screen;
      s_dirty_full = true;
      break;
  }
}

static void draw_wifi_icon(M5Canvas& c, int x, int y, net::WifiStatus st, int8_t rssi) {
  // 3-bar geometric Wi-Fi indicator (11x10 px)
  const int bars_h[3] = {3, 6, 9};
  const int bar_w = 2;
  const int gap = 2;

  if (st == net::WifiStatus::Off) {
    for (int i = 0; i < 3; ++i) {
      int bx = x + i * (bar_w + gap);
      int by = y + (9 - bars_h[i]);
      c.fillRect(bx, by, bar_w, bars_h[i], theme::DIVIDER);
    }
    c.drawLine(x, y + 8, x + 10, y, theme::TEXT_MUTED);
    return;
  }

  if (st == net::WifiStatus::Disconnected) {
    for (int i = 0; i < 3; ++i) {
      int bx = x + i * (bar_w + gap);
      int by = y + (9 - bars_h[i]);
      c.drawRect(bx, by, bar_w, bars_h[i], theme::TEXT_MUTED);
    }
    return;
  }

  if (st == net::WifiStatus::Connecting) {
    int phase = static_cast<int>((esp_timer_get_time() / 350000) % 3);
    for (int i = 0; i < 3; ++i) {
      int bx = x + i * (bar_w + gap);
      int by = y + (9 - bars_h[i]);
      if (i <= phase) {
        c.fillRect(bx, by, bar_w, bars_h[i], theme::ACCENT);
      } else {
        c.drawRect(bx, by, bar_w, bars_h[i], theme::ACCENT);
      }
    }
    return;
  }

  // ConnectedIp: fill bars proportional to RSSI
  int level = 1;
  if (rssi >= -62) level = 3;
  else if (rssi >= -76) level = 2;
  for (int i = 0; i < 3; ++i) {
    int bx = x + i * (bar_w + gap);
    int by = y + (9 - bars_h[i]);
    uint16_t col = (i < level) ? theme::ACCENT : theme::DIVIDER;
    c.fillRect(bx, by, bar_w, bars_h[i], col);
  }
}

static void draw_battery_icon(M5Canvas& c, int x, int y, const board::BatteryInfo& bat) {
  // 16x9 outline + 2x5 terminal nub on right. Cardputer-ADV lacks a PMIC charge-pin
  // signal when powered over USB, so also reflect active USB power via is_effective_charging().
  const bool charging = board::is_effective_charging(bat);
  uint16_t col = !bat.valid ? theme::TEXT_MUTED
                            : (charging ? theme::CHG_GREEN
                                        : ((bat.level_pct <= 15) ? theme::REC_RED : theme::TEXT_PRIMARY));
  c.drawRect(x, y, 15, 9, col);
  c.fillRect(x + 15, y + 2, 2, 5, col);

  if (bat.valid) {
    int inner_w = (bat.level_pct * 11 + 50) / 100;
    inner_w = std::clamp(inner_w, 1, 11);
    c.fillRect(x + 2, y + 2, inner_w, 5, col);
  } else {
    // Dotted midline indicating unknown battery reading
    c.drawPixel(x + 4, y + 4, theme::REC_RED);
    c.drawPixel(x + 7, y + 4, theme::REC_RED);
    c.drawPixel(x + 10, y + 4, theme::REC_RED);
  }

  if (charging) {
    c.drawLine(x + 8, y + 1, x + 5, y + 4, theme::TEXT_PRIMARY);
    c.drawFastHLine(x + 5, y + 4, 5, theme::TEXT_PRIMARY);
    c.drawLine(x + 9, y + 4, x + 6, y + 7, theme::TEXT_PRIMARY);
  }
}

void draw_status_bar(const char* title, const char* right_badge) {
  s_last_status_title = title;
  if (right_badge) {
    snprintf(s_last_status_badge, sizeof(s_last_status_badge), "%s", right_badge);
    s_has_last_status_badge = true;
  } else {
    s_last_status_badge[0] = '\0';
    s_has_last_status_badge = false;
  }
  s_strip.fillRect(0, 0, theme::kScreenW, 21, theme::BG);

  // Title at x=9, y=2 (S12 line_height=16 fits cleanly in y=0..19)
  zhfont::draw(s_strip, theme::kMarginX, 2, title ? title : "",
               zhfont::Size::S12, theme::TEXT_PRIMARY, theme::BG, zhfont::Align::Left, 130);

  // Right icons: Wi-Fi | badge | Battery
  const auto wifi = net::snapshot();
  const auto bat = board::read_battery();

  const int bat_x = 214;
  draw_battery_icon(s_strip, bat_x, 5, bat);

  const char* badge = right_badge;
  uint16_t badge_col = theme::TEXT_MUTED;
  if (!badge) {
    badge = i18n::sd;
    const auto& sdi = sd::info();
    if (sdi.status == sd::MountStatus::Mounted) {
      badge_col = theme::TEXT_PRIMARY;
    } else if (sdi.status == sd::MountStatus::ReadOnlyOrIoError ||
               sdi.status == sd::MountStatus::CommFailed) {
      badge_col = theme::REC_RED;
    }
  } else {
    badge_col = theme::TEXT_MUTED;
  }

  int badge_w = zhfont::draw(s_strip, bat_x - 6, 2, badge,
                             zhfont::Size::S12, badge_col, theme::BG, zhfont::Align::Right, 52);

  int wifi_x = bat_x - 6 - badge_w - 16;
  draw_wifi_icon(s_strip, wifi_x, 5, wifi.status, wifi.rssi);

  // Divider line at y=20
  s_strip.drawFastHLine(0, theme::kDividerY, theme::kScreenW, theme::DIVIDER);
  push_strip(0, 21);
}

void draw_bottom_bar(const char* left_text,
                     const char* right_text,
                     uint16_t left_color,
                     uint16_t right_color) {
  const int64_t t_now = esp_timer_get_time() / 1000;
  s_strip.fillRect(0, 0, theme::kScreenW, theme::kBottomH, theme::BG);

  if (state::has_active_toast(t_now)) {
    s_had_toast = true;
    const auto& st = state::get();
    uint16_t col = st.toast_is_warning ? theme::REC_RED : theme::ACCENT;
    zhfont::draw(s_strip, theme::kMarginX, 2, st.toast_msg.c_str(),
                 zhfont::Size::S12, col, theme::BG, zhfont::Align::Left, 222);
    push_strip(theme::kBottomY, theme::kBottomH);
    return;
  }

  s_had_toast = false;
  uint16_t lcol = left_color ? left_color : theme::ACCENT;
  uint16_t rcol = right_color ? right_color : theme::TEXT_MUTED;

  if (left_text && left_text[0]) {
    zhfont::draw(s_strip, theme::kMarginX, 2, left_text,
                 zhfont::Size::S12, lcol, theme::BG, zhfont::Align::Left, 130);
  }
  if (right_text && right_text[0]) {
    zhfont::draw(s_strip, theme::kScreenW - theme::kMarginX, 2, right_text,
                 zhfont::Size::S12, rcol, theme::BG, zhfont::Align::Right, 130);
  }
  push_strip(theme::kBottomY, theme::kBottomH);
}

void draw_list_row(int row_idx,
                   bool selected,
                   const char* left_prefix,
                   const char* label,
                   const char* right_val,
                   int label_x,
                   uint16_t right_color) {
  if (row_idx < 0 || row_idx >= theme::kMaxRows) return;
  const uint16_t bg = selected ? theme::SEL_BG : theme::BG;
  s_strip.fillRect(0, 0, theme::kScreenW, theme::kRowH, bg);
  if (selected) {
    s_strip.fillRect(0, 0, 2, theme::kRowH, theme::ACCENT);
  }

  int text_y = 1;
  int main_x = label_x;
  if (left_prefix && left_prefix[0]) {
    uint16_t pcol = selected ? theme::ACCENT : theme::TEXT_MUTED;
    zhfont::draw(s_strip, 12, text_y, left_prefix, zhfont::Size::S12, pcol, bg, zhfont::Align::Left, 28);
    main_x = 38;
  }

  int right_w = 0;
  if (right_val && right_val[0]) {
    uint16_t rcol = right_color ? right_color : (selected ? theme::ACCENT : theme::TEXT_MUTED);
    right_w = zhfont::draw(s_strip, 231, text_y, right_val, zhfont::Size::S12, rcol, bg,
                           zhfont::Align::Right, 108);
  }

  int max_label_w = 231 - main_x - (right_w > 0 ? (right_w + 8) : 0);
  if (max_label_w < 20) max_label_w = 20;
  uint16_t lcol = selected ? theme::TEXT_PRIMARY : theme::TEXT_PRIMARY;
  zhfont::draw(s_strip, main_x, text_y, label ? label : "", zhfont::Size::S12, lcol, bg,
               zhfont::Align::Left, max_label_w);

  push_strip(theme::kContentY + row_idx * theme::kRowH, theme::kRowH);
}

void clear_content_area() {
  M5.Display.fillRect(0, theme::kDividerY + 1, theme::kScreenW,
                      theme::kBottomY - (theme::kDividerY + 1), theme::BG);
}

void on_raw_key_diag(const keys::RawKeyEvent& ev) {
  auto& st = state::get();
  st.diag.has_event = true;
  st.diag.last_ev = ev;
  if (s_screen == ScreenId::KbdDiag && !s_in_help) {
    st.diag.imu = board::read_imu();
    st.diag.bat = board::read_battery();
    s_dirty_full = true;
  }
}

static void handle_help(const input::RoutedEvent& ev) {
  const int total_pages = help_page_count(s_help_from_input);
  if (ev.action == input::Action::ToggleHelp || ev.action == input::Action::Back) {
    s_in_help = false;
    s_dirty_full = true;
    return;
  }
  if (ev.action == input::Action::NavUp) {
    if (s_help_row > 0) {
      --s_help_row;
    } else if (s_help_page > 0) {
      --s_help_page;
      s_help_row = 4;
    } else {
      s_help_page = total_pages - 1;
      s_help_row = 4;
    }
    s_dirty_full = true;
  } else if (ev.action == input::Action::NavDown) {
    if (s_help_row < 4) {
      ++s_help_row;
    } else {
      s_help_page = (s_help_page + 1) % total_pages;
      s_help_row = 0;
    }
    s_dirty_full = true;
  } else if (ev.action == input::Action::NavLeft) {
    s_help_page = (s_help_page - 1 + total_pages) % total_pages;
    s_help_row = 0;
    s_dirty_full = true;
  } else if (ev.action == input::Action::NavRight) {
    s_help_page = (s_help_page + 1) % total_pages;
    s_help_row = 0;
    s_dirty_full = true;
  }
}

void dispatch(const input::RoutedEvent& ev) {
  if (ev.action == input::Action::None) return;

  if (ev.action == input::Action::VolDown) {
    state::adjust_volume(-5);
    s_dirty_full = true;
    return;
  }
  if (ev.action == input::Action::VolUp) {
    state::adjust_volume(5);
    s_dirty_full = true;
    return;
  }

  if (ev.action == input::Action::WakeOnly) {
    s_dirty_full = true;
    return;
  }

  if (ev.action == input::Action::ToggleHelp) {
    if (s_in_help) {
      s_in_help = false;
    } else {
      s_help_from_input = (s_screen == ScreenId::Wifi) && wifi_screen_in_text_input();
      s_help_page = 0;
      s_help_row = 0;
      s_in_help = true;
    }
    s_dirty_full = true;
    return;
  }

  if (s_in_help) {
    handle_help(ev);
    return;
  }

  if (ev.action == input::Action::PlayPause) {
    if (s_screen == ScreenId::Ambient) {
      ambient_toggle_or_start_selected();
    } else if (s_screen == ScreenId::Radio) {
      radio_toggle_or_start_selected();
    } else if (s_screen == ScreenId::Recorder) {
      recorder_toggle_or_start_selected();
    } else if (s_screen == ScreenId::Synth) {
      synth_toggle_or_start_selected();
    } else if (audio::AudioEngine::is_recording() || audio::AudioEngine::is_playing_or_paused()) {
      audio::AudioEngine::toggle_pause();
    } else {
      auto& st = state::get();
      st.playback_placeholder = !st.playback_placeholder;
    }
    mark_dirty(true);
    return;
  }

  switch (s_screen) {
    case ScreenId::Home:
      handle_home(ev);
      break;
    case ScreenId::Ambient:
      handle_ambient(ev);
      break;
    case ScreenId::Recorder:
      handle_recorder(ev);
      break;
    case ScreenId::Radio:
      handle_radio(ev);
      break;
    case ScreenId::Synth:
      handle_synth(ev);
      break;
    case ScreenId::Settings:
      handle_settings(ev);
      break;
    case ScreenId::KbdDiag:
      handle_kbd_diag(ev);
      break;
    case ScreenId::Wifi:
      handle_wifi(ev);
      break;
    case ScreenId::SdCard:
      handle_sd(ev);
      break;
    case ScreenId::Battery:
      handle_battery(ev);
      break;
    case ScreenId::About:
      handle_about(ev);
      break;
    case ScreenId::Help:
      break;
  }
}

void render_if_needed() {
  const int64_t t_now = esp_timer_get_time() / 1000;
  const bool toast_now = state::has_active_toast(t_now);
  if (s_had_toast && !toast_now) {
    mark_dirty(true);
  }

  if (!state::get().screen_on) return;

  // Atomically consume dirty flags BEFORE rendering so concurrent mark_dirty()
  // calls from audio_task during SPI LCD draw are NEVER lost (AUDIT-P0-01).
  const bool do_full = s_dirty_full.exchange(false, std::memory_order_acq_rel);
  const bool do_status = s_dirty_status.exchange(false, std::memory_order_acq_rel);
  if (!do_full && !do_status) return;

  if (s_in_help) {
    if (do_full) {
      render_help(s_help_page, s_help_row, s_help_from_input);
    } else if (do_status) {
      const int total_pages = help_page_count(s_help_from_input);
      const int pg = std::clamp(s_help_page, 0, total_pages - 1);
      char badge[16];
      snprintf(badge, sizeof(badge), "%d/%d", pg + 1, total_pages);
      draw_status_bar(i18n::help, badge);
    }
    return;
  }

  if (do_full) {
    switch (s_screen) {
      case ScreenId::Home:
        render_home();
        break;
      case ScreenId::Ambient:
        render_ambient();
        break;
      case ScreenId::Recorder:
        render_recorder();
        break;
      case ScreenId::Radio:
        render_radio();
        break;
      case ScreenId::Synth:
        render_synth();
        break;
      case ScreenId::Settings:
        render_settings();
        break;
      case ScreenId::KbdDiag:
        render_kbd_diag();
        break;
      case ScreenId::Wifi:
        render_wifi();
        break;
      case ScreenId::SdCard:
        render_sd();
        break;
      case ScreenId::Battery:
        render_battery();
        break;
      case ScreenId::About:
        render_about();
        break;
      case ScreenId::Help:
        break;
    }
    return;
  }

  if (do_status) {
    const char* title = s_last_status_title ? s_last_status_title : i18n::home;
    const char* badge = s_has_last_status_badge ? s_last_status_badge : nullptr;
    draw_status_bar(title, badge);
  }
}

void format_debug_status(char* buf, size_t sz) {
  if (!buf || sz == 0) return;
  int sub = 0;
  int arg = 0;
  switch (s_screen) {
    case ScreenId::Home:
      arg = home_debug_sel();
      break;
    case ScreenId::Radio:
      sub = radio_debug_subview();
      arg = radio_debug_cursor();
      break;
    case ScreenId::Ambient:
      sub = ambient_debug_subview();
      arg = ambient_debug_preview_id();
      break;
    case ScreenId::Recorder:
      sub = recorder_debug_subview();
      break;
    case ScreenId::Synth:
      sub = synth_debug_focus_row();
      arg = synth_debug_preset_idx();
      break;
    case ScreenId::Settings:
      arg = settings_debug_sel();
      break;
    case ScreenId::Wifi:
      sub = wifi_debug_subview();
      arg = wifi_debug_edit_len();
      break;
    case ScreenId::SdCard:
      sub = sd_debug_subview();
      break;
    default:
      break;
  }
  const auto& st = state::get();
  const int64_t t_now = esp_timer_get_time() / 1000;
  const bool toast_active = !st.toast_msg.empty() && t_now < st.toast_expire_ms;
  snprintf(buf, sz,
           "screen=%d sub=%d arg=%d in_help=%d help_page=%d help_row=%d in_text=%d screen_on=%d vol=%u sleep=%u motion=%d toast=%d",
           static_cast<int>(s_screen), sub, arg, s_in_help ? 1 : 0,
           s_help_page, s_help_row, is_in_text_input() ? 1 : 0,
           st.screen_on ? 1 : 0, static_cast<unsigned>(st.volume_pct),
           static_cast<unsigned>(st.sleep_minutes), st.motion_wake ? 1 : 0,
           toast_active ? 1 : 0);
}

}  // namespace ui
