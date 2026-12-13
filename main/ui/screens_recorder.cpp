#include "ui/ui_manager.h"

#include <M5Unified.h>
#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "audio/audio_engine.h"
#include "audio/wav_recorder.h"
#include "power/power_manager.h"
#include "state/app_state.h"
#include "storage/sd_manager.h"
#include "ui/font/zh_font.h"
#include "ui/i18n_zh.h"
#include "ui/theme.h"

namespace ui {

enum class RecView : uint8_t {
  Main = 0,
  List,
  Playback,
  DeleteConfirm,
};

static RecView s_view = RecView::Main;
static std::vector<audio::RecordingEntry> s_entries;
static int s_list_sel = 0;
static uint32_t s_next_idx_cached = 1;
static std::string s_last_toast_saved;

static void refresh_recordings_cache() {
  if (sd::is_mounted()) {
    s_entries = audio::list_recordings(audio::kRecordingsDir);
    s_next_idx_cached = audio::next_recording_index(audio::kRecordingsDir);
  } else {
    s_entries.clear();
    s_next_idx_cached = 1;
  }
  if (!s_entries.empty()) {
    s_list_sel = std::clamp(s_list_sel, 0, static_cast<int>(s_entries.size()) - 1);
  } else {
    s_list_sel = 0;
  }
}

void recorder_screen_enter() {
  refresh_recordings_cache();
  const auto ast = audio::AudioEngine::status();
  if (ast.source_kind == audio::SourceKind::RecordingCapture &&
      (ast.state == audio::AudioState::Recording || ast.state == audio::AudioState::Saving)) {
    s_view = RecView::Main;
  } else if (ast.source_kind == audio::SourceKind::RecordingPlayback &&
             (ast.state == audio::AudioState::Playing || ast.state == audio::AudioState::Paused)) {
    s_view = RecView::Playback;
    for (int i = 0; i < static_cast<int>(s_entries.size()); ++i) {
      if (s_entries[i].filename == ast.active_filename) {
        s_list_sel = i;
        break;
      }
    }
  } else {
    s_view = RecView::Main;
  }
  if (ast.boot_recovered_count > 0) {
    state::set_toast(i18n::rec_recovered, 2000, false);
    audio::AudioEngine::set_boot_recovered_count(0);
  }
}

static void format_mmss(uint64_t ms, char* buf, size_t buf_sz) {
  const uint64_t total_sec = ms / 1000ULL;
  const unsigned mins = static_cast<unsigned>(total_sec / 60ULL);
  const unsigned secs = static_cast<unsigned>(total_sec % 60ULL);
  std::snprintf(buf, buf_sz, "%02u:%02u", mins, secs);
}

static void draw_waveform_region(bool active_rec, bool paused) {
  auto& d = M5.Display;
  // Waveform region y=79..101 (height 23px)
  d.fillRect(10, 79, 220, 23, theme::BG);

  if (!active_rec) {
    // Static baseline ticks in standby (no fake animation)
    for (int x = 12; x <= 228; x += 5) {
      d.fillRect(x, 89, 2, 3, theme::DIVIDER);
    }
    return;
  }

  uint8_t bars[audio::AudioEngine::kWaveformBars]{};
  audio::AudioEngine::get_waveform(bars, audio::AudioEngine::kWaveformBars);
  const uint16_t bar_col = paused ? theme::TEXT_MUTED : theme::ACCENT;
  const int mid_y = 90;
  for (size_t i = 0; i < audio::AudioEngine::kWaveformBars; ++i) {
    const int x = 12 + static_cast<int>(i) * 5;
    int h = 2 + (static_cast<int>(bars[i]) * 20) / 100;
    h = std::clamp(h, 2, 22);
    const int y = mid_y - (h / 2);
    d.fillRect(x, y, 3, h, (bars[i] > 0) ? bar_col : theme::DIVIDER);
  }
}

void recorder_refresh_live_region() {
  if (current_screen() != ScreenId::Recorder || is_in_help() || !state::get().screen_on) {
    return;
  }
  const auto ast = audio::AudioEngine::status();
  auto& d = M5.Display;

  if (s_view == RecView::Main &&
      ast.source_kind == audio::SourceKind::RecordingCapture &&
      ast.state == audio::AudioState::Recording) {
    char tbuf[16];
    format_mmss(ast.elapsed_ms, tbuf, sizeof(tbuf));
    d.fillRect(40, 45, 160, 32, theme::BG);
    d.setFont(&fonts::FreeSansBold18pt7b);
    d.setTextSize(1.0f);
    d.setTextDatum(lgfx::top_center);
    d.setTextColor(ast.record_paused ? theme::TEXT_MUTED : theme::TEXT_PRIMARY, theme::BG);
    d.drawString(tbuf, 120, 46);
    draw_waveform_region(true, ast.record_paused);
  } else if (s_view == RecView::Playback &&
             ast.source_kind == audio::SourceKind::RecordingPlayback &&
             ast.state == audio::AudioState::Playing) {
    char tbuf[16];
    format_mmss(ast.elapsed_ms, tbuf, sizeof(tbuf));
    d.fillRect(40, 45, 160, 32, theme::BG);
    d.setFont(&fonts::FreeSansBold18pt7b);
    d.setTextSize(1.0f);
    d.setTextDatum(lgfx::top_center);
    d.setTextColor(theme::TEXT_PRIMARY, theme::BG);
    d.drawString(tbuf, 120, 46);

    // Update thin progress bar at y=97
    d.fillRect(10, 97, 220, 3, theme::DIVIDER);
    if (ast.duration_ms > 0) {
      int w = static_cast<int>((220ULL * std::min(ast.elapsed_ms, ast.duration_ms)) / ast.duration_ms);
      if (w > 0) {
        d.fillRect(10, 97, w, 3, theme::ACCENT);
      }
    }
  }
}

static void render_main_view() {
  const auto ast = audio::AudioEngine::status();
  const bool is_rec = (ast.source_kind == audio::SourceKind::RecordingCapture &&
                       ast.state == audio::AudioState::Recording);
  const bool is_saving = (ast.state == audio::AudioState::Saving);
  const bool rec_paused = is_rec && ast.record_paused;

  // Detect newly saved recording to refresh list index and show feedback
  if (!is_rec && !is_saving && ast.last_saved_filename[0] != '\0' &&
      s_last_toast_saved != ast.last_saved_filename) {
    s_last_toast_saved = ast.last_saved_filename;
    refresh_recordings_cache();
    if (ast.state != audio::AudioState::Error) {
      state::set_toast(i18n::saved, 1500, false);
    }
  }

  draw_status_bar(i18n::recorder);
  clear_content_area();
  auto& d = M5.Display;

  char title_buf[48];
  const uint32_t disp_idx = (is_rec || is_saving) ? ast.rec_index : s_next_idx_cached;
  std::snprintf(title_buf, sizeof(title_buf), "%s%04lu",
                i18n::rec_prefix, static_cast<unsigned long>(disp_idx));

  // SPEC_V2 4.1: Red dot ONLY when actively recording (not paused, not standby)
  if (is_rec && !rec_paused) {
    d.fillCircle(14, 35, 4, theme::REC_RED);
    zhfont::draw(d, 24, 28, title_buf, zhfont::Size::S12, theme::TEXT_PRIMARY, theme::BG,
                 zhfont::Align::Left, 120);
  } else {
    zhfont::draw(d, 10, 28, title_buf, zhfont::Size::S12, theme::TEXT_PRIMARY, theme::BG,
                 zhfont::Align::Left, 130);
  }

  // Right side status / free space or error
  char right_top[48];
  uint16_t right_top_col = theme::TEXT_MUTED;
  if (is_saving) {
    std::snprintf(right_top, sizeof(right_top), "%s", i18n::saving);
    right_top_col = theme::ACCENT;
  } else if (rec_paused) {
    std::snprintf(right_top, sizeof(right_top), "%s", i18n::paused);
    right_top_col = theme::ACCENT;
  } else if (is_rec) {
    std::snprintf(right_top, sizeof(right_top), "%s", i18n::recording);
    right_top_col = theme::REC_RED;
  } else if (ast.state == audio::AudioState::Error && ast.error_i18n_key) {
    std::snprintf(right_top, sizeof(right_top), "%s", ast.error_i18n_key);
    right_top_col = theme::REC_RED;
  } else if (!sd::is_mounted()) {
    std::snprintf(right_top, sizeof(right_top), "%s", i18n::no_card);
    right_top_col = theme::REC_RED;
  } else {
    const unsigned free_mb = static_cast<unsigned>(sd::info().fs_free_bytes / (1024ULL * 1024ULL));
    std::snprintf(right_top, sizeof(right_top), "%s%u%s", i18n::sd_free, free_mb, i18n::unit_mib);
    if (sd::info().fs_free_bytes < audio::kMinFreeSpaceBytes) {
      right_top_col = theme::REC_RED;
    }
  }
  zhfont::draw(d, 231, 28, right_top, zhfont::Size::S12, right_top_col, theme::BG,
               zhfont::Align::Right, 118);

  // Center large MM:SS timer at x=120, y=46
  char tbuf[16];
  format_mmss((is_rec || is_saving) ? ast.elapsed_ms : 0ULL, tbuf, sizeof(tbuf));
  d.setFont(&fonts::FreeSansBold18pt7b);
  d.setTextSize(1.0f);
  d.setTextDatum(lgfx::top_center);
  d.setTextColor(rec_paused ? theme::TEXT_MUTED : theme::TEXT_PRIMARY, theme::BG);
  d.drawString(tbuf, 120, 46);

  // Real-time mono level/waveform bar region y=79..101
  draw_waveform_region(is_rec, rec_paused);

  // Bottom bar
  if (is_saving) {
    draw_bottom_bar(i18n::mono, i18n::saving, theme::TEXT_MUTED, theme::ACCENT);
  } else if (is_rec) {
    draw_bottom_bar(rec_paused ? i18n::paused : i18n::mono,
                    i18n::stop_save,
                    rec_paused ? theme::ACCENT : theme::TEXT_MUTED,
                    theme::TEXT_PRIMARY);
  } else {
    draw_bottom_bar(i18n::record, i18n::rec_list_hint, theme::ACCENT, theme::TEXT_MUTED);
  }
}

static void render_list_view() {
  const int count = static_cast<int>(s_entries.size());
  if (count <= 0) {
    draw_status_bar(i18n::record_list, "0/0");
    clear_content_area();
    zhfont::draw(M5.Display, 120, 56, sd::is_mounted() ? i18n::empty_list : i18n::no_card,
                 zhfont::Size::S16, theme::TEXT_MUTED, theme::BG, zhfont::Align::Center);
    draw_bottom_bar(i18n::back, "", theme::TEXT_MUTED, theme::TEXT_MUTED);
    return;
  }

  s_list_sel = std::clamp(s_list_sel, 0, count - 1);
  const int page = s_list_sel / theme::kMaxRows;
  const int total_pages = (count + theme::kMaxRows - 1) / theme::kMaxRows;
  char badge[24];
  std::snprintf(badge, sizeof(badge), "%d/%d", page + 1, total_pages);

  draw_status_bar(i18n::record_list, badge);
  clear_content_area();

  const auto ast = audio::AudioEngine::status();
  const int base = page * theme::kMaxRows;
  for (int i = 0; i < theme::kMaxRows; ++i) {
    const int idx = base + i;
    if (idx < count) {
      const auto& e = s_entries[idx];
      char num[8];
      std::snprintf(num, sizeof(num), "%02d", (idx % 10 == 9) ? 0 : (idx % 10 + 1));

      char right_txt[24];
      uint16_t right_col = 0;
      if (ast.source_kind == audio::SourceKind::RecordingPlayback &&
          e.filename == ast.active_filename &&
          ast.state == audio::AudioState::Playing) {
        std::snprintf(right_txt, sizeof(right_txt), "%s", i18n::playing);
        right_col = theme::ACCENT;
      } else if (ast.source_kind == audio::SourceKind::RecordingPlayback &&
                 e.filename == ast.active_filename &&
                 ast.state == audio::AudioState::Paused) {
        std::snprintf(right_txt, sizeof(right_txt), "%s", i18n::paused);
        right_col = theme::TEXT_PRIMARY;
      } else {
        format_mmss(e.duration_ms, right_txt, sizeof(right_txt));
      }

      // Display short stem without ".wav"
      std::string label = e.filename;
      if (label.size() > 4) label.resize(label.size() - 4);
      draw_list_row(i, idx == s_list_sel, num, label.c_str(), right_txt, 10, right_col);
    } else {
      draw_list_row(i, false, nullptr, "", "", 10);
    }
  }

  draw_bottom_bar(i18n::playback, i18n::rec_del_hint, theme::ACCENT, theme::TEXT_MUTED);
}

static void render_playback_view() {
  if (s_entries.empty()) {
    s_view = RecView::List;
    render_list_view();
    return;
  }
  s_list_sel = std::clamp(s_list_sel, 0, static_cast<int>(s_entries.size()) - 1);
  const auto& e = s_entries[s_list_sel];
  const auto ast = audio::AudioEngine::status();
  const bool this_active = (ast.source_kind == audio::SourceKind::RecordingPlayback &&
                            e.filename == ast.active_filename &&
                            (ast.state == audio::AudioState::Playing ||
                             ast.state == audio::AudioState::Paused));

  draw_status_bar(i18n::playback);
  clear_content_area();
  auto& d = M5.Display;

  std::string label = e.filename;
  if (label.size() > 4) label.resize(label.size() - 4);
  zhfont::draw(d, 10, 26, label.c_str(), zhfont::Size::S12, theme::ACCENT, theme::BG,
               zhfont::Align::Left, 150);

  char dur_buf[16];
  format_mmss(e.duration_ms, dur_buf, sizeof(dur_buf));
  zhfont::draw(d, 231, 26, dur_buf, zhfont::Size::S12, theme::TEXT_MUTED, theme::BG,
               zhfont::Align::Right, 70);

  char cur_buf[16];
  format_mmss(this_active ? ast.elapsed_ms : 0ULL, cur_buf, sizeof(cur_buf));
  d.setFont(&fonts::FreeSansBold18pt7b);
  d.setTextSize(1.0f);
  d.setTextDatum(lgfx::top_center);
  d.setTextColor(theme::TEXT_PRIMARY, theme::BG);
  d.drawString(cur_buf, 120, 46);

  // Progress bar at y=97
  d.fillRect(10, 97, 220, 3, theme::DIVIDER);
  const uint64_t total_ms = (this_active && ast.duration_ms > 0) ? ast.duration_ms : e.duration_ms;
  if (this_active && total_ms > 0) {
    int w = static_cast<int>((220ULL * std::min(ast.elapsed_ms, total_ms)) / total_ms);
    if (w > 0) d.fillRect(10, 97, w, 3, theme::ACCENT);
  }

  const char* left_txt = i18n::stopped;
  uint16_t left_col = theme::TEXT_MUTED;
  if (this_active) {
    if (ast.state == audio::AudioState::Playing) {
      left_txt = i18n::amb_playing_badge;
      left_col = theme::ACCENT;
    } else if (ast.state == audio::AudioState::Paused) {
      left_txt = i18n::paused;
      left_col = theme::TEXT_PRIMARY;
    }
  } else if (ast.state == audio::AudioState::Error && ast.error_i18n_key) {
    left_txt = ast.error_i18n_key;
    left_col = theme::REC_RED;
  }

  char right_info[32];
  std::snprintf(right_info, sizeof(right_info), "%s%u%%",
                i18n::volume, static_cast<unsigned>(state::get().volume_pct));
  draw_bottom_bar(left_txt, right_info, left_col, theme::TEXT_MUTED);
}

static void render_delete_confirm_view() {
  if (s_entries.empty()) {
    s_view = RecView::List;
    render_list_view();
    return;
  }
  s_list_sel = std::clamp(s_list_sel, 0, static_cast<int>(s_entries.size()) - 1);
  const auto& e = s_entries[s_list_sel];

  draw_status_bar(i18n::delete_);
  clear_content_area();
  auto& d = M5.Display;

  zhfont::draw(d, 120, 34, i18n::delete_confirm, zhfont::Size::S16, theme::REC_RED, theme::BG,
               zhfont::Align::Center, 222);
  zhfont::draw(d, 120, 62, e.filename.c_str(), zhfont::Size::S12, theme::TEXT_PRIMARY, theme::BG,
               zhfont::Align::Center, 222);
  draw_bottom_bar(i18n::rec_del_confirm_hint, "", theme::ACCENT, theme::TEXT_MUTED);
}

void render_recorder() {
  switch (s_view) {
    case RecView::Main:          render_main_view(); break;
    case RecView::List:          render_list_view(); break;
    case RecView::Playback:      render_playback_view(); break;
    case RecView::DeleteConfirm: render_delete_confirm_view(); break;
  }
}

static void start_selected_playback() {
  if (s_entries.empty()) return;
  s_list_sel = std::clamp(s_list_sel, 0, static_cast<int>(s_entries.size()) - 1);
  if (audio::AudioEngine::start_record_file_play(s_entries[s_list_sel].filename.c_str())) {
    power::on_playback_started();
  }
  s_view = RecView::Playback;
  mark_dirty(true);
}

void handle_recorder(const input::RoutedEvent& ev) {
  const auto ast = audio::AudioEngine::status();
  const bool is_rec = (ast.source_kind == audio::SourceKind::RecordingCapture &&
                       (ast.state == audio::AudioState::Recording ||
                        ast.state == audio::AudioState::Saving));

  if (s_view == RecView::Main) {
    if (ev.action == input::Action::Back) {
      if (is_rec) {
        // SPEC_V2 4.2: Never silently discard or delete unsaved recording on Backspace
        state::set_toast(i18n::rec_back_hint, 1800, true);
        mark_dirty(true);
      } else {
        go_back();
      }
      return;
    }

    if (ev.action == input::Action::Confirm) {
      if (ast.state == audio::AudioState::Saving) return;
      if (is_rec) {
        audio::AudioEngine::stop_record();
      } else {
        audio::AudioEngine::start_record();
      }
      mark_dirty(true);
      return;
    }

    if (!is_rec && (ev.action == input::Action::NavUp ||
                    ev.action == input::Action::NavDown ||
                    ev.action == input::Action::NavRight)) {
      refresh_recordings_cache();
      s_view = RecView::List;
      mark_dirty(true);
    }
    return;
  }

  if (s_view == RecView::List) {
    if (ev.action == input::Action::Back) {
      s_view = RecView::Main;
      mark_dirty(true);
      return;
    }
    const int count = static_cast<int>(s_entries.size());
    if (count <= 0) return;

    if (ev.action == input::Action::NavUp) {
      s_list_sel = (s_list_sel + count - 1) % count;
      mark_dirty(true);
    } else if (ev.action == input::Action::NavDown) {
      s_list_sel = (s_list_sel + 1) % count;
      mark_dirty(true);
    } else if (ev.action == input::Action::Confirm) {
      start_selected_playback();
    } else if (ev.action == input::Action::NavRight) {
      s_view = RecView::DeleteConfirm;
      mark_dirty(true);
    } else if (ev.action == input::Action::Digit) {
      const int slot = (ev.digit == 0) ? 9 : (ev.digit - 1);
      const int page_base = (s_list_sel / 10) * 10;
      if (page_base + slot < count) {
        s_list_sel = page_base + slot;
        start_selected_playback();
      }
    }
    return;
  }

  if (s_view == RecView::Playback) {
    if (ev.action == input::Action::Back) {
      if (ast.source_kind == audio::SourceKind::RecordingPlayback) {
        audio::AudioEngine::stop();
        power::on_playback_stopped();
      }
      s_view = RecView::List;
      mark_dirty(true);
      return;
    }
    if (s_entries.empty()) return;

    if (ev.action == input::Action::Confirm) {
      const bool this_active = (ast.source_kind == audio::SourceKind::RecordingPlayback &&
                                s_entries[s_list_sel].filename == ast.active_filename &&
                                (ast.state == audio::AudioState::Playing ||
                                 ast.state == audio::AudioState::Paused));
      if (this_active) {
        audio::AudioEngine::toggle_pause();
      } else {
        start_selected_playback();
      }
      mark_dirty(true);
    } else if (ev.action == input::Action::NavLeft || ev.action == input::Action::NavRight) {
      const int count = static_cast<int>(s_entries.size());
      if (count > 1) {
        const int step = (ev.action == input::Action::NavRight) ? 1 : (count - 1);
        s_list_sel = (s_list_sel + step) % count;
        start_selected_playback();
      }
    }
    return;
  }

  if (s_view == RecView::DeleteConfirm) {
    if (ev.action == input::Action::Back || ev.action == input::Action::NavLeft) {
      s_view = RecView::List;
      mark_dirty(true);
      return;
    }
    if (ev.action == input::Action::Confirm) {
      if (!s_entries.empty()) {
        const std::string target = s_entries[s_list_sel].filename;
        if (ast.source_kind == audio::SourceKind::RecordingPlayback && target == ast.active_filename) {
          audio::AudioEngine::stop_and_wait_idle(2000);
          power::on_playback_stopped();
        }
        if (audio::delete_recording(audio::kRecordingsDir, target.c_str())) {
          sd::refresh_space();
          state::set_toast(i18n::rec_deleted, 1500, false);
        } else {
          state::set_toast(i18n::rec_delete_fail, 1500, true);
        }
        refresh_recordings_cache();
      }
      s_view = RecView::List;
      mark_dirty(true);
    }
  }
}

void recorder_toggle_or_start_selected() {
  if (audio::AudioEngine::is_recording() || audio::AudioEngine::is_playing_or_paused()) {
    audio::AudioEngine::toggle_pause();
  } else if (s_view == RecView::Playback && !s_entries.empty()) {
    start_selected_playback();
  }
}

int recorder_debug_subview() {
  return static_cast<int>(s_view);
}

}  // namespace ui
