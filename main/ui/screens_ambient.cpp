#include "ui/ui_manager.h"

#include <M5Unified.h>
#include <algorithm>
#include <cstdio>
#include "ambient/ambient_library.h"
#include "ambient/ambient_state_logic.h"
#include "audio/audio_engine.h"
#include "power/power_manager.h"
#include "state/app_state.h"
#include "storage/sd_manager.h"
#include "ui/font/zh_font.h"
#include "ui/i18n_zh.h"
#include "ui/theme.h"

namespace ui {

static ambient::AmbientScreenModel s_model{};

static ambient::EngineAmbientSnapshot to_engine_snapshot(const audio::AudioStatus& ast) {
  ambient::EngineAmbientSnapshot snap{};
  snap.state = static_cast<ambient::EngineStateCode>(ast.state);
  snap.source = static_cast<ambient::EngineSourceCode>(ast.source_kind);
  snap.active_ambient_id = ast.active_ambient_id;
  snap.requested_ambient_id = ast.requested_ambient_id;
  snap.error_key = ast.error_i18n_key;
  return snap;
}

static int find_index_by_id(int id) {
  const int n = ambient::library_count();
  for (int i = 0; i < n; ++i) {
    const auto* it = ambient::library_at(i);
    if (it && it->id == id) return i;
  }
  return -1;
}

static int fallback_first_id() {
  const auto* first = ambient::library_at(0);
  return first ? first->id : 0;
}

static void sync_cursor_to_id(int id) {
  const int count = ambient::library_count();
  if (count <= 0) {
    s_model.list_cursor = 0;
    return;
  }
  const int idx = find_index_by_id(id);
  if (idx >= 0) {
    s_model.list_cursor = idx;
  } else {
    s_model.list_cursor = std::clamp(s_model.list_cursor, 0, count - 1);
  }
}

void ambient_screen_enter() {
  ambient::refresh_availability();
  const int count = ambient::library_count();
  if (count <= 0) {
    s_model.list_cursor = 0;
    s_model.preview_id = 0;
    s_model.list_mode = false;
    return;
  }

  const auto snap = to_engine_snapshot(audio::AudioEngine::status());
  const int auth_id = ambient::authoritative_ambient_id(snap);
  if (auth_id > 0) {
    s_model.preview_id = auth_id;
    sync_cursor_to_id(auth_id);
  } else {
    if (s_model.preview_id <= 0 || find_index_by_id(s_model.preview_id) < 0) {
      s_model.preview_id = fallback_first_id();
    }
    sync_cursor_to_id(s_model.preview_id);
  }
  s_model.list_mode = false;
}

static void draw_ambient_icon(int id, ambient::ItemKind kind, int x, int y) {
  auto& d = M5.Display;
  const uint16_t col = theme::ACCENT;
  const uint16_t muted = theme::TEXT_MUTED;

  if (kind == ambient::ItemKind::Noise) {
    static const int kHeights[7] = {10, 22, 32, 18, 36, 24, 12};
    for (int i = 0; i < 7; ++i) {
      int h = kHeights[i];
      int bx = x + 5 + i * 6;
      int by = y + (40 - h) / 2;
      d.fillRect(bx, by, 3, h, (i % 2 == 0) ? col : muted);
    }
    return;
  }

  switch (id) {
    case 1: {  // Rain cloud + rain strokes
      d.drawCircle(x + 14, y + 14, 9, col);
      d.drawCircle(x + 25, y + 10, 11, col);
      d.drawCircle(x + 36, y + 15, 8, col);
      d.fillRect(x + 6, y + 16, 38, 9, theme::BG);
      d.drawFastHLine(x + 12, y + 23, 27, col);
      for (int i = 0; i < 4; ++i) {
        int rx = x + 13 + i * 7;
        d.drawLine(rx, y + 27, rx - 3, y + 35, col);
      }
      break;
    }
    case 2: {  // Campfire geometric flame + logs
      d.drawTriangle(x + 25, y + 3, x + 13, y + 28, x + 37, y + 28, col);
      d.drawTriangle(x + 25, y + 12, x + 18, y + 28, x + 32, y + 28, muted);
      d.drawLine(x + 11, y + 32, x + 39, y + 36, col);
      d.drawLine(x + 11, y + 36, x + 39, y + 32, col);
      break;
    }
    case 3: {  // Ocean layered waves
      for (int row = 0; row < 3; ++row) {
        int wy = y + 10 + row * 10;
        for (int seg = 0; seg < 4; ++seg) {
          int sx = x + 6 + seg * 10;
          d.drawLine(sx, wy, sx + 5, wy - 4, col);
          d.drawLine(sx + 5, wy - 4, sx + 10, wy, col);
        }
      }
      break;
    }
    case 4: {  // Night train front + rails
      d.drawRoundRect(x + 12, y + 4, 26, 26, 4, col);
      d.drawRect(x + 16, y + 8, 18, 9, col);
      d.fillCircle(x + 18, y + 24, 2, col);
      d.fillCircle(x + 32, y + 24, 2, col);
      d.drawLine(x + 16, y + 31, x + 10, y + 38, muted);
      d.drawLine(x + 34, y + 31, x + 40, y + 38, muted);
      d.drawFastHLine(x + 11, y + 36, 28, muted);
      break;
    }
    case 5: {  // Forest geometric pines
      d.drawTriangle(x + 18, y + 5, x + 8, y + 26, x + 28, y + 26, col);
      d.drawFastVLine(x + 18, y + 26, 10, col);
      d.drawTriangle(x + 34, y + 11, x + 26, y + 28, x + 42, y + 28, muted);
      d.drawFastVLine(x + 34, y + 28, 8, muted);
      d.drawFastHLine(x + 6, y + 36, 38, muted);
      break;
    }
    case 6: {  // Fan circle + 3 blades
      d.drawCircle(x + 25, y + 20, 16, col);
      d.fillCircle(x + 25, y + 20, 3, col);
      d.drawLine(x + 25, y + 20, x + 25, y + 7, col);
      d.drawLine(x + 25, y + 20, x + 14, y + 28, col);
      d.drawLine(x + 25, y + 20, x + 36, y + 28, col);
      break;
    }
    default: {  // Generic audio ring icon for discovered custom WAVs
      d.drawCircle(x + 25, y + 20, 15, col);
      d.drawCircle(x + 25, y + 20, 8, muted);
      d.fillTriangle(x + 22, y + 14, x + 22, y + 26, x + 31, y + 20, col);
      break;
    }
  }
}

static void request_ambient_play(const ambient::AmbientItem* item) {
  if (!item) return;
  s_model.preview_id = item->id;
  sync_cursor_to_id(item->id);
  state::get().ambient_slot = std::max(0, item->id - 1);
  if (audio::AudioEngine::start_ambient(item->id)) {
    power::on_playback_started();
  } else {
    state::set_toast(i18n::amb_queue_busy, 1600, true);
  }
  mark_dirty(true);
}

static void render_now_playing() {
  const int count = ambient::library_count();
  if (count <= 0) return;

  const auto& st = state::get();
  const auto ast = audio::AudioEngine::status();
  const auto snap = to_engine_snapshot(ast);
  const auto view = ambient::resolve_ambient_view(snap, s_model.preview_id, fallback_first_id());

  ambient::AmbientItem item{};
  if (!ambient::library_copy_by_id(view.display_id, item)) {
    const auto* first = ambient::library_at(0);
    if (!first) return;
    item = *first;
  }

  // Keep slot indicator synced with authoritative track
  if (view.engine_owns_display && view.display_state != ambient::AmbientDisplayState::Error) {
    s_model.preview_id = item.id;
  }

  draw_status_bar(i18n::ambient);
  clear_content_area();

  draw_ambient_icon(item.id, item.kind, 20, 42);

  auto& d = M5.Display;
  char line1[48];
  snprintf(line1, sizeof(line1), "%02d / %s", item.id, item.category.c_str());
  zhfont::draw(d, 86, 30, line1, zhfont::Size::S12, theme::ACCENT, theme::BG, zhfont::Align::Left, 145);
  zhfont::draw(d, 86, 49, item.name.c_str(), zhfont::Size::S20, theme::TEXT_PRIMARY, theme::BG,
               zhfont::Align::Left, 145);

  const char* sub_text = i18n::loop;
  uint16_t sub_col = theme::TEXT_MUTED;
  if (view.display_state == ambient::AmbientDisplayState::Error && view.error_key) {
    sub_text = view.error_key;
    sub_col = theme::REC_RED;
  } else if (view.display_state == ambient::AmbientDisplayState::Switching) {
    sub_text = i18n::amb_switching;
    sub_col = theme::ACCENT;
  } else if (item.kind == ambient::ItemKind::Wav && !item.available) {
    sub_text = sd::is_mounted() ? i18n::file_missing : i18n::no_card;
    sub_col = theme::REC_RED;
  }
  zhfont::draw(d, 86, 76, sub_text, zhfont::Size::S12, sub_col, theme::BG, zhfont::Align::Left, 145);

  // Thin volume bar at y=97
  d.fillRect(10, 97, 220, 3, theme::DIVIDER);
  int fill_w = (220 * st.volume_pct) / 100;
  if (fill_w > 0) {
    d.fillRect(10, 97, fill_w, 3, theme::ACCENT);
  }

  const char* left_status = i18n::stopped;
  uint16_t left_col = theme::TEXT_MUTED;
  switch (view.display_state) {
    case ambient::AmbientDisplayState::Playing:
      left_status = i18n::amb_playing_badge;
      left_col = theme::ACCENT;
      break;
    case ambient::AmbientDisplayState::Paused:
      left_status = i18n::paused;
      left_col = theme::TEXT_PRIMARY;
      break;
    case ambient::AmbientDisplayState::Switching:
      left_status = i18n::amb_switching;
      left_col = theme::ACCENT;
      break;
    case ambient::AmbientDisplayState::Error:
      left_status = i18n::error;
      left_col = theme::REC_RED;
      break;
    case ambient::AmbientDisplayState::Stopped:
    default:
      break;
  }

  char right_info[48];
  const int32_t rem_sec = power::sleep_remaining_sec();
  if (rem_sec >= 0 && (view.display_state == ambient::AmbientDisplayState::Playing ||
                       view.display_state == ambient::AmbientDisplayState::Paused)) {
    snprintf(right_info, sizeof(right_info), "%s%02d:%02d",
             i18n::remaining,
             static_cast<int>(rem_sec / 60),
             static_cast<int>(rem_sec % 60));
  } else {
    snprintf(right_info, sizeof(right_info), "%s%u%% · %s",
             i18n::volume, static_cast<unsigned>(st.volume_pct), i18n::unlimited);
  }
  draw_bottom_bar(left_status, right_info, left_col, theme::TEXT_MUTED);
}

static void render_list() {
  const int count = ambient::library_count();
  if (count <= 0) return;
  s_model.list_cursor = std::clamp(s_model.list_cursor, 0, count - 1);

  const int page = s_model.list_cursor / theme::kMaxRows;
  const int total_pages = (count + theme::kMaxRows - 1) / theme::kMaxRows;
  char badge[32];
  snprintf(badge, sizeof(badge), "%d/%d", page + 1, total_pages);

  draw_status_bar(i18n::ambient, badge);
  clear_content_area();

  const auto ast = audio::AudioEngine::status();
  const int base = page * theme::kMaxRows;
  for (int i = 0; i < theme::kMaxRows; ++i) {
    const int idx = base + i;
    if (idx < count) {
      const auto* it = ambient::library_at(idx);
      char num[16];
      snprintf(num, sizeof(num), "%02d", it->id);

      const char* right_txt = "";
      uint16_t right_col = 0;
      if (ast.source_kind == audio::SourceKind::Ambient &&
          ast.state == audio::AudioState::Buffering &&
          ast.requested_ambient_id == it->id) {
        right_txt = i18n::amb_switching;
        right_col = theme::ACCENT;
      } else if (ast.source_kind == audio::SourceKind::Ambient &&
                 ast.active_ambient_id == it->id &&
                 ast.state == audio::AudioState::Playing) {
        right_txt = i18n::playing;
        right_col = theme::ACCENT;
      } else if (ast.source_kind == audio::SourceKind::Ambient &&
                 ast.active_ambient_id == it->id &&
                 ast.state == audio::AudioState::Paused) {
        right_txt = i18n::paused;
        right_col = theme::TEXT_PRIMARY;
      } else if (!it->available) {
        right_txt = i18n::amb_unavailable;
        right_col = theme::REC_RED;
      } else {
        right_txt = it->category.c_str();
      }
      draw_list_row(i, idx == s_model.list_cursor, num, it->name.c_str(), right_txt, 10, right_col);
    } else {
      draw_list_row(i, false, nullptr, "", "", 10);
    }
  }
  draw_bottom_bar(i18n::confirm, i18n::back, theme::ACCENT, theme::TEXT_MUTED);
}

void render_ambient() {
  if (s_model.list_mode) {
    render_list();
  } else {
    render_now_playing();
  }
}

void handle_ambient(const input::RoutedEvent& ev) {
  const int count = ambient::library_count();
  if (ev.action == input::Action::Back) {
    if (s_model.list_mode) {
      // Cancel list browse without modifying the authoritative playing track
      s_model.list_mode = false;
      mark_dirty(true);
    } else {
      go_back();
    }
    return;
  }
  if (count <= 0) return;

  if (ev.action == input::Action::Digit) {
    const int target_id = (ev.digit == 0) ? 10 : ev.digit;
    const int idx = find_index_by_id(target_id);
    if (idx >= 0) {
      s_model.list_cursor = idx;
      s_model.list_mode = false;
      request_ambient_play(ambient::library_at(idx));
    }
    return;
  }

  if (s_model.list_mode) {
    if (ev.action == input::Action::NavUp) {
      s_model.list_cursor = (s_model.list_cursor + count - 1) % count;
      mark_dirty(true);
    } else if (ev.action == input::Action::NavDown) {
      s_model.list_cursor = (s_model.list_cursor + 1) % count;
      mark_dirty(true);
    } else if (ev.action == input::Action::Confirm) {
      s_model.list_mode = false;
      request_ambient_play(ambient::library_at(s_model.list_cursor));
    }
    return;
  }

  // Now-playing view
  const auto snap = to_engine_snapshot(audio::AudioEngine::status());
  const auto view = ambient::resolve_ambient_view(snap, s_model.preview_id, fallback_first_id());

  if (ev.action == input::Action::Confirm) {
    if (!ambient::is_ambient_playing_or_paused(snap)) {
      const int idx = find_index_by_id(view.display_id);
      request_ambient_play(ambient::library_at(idx >= 0 ? idx : 0));
    } else {
      sync_cursor_to_id(view.display_id);
      s_model.list_mode = true;
      mark_dirty(true);
    }
  } else if (ev.action == input::Action::NavUp ||
             ev.action == input::Action::NavDown) {
    sync_cursor_to_id(view.display_id);
    s_model.list_mode = true;
    mark_dirty(true);
  } else if (ev.action == input::Action::NavLeft || ev.action == input::Action::NavRight) {
    int cur_idx = find_index_by_id(view.display_id);
    if (cur_idx < 0) cur_idx = 0;
    const int step = (ev.action == input::Action::NavRight) ? 1 : (count - 1);
    const int next_idx = (cur_idx + step) % count;
    const auto* item = ambient::library_at(next_idx);
    if (!item) return;

    s_model.list_cursor = next_idx;
    s_model.preview_id = item->id;
    state::get().ambient_slot = std::max(0, item->id - 1);

    if (ambient::is_ambient_playing_or_paused(snap)) {
      request_ambient_play(item);
    } else {
      if (snap.source == ambient::EngineSourceCode::Ambient &&
          snap.state == ambient::EngineStateCode::Error) {
        audio::AudioEngine::stop_and_wait_idle(200);
      }
      mark_dirty(true);
    }
  }
}

void ambient_toggle_or_start_selected() {
  const int count = ambient::library_count();
  if (s_model.list_mode && count > 0) {
    s_model.list_cursor = std::clamp(s_model.list_cursor, 0, count - 1);
    s_model.list_mode = false;
    request_ambient_play(ambient::library_at(s_model.list_cursor));
    return;
  }

  const auto snap = to_engine_snapshot(audio::AudioEngine::status());
  if (ambient::is_ambient_playing_or_paused(snap)) {
    audio::AudioEngine::toggle_pause();
    mark_dirty(true);
    return;
  }
  if (audio::AudioEngine::is_recording() || audio::AudioEngine::is_playing_or_paused()) {
    audio::AudioEngine::toggle_pause();
    mark_dirty(true);
    return;
  }
  if (count <= 0) return;
  const auto view = ambient::resolve_ambient_view(snap, s_model.preview_id, fallback_first_id());
  const int idx = find_index_by_id(view.display_id);
  request_ambient_play(ambient::library_at(idx >= 0 ? idx : 0));
}

int ambient_debug_subview() {
  return s_model.list_mode ? 1 : 0;
}

int ambient_debug_preview_id() {
  return s_model.preview_id;
}

}  // namespace ui
