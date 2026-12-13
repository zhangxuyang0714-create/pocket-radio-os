#include "ui/ui_manager.h"

#include <M5Unified.h>
#include <algorithm>
#include <cstdio>

#include "audio/audio_engine.h"
#include "power/power_manager.h"
#include "state/app_state.h"
#include "storage/sd_manager.h"
#include "synth/preset_store.h"
#include "ui/font/zh_font.h"
#include "ui/i18n_zh.h"
#include "ui/theme.h"

namespace ui {

namespace {

// Focus rows: 0 = Preset selector, 1..3 = Track 0..2 gain sliders, 4 = Save as new preset
static constexpr int kRowPreset = 0;
static constexpr int kRowTrack0 = 1;
static constexpr int kRowTrack2 = 3;
static constexpr int kRowSave = 4;
static constexpr int kTotalRows = 5;

int s_preset_idx = 0;
int s_focus_row = kRowTrack0;
uint8_t s_edit_gains[synth::kMaxTracks] = {65, 25, 20};

void sync_gains_from_preset() {
  const auto& list = synth::store().presets();
  if (list.empty()) return;
  s_preset_idx = std::clamp(s_preset_idx, 0, static_cast<int>(list.size()) - 1);
  const auto& p = list[static_cast<size_t>(s_preset_idx)];
  for (int i = 0; i < synth::kMaxTracks; ++i) {
    s_edit_gains[i] = p.layers[i].gain_pct;
  }
}

void start_current_preset() {
  const auto& list = synth::store().presets();
  if (list.empty()) return;
  s_preset_idx = std::clamp(s_preset_idx, 0, static_cast<int>(list.size()) - 1);
  const auto& p = list[static_cast<size_t>(s_preset_idx)];
  if (audio::AudioEngine::start_synth(p.id)) {
    for (int i = 0; i < synth::kMaxTracks; ++i) {
      audio::AudioEngine::set_synth_track_gain(i, s_edit_gains[i]);
    }
    power::on_playback_started();
  } else {
    state::set_toast(i18n::amb_queue_busy, 1400, true);
  }
}

}  // namespace

void synth_screen_enter() {
  if (synth::store().presets().empty()) {
    synth::reload_from_sd();
  }
  const auto ast = audio::AudioEngine::status();
  const auto& list = synth::store().presets();
  if (ast.source_kind == audio::SourceKind::Synth && ast.active_synth_preset_id > 0) {
    for (size_t i = 0; i < list.size(); ++i) {
      if (list[i].id == ast.active_synth_preset_id) {
        s_preset_idx = static_cast<int>(i);
        break;
      }
    }
    for (int i = 0; i < synth::kMaxTracks; ++i) {
      s_edit_gains[i] = ast.synth_gains[i];
    }
  } else {
    sync_gains_from_preset();
  }
  s_focus_row = kRowTrack0;
}

void synth_toggle_or_start_selected() {
  const auto& list = synth::store().presets();
  if (list.empty()) return;
  const auto& p = list[static_cast<size_t>(s_preset_idx)];
  const auto ast = audio::AudioEngine::status();
  if (ast.source_kind == audio::SourceKind::Synth && ast.active_synth_preset_id == p.id &&
      (ast.state == audio::AudioState::Playing || ast.state == audio::AudioState::Paused)) {
    audio::AudioEngine::toggle_pause();
  } else {
    start_current_preset();
  }
}

void render_synth() {
  const auto ast = audio::AudioEngine::status();
  const auto& list = synth::store().presets();

  draw_status_bar(i18n::synth, i18n::mix);
  clear_content_area();
  auto& d = M5.Display;

  if (list.empty()) {
    zhfont::draw(d, 120, 56, i18n::empty_list, zhfont::Size::S16, theme::TEXT_MUTED, theme::BG,
                 zhfont::Align::Center);
    draw_bottom_bar(i18n::empty_list, "", theme::TEXT_MUTED, theme::TEXT_MUTED);
    return;
  }

  s_preset_idx = std::clamp(s_preset_idx, 0, static_cast<int>(list.size()) - 1);
  const auto& p = list[static_cast<size_t>(s_preset_idx)];

  // Row 0: Preset header (y=24)
  if (s_focus_row == kRowPreset) {
    d.fillRect(0, 22, theme::kScreenW, 18, theme::SEL_BG);
    d.fillRect(0, 22, 2, 18, theme::ACCENT);
  }
  char ptitle[64];
  snprintf(ptitle, sizeof(ptitle), "%s%02d · %s", i18n::preset, p.id, p.name);
  zhfont::draw(d, 10, 24, ptitle, zhfont::Size::S12,
               (s_focus_row == kRowPreset) ? theme::ACCENT : theme::TEXT_PRIMARY,
               (s_focus_row == kRowPreset) ? theme::SEL_BG : theme::BG,
               zhfont::Align::Left, 196);

  char idx_str[28];
  snprintf(idx_str, sizeof(idx_str), "%d/%d", s_preset_idx + 1, static_cast<int>(list.size()));
  zhfont::draw(d, 231, 24, idx_str, zhfont::Size::S12, theme::TEXT_MUTED,
               (s_focus_row == kRowPreset) ? theme::SEL_BG : theme::BG,
               zhfont::Align::Right, 34);

  // Rows 1..3: 3-track live gain sliders (y=44, 62, 80)
  const int ys[synth::kMaxTracks] = {44, 62, 80};
  for (int i = 0; i < synth::kMaxTracks; ++i) {
    const bool sel = (s_focus_row == (kRowTrack0 + i));
    if (sel) {
      d.fillRect(0, ys[i] - 2, theme::kScreenW, 17, theme::SEL_BG);
      d.fillRect(0, ys[i] - 2, 2, 17, theme::ACCENT);
    }
    const uint16_t row_bg = sel ? theme::SEL_BG : theme::BG;
    const char* lbl = p.layers[i].label[0] ? p.layers[i].label : i18n::synth_empty_track;
    zhfont::draw(d, 10, ys[i], lbl, zhfont::Size::S12,
                 sel ? theme::ACCENT : theme::TEXT_PRIMARY, row_bg, zhfont::Align::Left, 64);

    // Gain bar x=78..187 (width 109)
    d.fillRect(78, ys[i] + 4, 109, 6, theme::DIVIDER);
    const int w = (109 * s_edit_gains[i]) / 100;
    if (w > 0) {
      d.fillRect(78, ys[i] + 4, w, 6, sel ? theme::ACCENT : theme::TEXT_MUTED);
    }

    char pbuf[8];
    snprintf(pbuf, sizeof(pbuf), "%u%%", static_cast<unsigned>(s_edit_gains[i]));
    zhfont::draw(d, 231, ys[i], pbuf, zhfont::Size::S12,
                 sel ? theme::TEXT_PRIMARY : theme::TEXT_MUTED, row_bg, zhfont::Align::Right, 40);
  }

  // Row 4: Save custom preset action (y=98)
  const bool save_sel = (s_focus_row == kRowSave);
  if (save_sel) {
    d.fillRect(0, 96, theme::kScreenW, 17, theme::SEL_BG);
    d.fillRect(0, 96, 2, 17, theme::ACCENT);
  }
  zhfont::draw(d, 10, 97, i18n::synth_save_row, zhfont::Size::S12,
               save_sel ? theme::ACCENT : theme::TEXT_MUTED,
               save_sel ? theme::SEL_BG : theme::BG, zhfont::Align::Left, 140);
  zhfont::draw(d, 231, 97, i18n::confirm_ok, zhfont::Size::S12,
               save_sel ? theme::ACCENT : theme::DIVIDER,
               save_sel ? theme::SEL_BG : theme::BG, zhfont::Align::Right, 60);

  // Authoritative playback state in bottom bar
  const bool is_this_active = (ast.source_kind == audio::SourceKind::Synth &&
                               ast.active_synth_preset_id == p.id);
  const char* left_txt = i18n::standby;
  uint16_t left_col = theme::TEXT_MUTED;
  if (is_this_active && ast.state == audio::AudioState::Playing) {
    left_txt = i18n::mixing;
    left_col = theme::ACCENT;
  } else if (is_this_active && ast.state == audio::AudioState::Paused) {
    left_txt = i18n::paused;
    left_col = theme::TEXT_PRIMARY;
  } else if (ast.source_kind == audio::SourceKind::Synth && ast.state == audio::AudioState::Error &&
             ast.error_i18n_key) {
    left_txt = ast.error_i18n_key;
    left_col = theme::REC_RED;
  }

  const auto& st = state::get();
  const int32_t rem_sec = power::sleep_remaining_sec();
  char right_txt[48];
  if (rem_sec >= 0) {
    snprintf(right_txt, sizeof(right_txt), "%s%u%% · %s%02d:%02d",
             i18n::volume, static_cast<unsigned>(st.volume_pct),
             i18n::remaining,
             static_cast<int>(rem_sec / 60), static_cast<int>(rem_sec % 60));
  } else if (st.sleep_minutes > 0) {
    snprintf(right_txt, sizeof(right_txt), "%s%u%% · %u%s",
             i18n::volume, static_cast<unsigned>(st.volume_pct),
             static_cast<unsigned>(st.sleep_minutes), i18n::unit_min);
  } else {
    snprintf(right_txt, sizeof(right_txt), "%s%u%%", i18n::volume,
             static_cast<unsigned>(st.volume_pct));
  }
  draw_bottom_bar(left_txt, right_txt, left_col, theme::TEXT_MUTED);
}

void handle_synth(const input::RoutedEvent& ev) {
  if (ev.action == input::Action::Back) {
    go_back();
    return;
  }

  const auto& list = synth::store().presets();
  const int total = static_cast<int>(list.size());
  if (total == 0) return;

  if (ev.action == input::Action::NavUp) {
    s_focus_row = (s_focus_row + kTotalRows - 1) % kTotalRows;
    mark_dirty(true);
    return;
  }
  if (ev.action == input::Action::NavDown) {
    s_focus_row = (s_focus_row + 1) % kTotalRows;
    mark_dirty(true);
    return;
  }

  if (ev.action == input::Action::Digit) {
    const int slot = (ev.digit == 0) ? 10 : ev.digit;
    if (slot >= 1 && slot <= total) {
      s_preset_idx = slot - 1;
      sync_gains_from_preset();
      start_current_preset();
      mark_dirty(true);
    }
    return;
  }

  if (s_focus_row == kRowPreset) {
    if (ev.action == input::Action::NavLeft || ev.action == input::Action::NavRight) {
      const auto ast = audio::AudioEngine::status();
      const bool was_playing = (ast.source_kind == audio::SourceKind::Synth &&
                                ast.state == audio::AudioState::Playing);
      const int step = (ev.action == input::Action::NavLeft) ? (total - 1) : 1;
      s_preset_idx = (s_preset_idx + step) % total;
      sync_gains_from_preset();
      if (was_playing) {
        start_current_preset();
      }
      mark_dirty(true);
    } else if (ev.action == input::Action::Confirm) {
      synth_toggle_or_start_selected();
      mark_dirty(true);
    }
    return;
  }

  if (s_focus_row >= kRowTrack0 && s_focus_row <= kRowTrack2) {
    const int tr = s_focus_row - kRowTrack0;
    if (ev.action == input::Action::NavLeft || ev.action == input::Action::NavRight) {
      const int delta = (ev.action == input::Action::NavRight) ? 5 : -5;
      s_edit_gains[tr] = static_cast<uint8_t>(std::clamp(static_cast<int>(s_edit_gains[tr]) + delta, 0, 100));
      const auto ast = audio::AudioEngine::status();
      if (ast.source_kind == audio::SourceKind::Synth &&
          ast.active_synth_preset_id == list[static_cast<size_t>(s_preset_idx)].id &&
          (ast.state == audio::AudioState::Playing || ast.state == audio::AudioState::Paused)) {
        audio::AudioEngine::set_synth_track_gain(tr, s_edit_gains[tr]);
      }
      mark_dirty(true);
    } else if (ev.action == input::Action::Confirm) {
      synth_toggle_or_start_selected();
      mark_dirty(true);
    }
    return;
  }

  if (s_focus_row == kRowSave && ev.action == input::Action::Confirm) {
    if (!sd::is_mounted()) {
      state::set_toast(i18n::no_card, 1500, true);
      mark_dirty(true);
      return;
    }
    const auto base = list[static_cast<size_t>(s_preset_idx)];
    int new_id = 0;
    if (synth::store().save_custom_preset(base, s_edit_gains, "/sd/pocketradio/synth/presets.json", &new_id)) {
      // Jump selection to newly created custom preset
      const auto& updated = synth::store().presets();
      for (size_t i = 0; i < updated.size(); ++i) {
        if (updated[i].id == new_id) {
          s_preset_idx = static_cast<int>(i);
          break;
        }
      }
      state::set_toast(i18n::synth_preset_saved, 1500, false);
    } else {
      state::set_toast(i18n::save_failed, 1500, true);
    }
    mark_dirty(true);
  }
}

int synth_debug_focus_row() {
  return s_focus_row;
}

int synth_debug_preset_idx() {
  return s_preset_idx;
}

}  // namespace ui
