#include "ui/ui_manager.h"

#include <cstdio>
#include "audio/audio_engine.h"
#include "input/key_router.h"
#include "state/app_state.h"
#include "ui/i18n_zh.h"
#include "ui/theme.h"

namespace ui {

struct HomeItem {
  const char* num;
  const char* name;
  const char* tag;
  ScreenId target;
};

static const HomeItem kHomeItems[] = {
    {"01", i18n::radio,    i18n::live,    ScreenId::Radio},
    {"02", i18n::ambient,  i18n::offline, ScreenId::Ambient},
    {"03", i18n::recorder, i18n::local,   ScreenId::Recorder},
    {"04", i18n::synth,    i18n::mix,     ScreenId::Synth},
    {"05", i18n::settings, i18n::config,  ScreenId::Settings},
};
static int s_home_sel = 0;

void render_home() {
  draw_status_bar(i18n::home);
  clear_content_area();
  const auto ast = audio::AudioEngine::status();
  const bool radio_active = (ast.source_kind == audio::SourceKind::Radio &&
                             (ast.state == audio::AudioState::Playing ||
                              ast.state == audio::AudioState::Connecting ||
                              ast.state == audio::AudioState::Buffering));
  const bool amb_playing = (ast.source_kind == audio::SourceKind::Ambient &&
                            ast.state == audio::AudioState::Playing &&
                            ast.active_ambient_id > 0);
  const bool rec_active = (ast.source_kind == audio::SourceKind::RecordingCapture &&
                           (ast.state == audio::AudioState::Recording ||
                            ast.state == audio::AudioState::Saving));
  const bool rec_playing = (ast.source_kind == audio::SourceKind::RecordingPlayback &&
                            ast.state == audio::AudioState::Playing);
  const bool synth_playing = (ast.source_kind == audio::SourceKind::Synth &&
                              ast.state == audio::AudioState::Playing &&
                              ast.active_synth_preset_id > 0);

  for (int i = 0; i < 5; ++i) {
    const char* tag = kHomeItems[i].tag;
    uint16_t tag_col = 0;
    if (kHomeItems[i].target == ScreenId::Radio && radio_active) {
      tag = (ast.state == audio::AudioState::Playing) ? i18n::playing : i18n::connecting;
      tag_col = theme::ACCENT;
    } else if (kHomeItems[i].target == ScreenId::Ambient && amb_playing) {
      tag = i18n::playing;
      tag_col = theme::ACCENT;
    } else if (kHomeItems[i].target == ScreenId::Recorder) {
      if (rec_active) {
        tag = ast.record_paused ? i18n::paused : i18n::recording;
        tag_col = ast.record_paused ? theme::ACCENT : theme::REC_RED;
      } else if (rec_playing) {
        tag = i18n::playing;
        tag_col = theme::ACCENT;
      }
    } else if (kHomeItems[i].target == ScreenId::Synth && synth_playing) {
      tag = i18n::mixing;
      tag_col = theme::ACCENT;
    }
    draw_list_row(i, i == s_home_sel, kHomeItems[i].num, kHomeItems[i].name, tag, 10, tag_col);
  }
  draw_bottom_bar(i18n::select, i18n::ready, theme::ACCENT, theme::TEXT_PRIMARY);
}

void handle_home(const input::RoutedEvent& ev) {
  if (ev.action == input::Action::NavUp) {
    s_home_sel = (s_home_sel + 4) % 5;
    mark_dirty(true);
  } else if (ev.action == input::Action::NavDown) {
    s_home_sel = (s_home_sel + 1) % 5;
    mark_dirty(true);
  } else if (ev.action == input::Action::Confirm) {
    navigate_to(kHomeItems[s_home_sel].target);
  } else if (ev.action == input::Action::Digit) {
    if (ev.digit >= 1 && ev.digit <= 5) {
      s_home_sel = ev.digit - 1;
      navigate_to(kHomeItems[s_home_sel].target);
    }
  }
}

int home_debug_sel() {
  return s_home_sel;
}

int help_page_count(bool from_input) {
  return from_input ? 3 : 2;
}

void render_help(int page, int sel_row, bool from_input) {
  const int total_pages = help_page_count(from_input);
  if (page < 0) page = 0;
  if (page >= total_pages) page = total_pages - 1;

  char page_badge[16];
  snprintf(page_badge, sizeof(page_badge), "%d/%d", page + 1, total_pages);
  draw_status_bar(i18n::help, page_badge);
  clear_content_area();

  auto entries = input::KeyRouter::help_entries(from_input);
  const input::HelpPage target_page =
      (page == 0) ? input::HelpPage::GlobalPage1
                  : ((page == 1) ? input::HelpPage::GlobalPage2 : input::HelpPage::InputFnPage3);

  int row = 0;
  for (const auto& e : entries) {
    if (e.page != target_page) continue;
    if (row >= theme::kMaxRows) break;
    draw_list_row(row, row == sel_row, nullptr, e.key_label, e.desc, 10);
    ++row;
  }
  for (; row < theme::kMaxRows; ++row) {
    draw_list_row(row, false, nullptr, "", "", 10);
  }

  draw_bottom_bar(i18n::help_page, i18n::help_close, theme::ACCENT, theme::TEXT_PRIMARY);
}

}  // namespace ui
