#include "ui/ui_manager.h"

#include <M5Unified.h>
#include <algorithm>
#include <cstdio>
#include <string>

#include "state/app_state.h"
#include "storage/sd_manager.h"
#include "ui/font/zh_font.h"
#include "ui/i18n_zh.h"
#include "ui/theme.h"

namespace ui {

enum class SdSubView : uint8_t {
  Main = 0,
  CheckReport,
  InitStep1,
  InitStep2,
  InitResult,
};

static SdSubView s_sd_view = SdSubView::Main;
static int s_sd_sel = 0;  // 0..3 (page 1 info), 4..7 (page 2 actions)
static sd::CheckReport s_last_check{};
static bool s_init_ok = false;
static std::string s_init_detail;

static constexpr int kSdItems = 8;
static constexpr int kSdPerPage = 4;

void sd_screen_enter() {
  s_sd_view = SdSubView::Main;
  s_sd_sel = 0;
  sd::refresh_space();
}

static const char* mount_status_str(sd::MountStatus st) {
  switch (st) {
    case sd::MountStatus::Mounted:           return i18n::sd_mounted;
    case sd::MountStatus::NoCard:            return i18n::no_card;
    case sd::MountStatus::CommFailed:        return i18n::sd_comm_fail;
    case sd::MountStatus::FsUnsupported:     return i18n::sd_fs_unsupported;
    case sd::MountStatus::ReadOnlyOrIoError: return i18n::sd_io_error;
    case sd::MountStatus::Unmounted:
    default:                                 return i18n::sd_unmounted;
  }
}

static const char* fs_type_str(sd::FsType t) {
  switch (t) {
    case sd::FsType::Fat12: return i18n::sd_fat12;
    case sd::FsType::Fat16: return i18n::sd_fat16;
    case sd::FsType::Fat32: return i18n::sd_fat32;
    case sd::FsType::ExFat: return i18n::sd_exfat;
    case sd::FsType::None:  return i18n::sd_none_dash;
    default:                return i18n::sd_unknown;
  }
}

static void format_bytes(uint64_t bytes, char* buf, size_t len) {
  if (bytes >= (1024ULL * 1024ULL * 1024ULL)) {
    double gib = static_cast<double>(bytes) / static_cast<double>(1024ULL * 1024ULL * 1024ULL);
    snprintf(buf, len, "%.2f GiB", gib);
  } else if (bytes >= (1024ULL * 1024ULL)) {
    double mib = static_cast<double>(bytes) / static_cast<double>(1024ULL * 1024ULL);
    snprintf(buf, len, "%.1f MiB", mib);
  } else {
    unsigned long long kib = (bytes + 512ULL) / 1024ULL;
    snprintf(buf, len, "%llu KiB", kib);
  }
}

static void render_sd_main() {
  const auto& info = sd::info();
  const int page = s_sd_sel / kSdPerPage;
  char badge[16];
  snprintf(badge, sizeof(badge), "%d/2", page + 1);
  draw_status_bar(i18n::sd_check_title, badge);
  clear_content_area();

  if (page == 0) {
    char total_buf[32]{};
    char uf_buf[48]{};
    const char* total_str = i18n::sd_none_dash;
    const char* uf_str = i18n::sd_none_dash;

    if (info.status == sd::MountStatus::Mounted && info.fs_total_bytes > 0) {
      format_bytes(info.fs_total_bytes, total_buf, sizeof(total_buf));
      total_str = total_buf;

      char u_buf[20], f_buf[20];
      format_bytes(info.fs_used_bytes, u_buf, sizeof(u_buf));
      format_bytes(info.fs_free_bytes, f_buf, sizeof(f_buf));
      snprintf(uf_buf, sizeof(uf_buf), "%s / %s", u_buf, f_buf);
      uf_str = uf_buf;
    } else if (info.card_detected && info.phys_bytes > 0) {
      format_bytes(info.phys_bytes, total_buf, sizeof(total_buf));
      total_str = total_buf;
    }

    uint16_t st_col = (info.status == sd::MountStatus::Mounted) ? theme::ACCENT : theme::REC_RED;
    draw_list_row(0, s_sd_sel == 0, nullptr, i18n::sd_status_label, mount_status_str(info.status), 10, st_col);
    draw_list_row(1, s_sd_sel == 1, nullptr, i18n::sd_type, fs_type_str(info.fs_type), 10);
    draw_list_row(2, s_sd_sel == 2, nullptr, i18n::sd_total, total_str, 10);
    draw_list_row(3, s_sd_sel == 3, nullptr, i18n::sd_used_free_label, uf_str, 10);

    // Usage progress bar at y=97 matching Pocket_Radio_OS_V2_UI.jpg
    auto& d = M5.Display;
    d.fillRect(10, 99, 220, 6, theme::DIVIDER);
    if (info.status == sd::MountStatus::Mounted && info.fs_total_bytes > 0) {
      uint64_t fill_w = (220ULL * info.fs_used_bytes) / info.fs_total_bytes;
      if (fill_w > 220) fill_w = 220;
      if (fill_w > 0) {
        d.fillRect(10, 99, static_cast<int>(fill_w), 6, theme::ACCENT);
      }
    }
    draw_bottom_bar(i18n::up_down, i18n::back, theme::ACCENT, theme::TEXT_MUTED);
  } else {
    draw_list_row(0, s_sd_sel == 4, nullptr, i18n::sd_detect, i18n::confirm_exec, 10);
    draw_list_row(1, s_sd_sel == 5, nullptr, i18n::sd_check,  i18n::confirm_exec, 10);
    draw_list_row(2, s_sd_sel == 6, nullptr, i18n::reload,    i18n::confirm_exec, 10);
    draw_list_row(3, s_sd_sel == 7, nullptr, i18n::sd_init,   i18n::danger_op, 10, theme::REC_RED);
    draw_list_row(4, false, nullptr, "", "", 10);
    draw_bottom_bar(i18n::confirm, i18n::back, theme::ACCENT, theme::TEXT_MUTED);
  }
}

static void render_check_report() {
  draw_status_bar(i18n::sd_check_result_title);
  clear_content_area();
  auto& d = M5.Display;

  zhfont::draw(d, 9, 28,
               s_last_check.ok ? i18n::sd_check_ok : i18n::sd_check_fail,
               zhfont::Size::S16,
               s_last_check.ok ? theme::ACCENT : theme::REC_RED, theme::BG);

  char line[64];
  snprintf(line, sizeof(line), "%s %s", i18n::sd_dirs_files, s_last_check.summary.c_str());
  zhfont::draw(d, 9, 54, line, zhfont::Size::S12, theme::TEXT_PRIMARY, theme::BG, zhfont::Align::Left, 222);

  zhfont::draw(d, 9, 76,
               s_last_check.rw_ok ? i18n::sd_rw_ok : i18n::sd_rw_fail,
               zhfont::Size::S12,
               s_last_check.rw_ok ? theme::TEXT_PRIMARY : theme::REC_RED, theme::BG, zhfont::Align::Left, 222);

  draw_bottom_bar(i18n::sd_press_del_back, i18n::back, theme::TEXT_MUTED, theme::TEXT_PRIMARY);
}

static void render_init_confirm(bool step2) {
  const auto& info = sd::info();
  draw_status_bar(i18n::sd_init_title);
  clear_content_area();
  auto& d = M5.Display;

  zhfont::draw(d, 9, 26, i18n::sd_init_warning, zhfont::Size::S12, theme::REC_RED, theme::BG,
               zhfont::Align::Left, 222);

  char cap_buf[32]{};
  if (info.card_detected && info.phys_bytes > 0) {
    format_bytes(info.phys_bytes, cap_buf, sizeof(cap_buf));
  } else {
    snprintf(cap_buf, sizeof(cap_buf), "%s", i18n::no_card);
  }

  char id_line[64];
  snprintf(id_line, sizeof(id_line), "%s %s  %s: %s",
           i18n::sd_card_name,
           info.card_detected ? info.cid_name : i18n::sd_none_dash,
           i18n::sd_phys_label,
           cap_buf);
  zhfont::draw(d, 9, 46, id_line, zhfont::Size::S12, theme::TEXT_PRIMARY, theme::BG,
               zhfont::Align::Left, 222);

  zhfont::draw(d, 9, 70,
               step2 ? i18n::sd_init_step2 : i18n::sd_init_step1,
               zhfont::Size::S12,
               step2 ? theme::REC_RED : theme::ACCENT, theme::BG, zhfont::Align::Left, 222);

  draw_bottom_bar(step2 ? i18n::sd_confirm : i18n::confirm, i18n::cancel,
                  theme::REC_RED, theme::TEXT_PRIMARY);
}

static void render_init_result() {
  draw_status_bar(i18n::sd_init_result_title);
  clear_content_area();
  auto& d = M5.Display;

  zhfont::draw(d, 9, 30,
               s_init_ok ? i18n::sd_init_done : i18n::sd_init_fail,
               zhfont::Size::S16,
               s_init_ok ? theme::ACCENT : theme::REC_RED, theme::BG);
  zhfont::draw(d, 9, 58, s_init_detail.c_str(), zhfont::Size::S12, theme::TEXT_PRIMARY, theme::BG,
               zhfont::Align::Left, 222);

  draw_bottom_bar(i18n::sd_press_del_back, i18n::back, theme::TEXT_MUTED, theme::TEXT_PRIMARY);
}

void render_sd() {
  switch (s_sd_view) {
    case SdSubView::Main:        render_sd_main(); break;
    case SdSubView::CheckReport: render_check_report(); break;
    case SdSubView::InitStep1:   render_init_confirm(false); break;
    case SdSubView::InitStep2:   render_init_confirm(true); break;
    case SdSubView::InitResult:  render_init_result(); break;
  }
}

void handle_sd(const input::RoutedEvent& ev) {
  if (s_sd_view != SdSubView::Main) {
    if (ev.action == input::Action::Back) {
      s_sd_view = SdSubView::Main;
      mark_dirty(true);
      return;
    }
    if (ev.action == input::Action::Confirm) {
      if (s_sd_view == SdSubView::InitStep1) {
        if (!sd::info().card_detected) {
          state::set_toast(i18n::no_card, 1400, true);
          s_sd_view = SdSubView::Main;
        } else {
          s_sd_view = SdSubView::InitStep2;
        }
        mark_dirty(true);
      } else if (s_sd_view == SdSubView::InitStep2) {
        state::set_toast(i18n::sd_init_running, 2000, false);
        draw_bottom_bar(i18n::sd_init_running, "", theme::ACCENT, theme::BG);
        s_init_ok = sd::initialize_dedicated_card(s_init_detail);
        state::clear_toast();
        s_sd_view = SdSubView::InitResult;
        mark_dirty(true);
      } else {
        s_sd_view = SdSubView::Main;
        mark_dirty(true);
      }
    }
    return;
  }

  if (ev.action == input::Action::Back) {
    go_back();
    return;
  }
  if (ev.action == input::Action::NavUp) {
    s_sd_sel = (s_sd_sel + kSdItems - 1) % kSdItems;
    mark_dirty(true);
  } else if (ev.action == input::Action::NavDown) {
    s_sd_sel = (s_sd_sel + 1) % kSdItems;
    mark_dirty(true);
  } else if (ev.action == input::Action::NavLeft || ev.action == input::Action::NavRight) {
    s_sd_sel = (s_sd_sel < kSdPerPage) ? 4 : 0;
    mark_dirty(true);
  } else if (ev.action == input::Action::Confirm) {
    switch (s_sd_sel) {
      case 4:  // Re-detect
        sd::detect_and_mount();
        s_sd_sel = 0;
        mark_dirty(true);
        break;
      case 5:  // Storage check
        if (!sd::is_mounted()) {
          state::set_toast(i18n::sd_unmounted, 1400, true);
        } else {
          s_last_check = sd::run_storage_check();
          s_sd_view = SdSubView::CheckReport;
        }
        mark_dirty(true);
        break;
      case 6: {  // Reload content
        auto r = sd::reload_content();
        state::set_toast(r.ok ? i18n::sd_reload_ok : i18n::sd_reload_fail, 1600, !r.ok);
        mark_dirty(true);
        break;
      }
      case 7:  // Initialize dedicated card (Step 1)
        if (!sd::info().card_detected) {
          sd::detect_and_mount();
        }
        s_sd_view = SdSubView::InitStep1;
        mark_dirty(true);
        break;
      default:
        break;
    }
  }
}

int sd_debug_subview() {
  return static_cast<int>(s_sd_view);
}

}  // namespace ui
