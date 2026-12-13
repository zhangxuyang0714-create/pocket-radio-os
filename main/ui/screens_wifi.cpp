#include "ui/ui_manager.h"

#include <M5Unified.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "board/tca8418_keys.h"
#include "esp_timer.h"
#include "net/wifi_manager.h"
#include "state/app_state.h"
#include "ui/font/zh_font.h"
#include "ui/i18n_zh.h"
#include "ui/theme.h"

namespace ui {

enum class WifiSubView : uint8_t {
  Main = 0,
  ScanList,
  TextInput,
  CharTable,
};

enum class InputTarget : uint8_t {
  Password = 0,
  HiddenSsid,
};

static WifiSubView s_view = WifiSubView::Main;
static WifiSubView s_input_return_view = WifiSubView::Main;
static InputTarget s_input_target = InputTarget::Password;
static int s_main_sel = 0;
static int s_scan_sel = 0;

static std::string s_pending_ssid;
static std::string s_edit_buf;
static bool s_show_pass = false;
static bool s_pending_discard = false;
static int64_t s_pending_discard_expire_ms = 0;
static int s_input_focus = 0;  // 0 = text box, 1 = action buttons
static int s_btn_idx = 0;      // 0 = connect/confirm, 1 = show/hide, 2 = char table
static int s_char_idx = 0;     // 0..94 (ASCII 0x20..0x7E)

static constexpr int kWifiMainCount = 10;
static constexpr int kAsciiCount = 95;  // 0x20..0x7E
static constexpr int kGridCols = 15;
static constexpr int kGridRows = 4;
static constexpr int kCharsPerPage = kGridCols * kGridRows;

static void scrub_string(std::string& s) {
  std::fill(s.begin(), s.end(), '\0');
  s.clear();
}

void wifi_screen_enter() {
  s_view = WifiSubView::Main;
  s_input_return_view = WifiSubView::Main;
  s_main_sel = 0;
  s_scan_sel = 0;
  s_pending_discard = false;
  s_pending_discard_expire_ms = 0;
  scrub_string(s_edit_buf);
  scrub_string(s_pending_ssid);
  net::refresh_rssi();
}

bool wifi_screen_in_text_input() {
  return s_view == WifiSubView::TextInput;
}

void wifi_screen_reset_buffers() {
  scrub_string(s_edit_buf);
  scrub_string(s_pending_ssid);
  s_pending_discard = false;
  s_pending_discard_expire_ms = 0;
  s_show_pass = false;
  keys::reset_caps_lock();
}

static void start_text_input(InputTarget target,
                             const char* ssid,
                             WifiSubView return_view = WifiSubView::Main) {
  s_input_target = target;
  s_input_return_view = return_view;
  s_pending_ssid = ssid ? ssid : "";
  scrub_string(s_edit_buf);
  s_show_pass = (target == InputTarget::HiddenSsid);
  s_pending_discard = false;
  s_pending_discard_expire_ms = 0;
  s_input_focus = 0;
  s_btn_idx = 0;
  keys::reset_caps_lock();
  s_view = WifiSubView::TextInput;
  mark_dirty(true);
}

static const char* wifi_status_text(const net::WifiSnapshot& w) {
  if (!w.enabled) return i18n::wifi_off;
  if (w.status == net::WifiStatus::ConnectedIp) return i18n::wifi_connected;
  if (w.status == net::WifiStatus::Connecting) return i18n::connecting;
  return i18n::wifi_disconnected;
}

static void render_wifi_main() {
  static const char* const kLabels[kWifiMainCount] = {
      i18n::wifi_switch,
      i18n::wifi_current,
      i18n::wifi_status,
      i18n::wifi_signal,
      i18n::wifi_ip,
      i18n::wifi_scan,
      i18n::wifi_hidden,
      i18n::wifi_reconnect,
      i18n::wifi_disconnect,
      i18n::wifi_forget,
  };

  const auto w = net::snapshot();
  const int page = s_main_sel / theme::kMaxRows;
  const int total_pages = (kWifiMainCount + theme::kMaxRows - 1) / theme::kMaxRows;
  char badge[32];
  snprintf(badge, sizeof(badge), "%d/%d", page + 1, total_pages);
  draw_status_bar(i18n::wifi, badge);
  clear_content_area();

  const int base = page * theme::kMaxRows;
  for (int i = 0; i < theme::kMaxRows; ++i) {
    int idx = base + i;
    if (idx >= kWifiMainCount) {
      draw_list_row(i, false, nullptr, "", "", 10);
      continue;
    }
    char vbuf[48]{};
    const char* val = i18n::sd_none_dash;
    uint16_t rcol = 0;
    switch (idx) {
      case 0:
        val = w.enabled ? i18n::on : i18n::off;
        rcol = w.enabled ? theme::ACCENT : theme::TEXT_MUTED;
        break;
      case 1:
        val = w.current_ssid.empty() ? i18n::wifi_disconnected : w.current_ssid.c_str();
        break;
      case 2:
        val = wifi_status_text(w);
        if (w.status == net::WifiStatus::ConnectedIp) rcol = theme::ACCENT;
        break;
      case 3:
        if (w.status == net::WifiStatus::ConnectedIp) {
          snprintf(vbuf, sizeof(vbuf), "%d dBm", static_cast<int>(w.rssi));
          val = vbuf;
        }
        break;
      case 4:
        val = w.ip_str.empty() ? i18n::sd_none_dash : w.ip_str.c_str();
        break;
      case 5:
        val = i18n::confirm_enter;
        break;
      case 6:
        val = i18n::wifi_manual_ssid;
        break;
      case 7:
      case 8:
      case 9:
        val = i18n::confirm_exec;
        break;
    }
    draw_list_row(i, idx == s_main_sel, nullptr, kLabels[idx], val, 10, rcol);
  }

  draw_bottom_bar(i18n::up_down, i18n::back, theme::ACCENT, theme::TEXT_MUTED);
}

static void render_wifi_scan() {
  const auto w = net::snapshot();
  auto aps = net::scan_results();
  const int count = static_cast<int>(aps.size());
  const int page = (count > 0) ? (s_scan_sel / theme::kMaxRows) : 0;
  const int total_pages = std::max(1, (count + theme::kMaxRows - 1) / theme::kMaxRows);

  char badge[32];
  snprintf(badge, sizeof(badge), "%d/%d", page + 1, total_pages);
  draw_status_bar(i18n::wifi_scan_list, badge);
  clear_content_area();

  if (w.scanning) {
    zhfont::draw(M5.Display, 120, 58, i18n::wifi_scanning, zhfont::Size::S16,
                 theme::ACCENT, theme::BG, zhfont::Align::Center);
    draw_bottom_bar(i18n::wifi_scanning, i18n::back, theme::ACCENT, theme::TEXT_MUTED);
    return;
  }

  if (count == 0) {
    zhfont::draw(M5.Display, 120, 58, i18n::wifi_no_ap, zhfont::Size::S16,
                 theme::TEXT_MUTED, theme::BG, zhfont::Align::Center);
    draw_bottom_bar(i18n::retry, i18n::back, theme::ACCENT, theme::TEXT_MUTED);
    return;
  }

  if (s_scan_sel >= count) s_scan_sel = count - 1;
  const int base = page * theme::kMaxRows;
  for (int i = 0; i < theme::kMaxRows; ++i) {
    int idx = base + i;
    if (idx < count) {
      char rbuf[32];
      const char* sec = (aps[idx].authmode == WIFI_AUTH_OPEN) ? i18n::wifi_auth_open : i18n::wifi_auth_sec;
      snprintf(rbuf, sizeof(rbuf), "%ddBm %s", static_cast<int>(aps[idx].rssi), sec);
      draw_list_row(i, idx == s_scan_sel, nullptr, aps[idx].ssid.c_str(), rbuf, 10);
    } else {
      draw_list_row(i, false, nullptr, "", "", 10);
    }
  }
  draw_bottom_bar(i18n::confirm, i18n::back, theme::ACCENT, theme::TEXT_MUTED);
}

static void render_text_input() {
  draw_status_bar(s_input_target == InputTarget::HiddenSsid ? i18n::wifi_hidden : i18n::wifi_password,
                  i18n::net_badge);
  clear_content_area();
  auto& d = M5.Display;

  // Header line y=24: title + modifier badge
  char title_buf[64];
  if (s_input_target == InputTarget::HiddenSsid) {
    snprintf(title_buf, sizeof(title_buf), "%s", i18n::wifi_input_ssid_title);
  } else {
    snprintf(title_buf, sizeof(title_buf), "%s %s", i18n::wifi_input_pass_title, s_pending_ssid.c_str());
  }
  zhfont::draw(d, 9, 24, title_buf, zhfont::Size::S12, theme::ACCENT, theme::BG, zhfont::Align::Left, 165);

  const auto m = keys::mod_state();
  const char* mod_badge = m.fn ? i18n::wifi_badge_fn
                               : ((m.aa ^ m.caps_lock) ? i18n::wifi_badge_aa_upper : i18n::wifi_badge_aa_lower);
  zhfont::draw(d, 231, 24, mod_badge, zhfont::Size::S12,
               m.fn ? theme::ACCENT : theme::TEXT_MUTED, theme::BG, zhfont::Align::Right, 55);

  // Input box y=40..58
  uint16_t box_border = (s_input_focus == 0) ? theme::ACCENT : theme::DIVIDER;
  d.fillRect(9, 40, 222, 19, theme::SEL_BG);
  d.drawRect(9, 40, 222, 19, box_border);

  std::string display_txt;
  if (s_show_pass || s_input_target == InputTarget::HiddenSsid) {
    display_txt = s_edit_buf;
  } else {
    display_txt.assign(s_edit_buf.size(), '*');
  }
  // Keep tail visible inside 206 px box
  while (!display_txt.empty() && zhfont::measure(display_txt.c_str(), zhfont::Size::S12) > 202) {
    display_txt.erase(0, 1);
  }
  display_txt.push_back('_');
  zhfont::draw(d, 13, 41, display_txt.c_str(), zhfont::Size::S12, theme::TEXT_PRIMARY, theme::SEL_BG,
               zhfont::Align::Left, 214);

  // Action buttons y=62..79
  const char* btns[3] = {
      (s_input_target == InputTarget::HiddenSsid) ? i18n::confirm : i18n::wifi_btn_connect,
      s_show_pass ? i18n::wifi_btn_hide : i18n::wifi_btn_show,
      i18n::wifi_btn_chars,
  };
  const int btn_x[3] = {9, 85, 161};
  const int btn_w = 70;
  for (int i = 0; i < 3; ++i) {
    bool active = (s_input_focus == 1 && s_btn_idx == i);
    uint16_t bbg = active ? theme::ACCENT : theme::SEL_BG;
    uint16_t bfg = active ? theme::BG : theme::TEXT_PRIMARY;
    d.fillRect(btn_x[i], 62, btn_w, 18, bbg);
    d.drawRect(btn_x[i], 62, btn_w, 18, active ? theme::ACCENT : theme::DIVIDER);
    zhfont::draw(d, btn_x[i] + btn_w / 2, 63, btns[i], zhfont::Size::S12, bfg, bbg,
                 zhfont::Align::Center, btn_w - 4);
  }

  // Rule hints y=82 and y=98 (SPEC_V2 4.2 requirement)
  zhfont::draw(d, 9, 82, i18n::wifi_rule_line1, zhfont::Size::S12, theme::TEXT_MUTED, theme::BG,
               zhfont::Align::Left, 222);
  zhfont::draw(d, 9, 98, i18n::wifi_rule_line2, zhfont::Size::S12, theme::TEXT_MUTED, theme::BG,
               zhfont::Align::Left, 222);

  draw_bottom_bar(i18n::confirm, i18n::back, theme::ACCENT, theme::TEXT_MUTED);
}

static void render_char_table() {
  const int page = s_char_idx / kCharsPerPage;
  const int total_pages = (kAsciiCount + kCharsPerPage - 1) / kCharsPerPage;
  char badge[32];
  snprintf(badge, sizeof(badge), "%d/%d", page + 1, total_pages);
  draw_status_bar(i18n::wifi_char_title, badge);
  clear_content_area();

  auto& d = M5.Display;
  // Top bar y=23: preview tail + selected ASCII code
  char cur_ch = static_cast<char>(0x20 + s_char_idx);
  char info_buf[48];
  snprintf(info_buf, sizeof(info_buf), "0x%02X [%c]", static_cast<unsigned>(cur_ch), cur_ch);
  zhfont::draw(d, 231, 23, info_buf, zhfont::Size::S12, theme::ACCENT, theme::BG, zhfont::Align::Right, 90);

  std::string tail;
  if (s_show_pass || s_input_target == InputTarget::HiddenSsid) {
    tail = s_edit_buf;
  } else {
    tail.assign(s_edit_buf.size(), '*');
  }
  if (tail.size() > 14) {
    tail = tail.substr(tail.size() - 14);
  }
  zhfont::draw(d, 9, 23, tail.c_str(), zhfont::Size::S12, theme::TEXT_PRIMARY, theme::BG,
               zhfont::Align::Left, 130);

  // 15x4 grid starting at x=9, y=38, cell 14x18
  const int base = page * kCharsPerPage;
  const int cell_w = 14;
  const int cell_h = 18;
  d.setFont(&fonts::Font0);
  d.setTextSize(1.0f);
  d.setTextDatum(lgfx::middle_center);

  for (int r = 0; r < kGridRows; ++r) {
    for (int c = 0; c < kGridCols; ++c) {
      int idx = base + r * kGridCols + c;
      if (idx >= kAsciiCount) break;
      int x = 9 + c * cell_w;
      int y = 39 + r * cell_h;
      bool sel = (idx == s_char_idx);
      uint16_t bg = sel ? theme::ACCENT : theme::SEL_BG;
      uint16_t fg = sel ? theme::BG : theme::TEXT_PRIMARY;
      d.fillRect(x, y, cell_w - 1, cell_h - 2, bg);
      char s[2] = {static_cast<char>(0x20 + idx), '\0'};
      d.setTextColor(fg, bg);
      d.drawString(s, x + (cell_w - 1) / 2, y + (cell_h - 2) / 2);
    }
  }

  draw_bottom_bar(i18n::wifi_char_hint, i18n::back, theme::ACCENT, theme::TEXT_MUTED);
}

void render_wifi() {
  switch (s_view) {
    case WifiSubView::Main:      render_wifi_main(); break;
    case WifiSubView::ScanList:  render_wifi_scan(); break;
    case WifiSubView::TextInput: render_text_input(); break;
    case WifiSubView::CharTable: render_char_table(); break;
  }
}

static void submit_text_input() {
  if (s_input_target == InputTarget::HiddenSsid) {
    if (s_edit_buf.empty()) {
      state::set_toast(i18n::wifi_ssid_empty, 1500, true);
      mark_dirty(true);
      return;
    }
    std::string chosen_ssid = s_edit_buf;
    start_text_input(InputTarget::Password, chosen_ssid.c_str(), s_input_return_view);
    return;
  }

  // Password submitted: connect & save to NVS, immediately clear edit buffer
  std::string ssid = s_pending_ssid;
  std::string pass = s_edit_buf;
  wifi_screen_reset_buffers();
  net::connect_with_credentials(ssid.c_str(), pass.c_str(), true);
  scrub_string(pass);
  state::set_toast(i18n::wifi_saved_connecting, 1600, false);
  s_view = WifiSubView::Main;
  s_main_sel = 2;
  mark_dirty(true);
}

static void handle_wifi_main(const input::RoutedEvent& ev) {
  if (ev.action == input::Action::Back) {
    go_back();
    return;
  }
  if (ev.action == input::Action::NavUp) {
    s_main_sel = (s_main_sel + kWifiMainCount - 1) % kWifiMainCount;
    mark_dirty(true);
    return;
  }
  if (ev.action == input::Action::NavDown) {
    s_main_sel = (s_main_sel + 1) % kWifiMainCount;
    mark_dirty(true);
    return;
  }

  const bool is_lr = (ev.action == input::Action::NavLeft || ev.action == input::Action::NavRight);
  const bool is_ok = (ev.action == input::Action::Confirm);
  if (s_main_sel == 0 && (is_lr || is_ok)) {
    const auto w = net::snapshot();
    net::set_enabled(!w.enabled);
    mark_dirty(true);
    return;
  }
  if (!is_ok) return;

  switch (s_main_sel) {
    case 5:  // Scan
      s_scan_sel = 0;
      s_view = WifiSubView::ScanList;
      net::start_scan();
      mark_dirty(true);
      break;
    case 6:  // Hidden SSID
      start_text_input(InputTarget::HiddenSsid, "");
      break;
    case 7:  // Reconnect
      if (!net::reconnect_saved()) {
        state::set_toast(i18n::not_configured, 1400, true);
      }
      mark_dirty(true);
      break;
    case 8:  // Disconnect
      net::disconnect();
      state::set_toast(i18n::wifi_disconnected_ok, 1400, false);
      mark_dirty(true);
      break;
    case 9:  // Forget
      net::forget_network();
      state::set_toast(i18n::wifi_forget_done, 1400, false);
      mark_dirty(true);
      break;
    default:
      break;
  }
}

static void handle_wifi_scan(const input::RoutedEvent& ev) {
  if (ev.action == input::Action::Back) {
    s_view = WifiSubView::Main;
    mark_dirty(true);
    return;
  }
  const auto w = net::snapshot();
  if (w.scanning) return;

  auto aps = net::scan_results();
  const int count = static_cast<int>(aps.size());
  if (count == 0) {
    if (ev.action == input::Action::Confirm) {
      net::start_scan();
      mark_dirty(true);
    }
    return;
  }

  if (ev.action == input::Action::NavUp) {
    s_scan_sel = (s_scan_sel + count - 1) % count;
    mark_dirty(true);
  } else if (ev.action == input::Action::NavDown) {
    s_scan_sel = (s_scan_sel + 1) % count;
    mark_dirty(true);
  } else if (ev.action == input::Action::Digit) {
    int slot = (ev.digit == 0) ? 9 : (ev.digit - 1);
    int page_base = (s_scan_sel / theme::kMaxRows) * theme::kMaxRows;
    int target = (slot < theme::kMaxRows) ? (page_base + slot) : slot;
    if (target < count) {
      s_scan_sel = target;
      mark_dirty(true);
    }
  } else if (ev.action == input::Action::Confirm) {
    const auto& ap = aps[s_scan_sel];
    if (ap.authmode == WIFI_AUTH_OPEN) {
      net::connect_with_credentials(ap.ssid.c_str(), "", true);
      state::set_toast(i18n::wifi_saved_connecting, 1600, false);
      s_view = WifiSubView::Main;
      s_main_sel = 2;
      mark_dirty(true);
    } else {
      start_text_input(InputTarget::Password, ap.ssid.c_str(), WifiSubView::ScanList);
    }
  }
}

static void handle_text_input(const input::RoutedEvent& ev) {
  if (ev.action == input::Action::Back) {
    const int64_t now = esp_timer_get_time() / 1000;
    if (s_pending_discard && now >= s_pending_discard_expire_ms) {
      s_pending_discard = false;
    }
    if (!s_edit_buf.empty() && !s_pending_discard) {
      s_pending_discard = true;
      s_pending_discard_expire_ms = now + 2500;
      state::set_toast(i18n::wifi_discard_prompt, 2000, true);
      mark_dirty(true);
      return;
    }
    const WifiSubView ret = s_input_return_view;
    wifi_screen_reset_buffers();
    s_view = ret;
    mark_dirty(true);
    return;
  }

  if (ev.action == input::Action::TextChar && ev.text_char != 0) {
    const size_t max_len = (s_input_target == InputTarget::HiddenSsid) ? 32 : 63;
    if (s_edit_buf.size() < max_len) {
      s_edit_buf.push_back(ev.text_char);
      s_pending_discard = false;
      mark_dirty(true);
    }
    return;
  }

  if (ev.action == input::Action::TextBackspace) {
    if (!s_edit_buf.empty()) {
      s_edit_buf.pop_back();
      s_pending_discard = false;
      mark_dirty(true);
    }
    return;
  }

  if (ev.action == input::Action::NavDown) {
    s_input_focus = 1;
    mark_dirty(true);
  } else if (ev.action == input::Action::NavUp) {
    s_input_focus = 0;
    mark_dirty(true);
  } else if (ev.action == input::Action::NavLeft && s_input_focus == 1) {
    s_btn_idx = (s_btn_idx + 2) % 3;
    mark_dirty(true);
  } else if (ev.action == input::Action::NavRight && s_input_focus == 1) {
    s_btn_idx = (s_btn_idx + 1) % 3;
    mark_dirty(true);
  } else if (ev.action == input::Action::Confirm) {
    if (s_input_focus == 0 || s_btn_idx == 0) {
      submit_text_input();
    } else if (s_btn_idx == 1) {
      s_show_pass = !s_show_pass;
      mark_dirty(true);
    } else if (s_btn_idx == 2) {
      s_view = WifiSubView::CharTable;
      mark_dirty(true);
    }
  }
}

static void handle_char_table(const input::RoutedEvent& ev) {
  if (ev.action == input::Action::Back) {
    s_view = WifiSubView::TextInput;
    mark_dirty(true);
    return;
  }
  if (ev.action == input::Action::NavLeft) {
    s_char_idx = (s_char_idx + kAsciiCount - 1) % kAsciiCount;
    mark_dirty(true);
  } else if (ev.action == input::Action::NavRight) {
    s_char_idx = (s_char_idx + 1) % kAsciiCount;
    mark_dirty(true);
  } else if (ev.action == input::Action::NavUp) {
    s_char_idx = (s_char_idx >= kGridCols) ? (s_char_idx - kGridCols) : (kAsciiCount - 1);
    mark_dirty(true);
  } else if (ev.action == input::Action::NavDown) {
    s_char_idx = (s_char_idx + kGridCols < kAsciiCount) ? (s_char_idx + kGridCols) : 0;
    mark_dirty(true);
  } else if (ev.action == input::Action::Confirm) {
    const size_t max_len = (s_input_target == InputTarget::HiddenSsid) ? 32 : 63;
    if (s_edit_buf.size() < max_len) {
      s_edit_buf.push_back(static_cast<char>(0x20 + s_char_idx));
      s_pending_discard = false;
      state::set_toast(i18n::wifi_char_inserted, 900, false);
      mark_dirty(true);
    }
  }
}

void handle_wifi(const input::RoutedEvent& ev) {
  switch (s_view) {
    case WifiSubView::Main:      handle_wifi_main(ev); break;
    case WifiSubView::ScanList:  handle_wifi_scan(ev); break;
    case WifiSubView::TextInput: handle_text_input(ev); break;
    case WifiSubView::CharTable: handle_char_table(ev); break;
  }
}

int wifi_debug_subview() {
  return static_cast<int>(s_view);
}

int wifi_debug_edit_len() {
  return static_cast<int>(s_edit_buf.size());
}

}  // namespace ui
