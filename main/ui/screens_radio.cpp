#include "ui/ui_manager.h"

#include <M5Unified.h>
#include <algorithm>
#include <cstdio>

#include "audio/audio_engine.h"
#include "net/wifi_manager.h"
#include "power/power_manager.h"
#include "radio/station_store.h"
#include "state/app_state.h"
#include "storage/sd_manager.h"
#include "ui/font/zh_font.h"
#include "ui/i18n_zh.h"
#include "ui/theme.h"

namespace ui {

namespace {

enum class RadioView : uint8_t {
  Tuner = 0,
  List,
};

RadioView s_view = RadioView::Tuner;
int s_cursor_idx = 0;  // Index into radio::store().stations()

void clamp_cursor() {
  const auto& list = radio::store().stations();
  if (list.empty()) {
    s_cursor_idx = 0;
    return;
  }
  s_cursor_idx = std::clamp(s_cursor_idx, 0, static_cast<int>(list.size()) - 1);
}

int find_first_enabled_idx() {
  const auto& list = radio::store().stations();
  for (size_t i = 0; i < list.size(); ++i) {
    if (list[i].enabled) return static_cast<int>(i);
  }
  return 0;
}

int find_idx_by_id(int id) {
  const auto& list = radio::store().stations();
  for (size_t i = 0; i < list.size(); ++i) {
    if (list[i].id == id) return static_cast<int>(i);
  }
  return -1;
}

void start_station_at_cursor() {
  clamp_cursor();
  const auto& list = radio::store().stations();
  if (list.empty()) {
    state::set_toast(i18n::empty_list, 1400, true);
    return;
  }
  const auto& s = list[static_cast<size_t>(s_cursor_idx)];
  if (!s.enabled || !s.url[0]) {
    state::set_toast(i18n::not_configured, 1500, true);
    return;
  }
  if (!(net::snapshot().status == net::WifiStatus::ConnectedIp)) {
    state::set_toast(i18n::radio_no_wifi, 1600, true);
    return;
  }
  if (audio::AudioEngine::start_radio(s.id)) {
    if (power::sleep_remaining_sec() < 0) {
      power::on_playback_started();
    }
  } else {
    state::set_toast(i18n::amb_queue_busy, 1400, true);
  }
}

void render_tuner() {
  const auto& st = state::get();
  const auto ast = audio::AudioEngine::status();
  const auto& list = radio::store().stations();
  clamp_cursor();

  draw_status_bar(i18n::radio, i18n::net_badge);
  clear_content_area();

  auto& d = M5.Display;
  if (list.empty()) {
    zhfont::draw(d, 120, 56, i18n::empty_list, zhfont::Size::S16, theme::TEXT_MUTED, theme::BG,
                 zhfont::Align::Center);
    draw_bottom_bar(i18n::empty_list, "", theme::TEXT_MUTED, theme::TEXT_MUTED);
    return;
  }

  // Decide which station to show: cursor station when browsing, authoritative active when playing same
  const auto& s = list[static_cast<size_t>(s_cursor_idx)];
  const bool is_radio_src = (ast.source_kind == audio::SourceKind::Radio);
  const bool is_this_active = is_radio_src && (ast.active_radio_id == s.id) &&
                              (ast.state == audio::AudioState::Playing || ast.state == audio::AudioState::Paused);
  const bool is_this_req = is_radio_src && (ast.requested_radio_id == s.id);

  // Top line: "08 / 日本 ★" + right bitrate or state
  char line1[64];
  snprintf(line1, sizeof(line1), "%02d / %s%s", s.id, s.region[0] ? s.region : i18n::world,
           s.is_favorite ? " ★" : "");
  zhfont::draw(d, 10, 24, line1, zhfont::Size::S12, theme::ACCENT, theme::BG, zhfont::Align::Left, 138);

  if (is_this_active && ast.radio_bitrate_kbps > 0) {
    char br[24];
    snprintf(br, sizeof(br), "%uk %u%%", static_cast<unsigned>(ast.radio_bitrate_kbps),
             static_cast<unsigned>(ast.radio_buf_pct));
    zhfont::draw(d, 231, 24, br, zhfont::Size::S12, theme::TEXT_MUTED, theme::BG, zhfont::Align::Right, 86);
  } else if (is_this_req && ast.radio_reconnect_count > 0) {
    char rc[24];
    snprintf(rc, sizeof(rc), "%s%u", i18n::reconnecting, static_cast<unsigned>(ast.radio_reconnect_count));
    zhfont::draw(d, 231, 24, rc, zhfont::Size::S12, theme::ACCENT, theme::BG, zhfont::Align::Right, 92);
  } else {
    zhfont::draw(d, 231, 24, i18n::radio_list_hint, zhfont::Size::S12, theme::TEXT_MUTED, theme::BG,
                 zhfont::Align::Right, 92);
  }

  // Large FM frequency + station name
  char fbuf[16];
  snprintf(fbuf, sizeof(fbuf), "%.1f", static_cast<double>(s.freq_mhz));
  d.setFont(&fonts::FreeSansBold18pt7b);
  d.setTextSize(1.0f);
  d.setTextDatum(lgfx::top_left);
  d.setTextColor(s.enabled ? theme::TEXT_PRIMARY : theme::TEXT_MUTED, theme::BG);
  d.drawString(fbuf, 10, 42);
  int fw = d.textWidth(fbuf);

  zhfont::draw(d, 10 + fw + 4, 57, i18n::tune, zhfont::Size::S12, theme::TEXT_MUTED, theme::BG);
  zhfont::draw(d, 231, 52, s.name, zhfont::Size::S16,
               is_this_active ? theme::ACCENT : (s.enabled ? theme::TEXT_PRIMARY : theme::TEXT_MUTED),
               theme::BG, zhfont::Align::Right, 114);

  // Tuning ruler y=78..94
  const float f_min = (s.freq_mhz < 88.0f) ? 76.0f : 88.0f;
  const float f_max = (s.freq_mhz < 88.0f) ? 95.0f : 108.0f;
  const int rx0 = 10, rx1 = 230;
  for (int i = 0; i <= 20; ++i) {
    int x = rx0 + (rx1 - rx0) * i / 20;
    int h = (i % 5 == 0) ? 10 : 5;
    int y0 = (i % 5 == 0) ? 79 : 82;
    d.drawFastVLine(x, y0, h, theme::TEXT_MUTED);
  }
  float ratio = std::clamp((s.freq_mhz - f_min) / (f_max - f_min), 0.0f, 1.0f);
  int nx = rx0 + static_cast<int>(ratio * (rx1 - rx0));
  d.fillRect(nx - 1, 76, 2, 16, theme::ACCENT);

  // Sub-line: ICY StreamTitle if playing & available, else frequency markers
  if (is_this_active && ast.radio_stream_title[0]) {
    zhfont::draw(d, 10, 96, ast.radio_stream_title, zhfont::Size::S12, theme::TEXT_MUTED, theme::BG,
                 zhfont::Align::Left, 220);
  } else {
    char b_min[8], b_mid[8], b_max[8];
    snprintf(b_min, sizeof(b_min), "%d", static_cast<int>(f_min));
    snprintf(b_mid, sizeof(b_mid), "%d", static_cast<int>((f_min + f_max) / 2.0f));
    snprintf(b_max, sizeof(b_max), "%d", static_cast<int>(f_max));
    zhfont::draw(d, rx0, 96, b_min, zhfont::Size::S12, theme::TEXT_MUTED, theme::BG, zhfont::Align::Left);
    zhfont::draw(d, 120, 96, b_mid, zhfont::Size::S12, theme::TEXT_MUTED, theme::BG, zhfont::Align::Center);
    zhfont::draw(d, rx1, 96, b_max, zhfont::Size::S12, theme::TEXT_MUTED, theme::BG, zhfont::Align::Right);
  }

  // Bottom bar: authoritative audio status on left, volume/sleep on right
  const char* left_status = i18n::radio_tune_hint;
  uint16_t left_col = theme::TEXT_MUTED;
  if (!s.enabled) {
    left_status = i18n::not_configured;
    left_col = theme::TEXT_MUTED;
  } else if (is_this_req && ast.state == audio::AudioState::Connecting) {
    left_status = (ast.radio_reconnect_count > 0) ? i18n::reconnecting : i18n::connecting;
    left_col = theme::ACCENT;
  } else if (is_this_req && ast.state == audio::AudioState::Buffering) {
    left_status = i18n::buffering;
    left_col = theme::ACCENT;
  } else if (is_this_active && ast.state == audio::AudioState::Playing) {
    left_status = i18n::playing;
    left_col = theme::ACCENT;
  } else if (is_this_active && ast.state == audio::AudioState::Paused) {
    left_status = i18n::paused;
    left_col = theme::TEXT_PRIMARY;
  } else if (is_this_req && ast.state == audio::AudioState::Error && ast.error_i18n_key) {
    left_status = ast.error_i18n_key;
    left_col = theme::REC_RED;
  }

  const int32_t rem_sec = power::sleep_remaining_sec();
  char right_info[48];
  if (rem_sec >= 0) {
    snprintf(right_info, sizeof(right_info), "%s%u%% · %s%02d:%02d",
             i18n::volume, static_cast<unsigned>(st.volume_pct),
             i18n::remaining,
             static_cast<int>(rem_sec / 60), static_cast<int>(rem_sec % 60));
  } else if (st.sleep_minutes > 0) {
    snprintf(right_info, sizeof(right_info), "%s%u%% · %u%s",
             i18n::volume, static_cast<unsigned>(st.volume_pct),
             static_cast<unsigned>(st.sleep_minutes), i18n::unit_min);
  } else {
    snprintf(right_info, sizeof(right_info), "%s%u%% · %s",
             i18n::volume, static_cast<unsigned>(st.volume_pct), i18n::unlimited);
  }
  draw_bottom_bar(left_status, right_info, left_col, theme::TEXT_MUTED);
}

void render_list() {
  const auto ast = audio::AudioEngine::status();
  const auto& list = radio::store().stations();
  clamp_cursor();

  char badge[24];
  snprintf(badge, sizeof(badge), "%d/%d", s_cursor_idx + 1, static_cast<int>(list.size()));
  draw_status_bar(i18n::radio, badge);
  clear_content_area();

  const int total = static_cast<int>(list.size());
  int top = 0;
  if (total > theme::kMaxRows) {
    top = std::clamp(s_cursor_idx - 2, 0, total - theme::kMaxRows);
  }

  for (int row = 0; row < theme::kMaxRows; ++row) {
    const int idx = top + row;
    if (idx >= total) {
      draw_list_row(row, false, nullptr, "", "", 10);
      continue;
    }
    const auto& s = list[static_cast<size_t>(idx)];
    char num[8];
    snprintf(num, sizeof(num), "%02d", s.id);

    const bool playing = (ast.source_kind == audio::SourceKind::Radio &&
                          ast.active_radio_id == s.id &&
                          ast.state == audio::AudioState::Playing);
    const bool paused = (ast.source_kind == audio::SourceKind::Radio &&
                         ast.active_radio_id == s.id &&
                         ast.state == audio::AudioState::Paused);
    const char* right = s.enabled ? s.region : i18n::not_configured;
    uint16_t rcol = s.enabled ? theme::TEXT_MUTED : theme::DIVIDER;
    if (playing) {
      right = i18n::playing;
      rcol = theme::ACCENT;
    } else if (paused) {
      right = i18n::paused;
      rcol = theme::TEXT_PRIMARY;
    }
    draw_list_row(row, idx == s_cursor_idx, num, s.name, right, 10, rcol);
  }

  draw_bottom_bar(i18n::radio_tune_hint, i18n::back, theme::ACCENT, theme::TEXT_MUTED);
}

}  // namespace

void radio_screen_enter() {
  if (radio::store().stations().empty()) {
    radio::reload_from_sd();
  }
  const auto ast = audio::AudioEngine::status();
  const int target_id = (ast.active_radio_id > 0) ? ast.active_radio_id : ast.requested_radio_id;
  if (ast.source_kind == audio::SourceKind::Radio && target_id > 0) {
    const int idx = find_idx_by_id(target_id);
    if (idx >= 0) s_cursor_idx = idx;
  } else {
    clamp_cursor();
    if (!radio::store().stations().empty() &&
        !radio::store().stations()[static_cast<size_t>(s_cursor_idx)].enabled) {
      s_cursor_idx = find_first_enabled_idx();
    }
  }
  s_view = RadioView::Tuner;
}

void radio_toggle_or_start_selected() {
  clamp_cursor();
  const auto& list = radio::store().stations();
  if (list.empty()) return;
  s_view = RadioView::Tuner;
  const auto& s = list[static_cast<size_t>(s_cursor_idx)];
  const auto ast = audio::AudioEngine::status();
  const int cur_id = (ast.active_radio_id > 0) ? ast.active_radio_id : ast.requested_radio_id;

  if (ast.source_kind == audio::SourceKind::Radio && cur_id == s.id &&
      (ast.state == audio::AudioState::Playing || ast.state == audio::AudioState::Paused ||
       ast.state == audio::AudioState::Connecting || ast.state == audio::AudioState::Buffering)) {
    audio::AudioEngine::toggle_pause();
  } else {
    start_station_at_cursor();
  }
}

void render_radio() {
  if (s_view == RadioView::List) {
    render_list();
  } else {
    render_tuner();
  }
}

void handle_radio(const input::RoutedEvent& ev) {
  const auto& list = radio::store().stations();
  const int total = static_cast<int>(list.size());

  if (ev.action == input::Action::Back) {
    if (s_view == RadioView::List) {
      s_view = RadioView::Tuner;
      mark_dirty(true);
    } else {
      go_back();
    }
    return;
  }

  if (total == 0) return;

  if (ev.action == input::Action::Digit) {
    const int slot = (ev.digit == 0) ? 10 : ev.digit;
    const auto* st = radio::store().find_by_slot(slot);
    if (st) {
      const int idx = find_idx_by_id(st->id);
      if (idx >= 0) {
        s_cursor_idx = idx;
        s_view = RadioView::Tuner;
        start_station_at_cursor();
        mark_dirty(true);
        return;
      }
    }
    state::set_toast(i18n::not_configured, 1300, true);
    mark_dirty(true);
    return;
  }

  if (s_view == RadioView::List) {
    if (ev.action == input::Action::NavUp) {
      s_cursor_idx = (s_cursor_idx + total - 1) % total;
      mark_dirty(true);
    } else if (ev.action == input::Action::NavDown) {
      s_cursor_idx = (s_cursor_idx + 1) % total;
      mark_dirty(true);
    } else if (ev.action == input::Action::Confirm) {
      s_view = RadioView::Tuner;
      start_station_at_cursor();
      mark_dirty(true);
    }
    return;
  }

  // Tuner view
  if (ev.action == input::Action::NavLeft || ev.action == input::Action::NavRight) {
    const auto ast = audio::AudioEngine::status();
    const bool was_active = (ast.source_kind == audio::SourceKind::Radio) &&
                            (ast.state == audio::AudioState::Playing ||
                             ast.state == audio::AudioState::Connecting ||
                             ast.state == audio::AudioState::Buffering);
    const int step = (ev.action == input::Action::NavLeft) ? (total - 1) : 1;
    s_cursor_idx = (s_cursor_idx + step) % total;
    if (was_active) {
      const auto& next_s = list[static_cast<size_t>(s_cursor_idx)];
      if (!next_s.enabled || !next_s.url[0]) {
        audio::AudioEngine::stop();
        power::on_playback_stopped();
        state::set_toast(i18n::not_configured, 1500, true);
      } else {
        start_station_at_cursor();
      }
    }
    mark_dirty(true);
  } else if (ev.action == input::Action::NavDown) {
    s_view = RadioView::List;
    mark_dirty(true);
  } else if (ev.action == input::Action::NavUp) {
    // Toggle favorite for current station
    const auto& s = list[static_cast<size_t>(s_cursor_idx)];
    const bool was_fav = s.is_favorite;
    const char* fav_path = sd::is_mounted() ? "/sd/pocketradio/radio/favorites.json" : nullptr;
    radio::store().toggle_favorite(s.id, fav_path);
    state::set_toast(was_fav ? i18n::radio_fav_removed : i18n::radio_fav_added, 1200, false);
    mark_dirty(true);
  } else if (ev.action == input::Action::Confirm) {
    radio_toggle_or_start_selected();
    mark_dirty(true);
  }
}

int radio_debug_subview() {
  return static_cast<int>(s_view);
}

int radio_debug_cursor() {
  return s_cursor_idx;
}

}  // namespace ui
