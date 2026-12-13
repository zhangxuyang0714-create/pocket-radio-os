#include "ui/ui_manager.h"

#include <M5Unified.h>
#include <algorithm>
#include <cstdio>
#include "board/board.h"
#include "esp_timer.h"
#include "state/app_state.h"
#include "ui/font/zh_font.h"
#include "ui/i18n_zh.h"
#include "ui/theme.h"

namespace ui {

static int64_t s_last_bat_refresh_ms = 0;

static void draw_large_battery_graphic(M5Canvas& c, int x, int y, const board::BatteryInfo& bat) {
  // 44x20 outer body + 4x10 terminal nub on right (fits cleanly inside 24px strip)
  const bool charging = board::is_effective_charging(bat);
  uint16_t col = theme::TEXT_PRIMARY;
  if (!bat.valid) {
    col = theme::TEXT_MUTED;
  } else if (charging) {
    col = theme::CHG_GREEN;
  } else if (bat.level_pct <= 15) {
    col = theme::REC_RED;
  } else {
    col = theme::ACCENT;
  }

  c.drawRect(x, y, 44, 20, col);
  c.drawRect(x + 1, y + 1, 42, 18, col);
  c.fillRect(x + 44, y + 5, 4, 10, col);

  if (bat.valid) {
    int fill_w = (bat.level_pct * 36 + 50) / 100;
    fill_w = std::clamp(fill_w, 0, 36);
    if (fill_w > 0) {
      c.fillRect(x + 4, y + 4, fill_w, 12, col);
    }
    if (charging) {
      // Crisp lightning bolt indicator when charging / externally powered
      c.drawLine(x + 23, y + 3, x + 17, y + 10, theme::BG);
      c.drawFastHLine(x + 17, y + 10, 10, theme::BG);
      c.drawLine(x + 26, y + 10, x + 20, y + 17, theme::BG);
    }
  } else {
    zhfont::draw(c, x + 22, y + 2, "?", zhfont::Size::S12, theme::REC_RED, theme::BG,
                 zhfont::Align::Center, 34);
  }
}

static void render_battery_dynamic_bands() {
  const auto bat = board::read_battery();
  auto& c = strip();

  // Band 1 (y=26..50, h=24): large battery graphic + big percentage (S20) + voltage (mV)
  c.fillRect(0, 0, theme::kScreenW, 24, theme::BG);
  draw_large_battery_graphic(c, 10, 2, bat);

  const bool charging = board::is_effective_charging(bat);
  char pct_buf[24];
  uint16_t pct_col = theme::TEXT_PRIMARY;
  if (bat.valid) {
    snprintf(pct_buf, sizeof(pct_buf), "%ld%%", static_cast<long>(bat.level_pct));
    if (charging) {
      pct_col = theme::CHG_GREEN;
    } else if (bat.level_pct <= 15) {
      pct_col = theme::REC_RED;
    }
  } else {
    snprintf(pct_buf, sizeof(pct_buf), "%s", i18n::bat_unknown);
    pct_col = theme::REC_RED;
  }
  zhfont::draw(c, 68, 0, pct_buf, zhfont::Size::S20, pct_col, theme::BG,
               zhfont::Align::Left, 84);

  char mv_buf[24];
  if (bat.valid) {
    snprintf(mv_buf, sizeof(mv_buf), "%ld mV", static_cast<long>(bat.voltage_mv));
  } else {
    snprintf(mv_buf, sizeof(mv_buf), "%s", i18n::bat_unknown);
  }
  zhfont::draw(c, 231, 4, mv_buf, zhfont::Size::S12,
               bat.valid ? theme::ACCENT : theme::REC_RED, theme::BG,
               zhfont::Align::Right, 76);
  push_strip(26, 24);

  // Band 2 (y=56..72, h=16): Charging state
  const char* chg_txt = i18n::bat_hw_unsupported;
  uint16_t chg_col = theme::TEXT_MUTED;
  if (charging) {
    chg_txt = i18n::charging;
    chg_col = theme::CHG_GREEN;
  } else if (bat.charge_state == board::ChargeState::Discharging) {
    chg_txt = i18n::bat_discharging;
    chg_col = theme::TEXT_PRIMARY;
  }
  c.fillRect(0, 0, theme::kScreenW, 16, theme::BG);
  zhfont::draw(c, 10, 0, i18n::bat_charge_state, zhfont::Size::S12, theme::TEXT_MUTED, theme::BG,
               zhfont::Align::Left, 80);
  zhfont::draw(c, 231, 0, chg_txt, zhfont::Size::S12, chg_col, theme::BG,
               zhfont::Align::Right, 140);
  push_strip(56, 16);

  // Band 3 (y=74..90, h=16): USB connection state (displayed separately)
  const char* usb_txt = bat.usb_connected ? i18n::bat_usb_connected : i18n::bat_usb_disconnected;
  const uint16_t usb_col = bat.usb_connected ? theme::ACCENT : theme::TEXT_MUTED;
  c.fillRect(0, 0, theme::kScreenW, 16, theme::BG);
  zhfont::draw(c, 10, 0, i18n::bat_usb_state, zhfont::Size::S12, theme::TEXT_MUTED, theme::BG,
               zhfont::Align::Left, 80);
  zhfont::draw(c, 231, 0, usb_txt, zhfont::Size::S12, usb_col, theme::BG,
               zhfont::Align::Right, 140);
  push_strip(74, 16);

  // Band 4 (y=94..110, h=16): Estimation disclaimer or read-failure notice
  c.fillRect(0, 0, theme::kScreenW, 16, theme::BG);
  zhfont::draw(c, 10, 0,
               bat.valid ? i18n::bat_est_note : i18n::bat_read_fail,
               zhfont::Size::S12,
               bat.valid ? theme::TEXT_MUTED : theme::REC_RED, theme::BG,
               zhfont::Align::Left, 222);
  push_strip(94, 16);
}

void battery_screen_enter() {
  s_last_bat_refresh_ms = esp_timer_get_time() / 1000;
}

void render_battery() {
  draw_status_bar(i18n::battery_power);
  clear_content_area();
  render_battery_dynamic_bands();
  draw_bottom_bar(i18n::bat_refresh_hint, i18n::back, theme::TEXT_MUTED, theme::TEXT_PRIMARY);
  s_last_bat_refresh_ms = esp_timer_get_time() / 1000;
}

void battery_refresh_live_region(int64_t now_ms) {
  if (!board::should_refresh_battery_screen(state::get().screen_on,
                                            is_in_help(),
                                            current_screen() == ScreenId::Battery,
                                            now_ms,
                                            s_last_bat_refresh_ms,
                                            1500)) {
    return;
  }
  s_last_bat_refresh_ms = now_ms;
  render_battery_dynamic_bands();
}

void handle_battery(const input::RoutedEvent& ev) {
  if (ev.action == input::Action::Back) {
    go_back();
  }
}

}  // namespace ui
