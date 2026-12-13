#include "input/key_router.h"

#include "ui/i18n_zh.h"

namespace input {

// Unique KeyBinding table: drives BOTH action routing and the H shortcut help pages.
static const KeyBinding kKeyBindings[] = {
    // --- Help Page 1 (Global core keys) ---
    {keys::R_H, keys::C_H, BindScope::Global, Action::ToggleHelp, 0, false,
     HelpPage::GlobalPage1, i18n::help_key_h, i18n::help_toggle_desc},

    {keys::R_MINUS, keys::C_MINUS, BindScope::Global, Action::VolDown, 0, true,
     HelpPage::GlobalPage1, i18n::help_key_minus, i18n::vol_down},

    {keys::R_EQUAL, keys::C_EQUAL, BindScope::Global, Action::VolUp, 0, true,
     HelpPage::GlobalPage1, i18n::help_key_eq, i18n::vol_up},

    {keys::R_BACKSPACE, keys::C_BACKSPACE, BindScope::Global, Action::Back, 0, false,
     HelpPage::GlobalPage1, i18n::help_key_del, i18n::back},

    {keys::R_SPACE, keys::C_SPACE, BindScope::Global, Action::PlayPause, 0, false,
     HelpPage::GlobalPage1, i18n::help_key_space, i18n::play_pause},

    // --- Help Page 2 (Confirm, Navigation, Digits) ---
    {keys::R_ENTER, keys::C_ENTER, BindScope::Global, Action::Confirm, 0, false,
     HelpPage::GlobalPage2, i18n::help_key_ok, i18n::help_ok_desc},

    {keys::R_SEMICOLON, keys::C_SEMICOLON, BindScope::GlobalAllowFnArrow, Action::NavUp, 0, true,
     HelpPage::GlobalPage2, i18n::help_key_ud, i18n::up_down},
    {keys::R_DOT, keys::C_DOT, BindScope::GlobalAllowFnArrow, Action::NavDown, 0, true,
     HelpPage::None, nullptr, nullptr},

    {keys::R_COMMA, keys::C_COMMA, BindScope::GlobalAllowFnArrow, Action::NavLeft, 0, true,
     HelpPage::GlobalPage2, i18n::help_key_lr, i18n::left_right},
    {keys::R_SLASH, keys::C_SLASH, BindScope::GlobalAllowFnArrow, Action::NavRight, 0, true,
     HelpPage::None, nullptr, nullptr},

    // Digits 1..9, 0 (row 0, col 1..10) — grouped as 1-5 & 1-0 in Help Page 2
    {0, 1, BindScope::Global, Action::Digit, 1, false,
     HelpPage::GlobalPage2, i18n::help_key_1_5, i18n::help_home_num_desc},
    {0, 2, BindScope::Global, Action::Digit, 2, false, HelpPage::None, nullptr, nullptr},
    {0, 3, BindScope::Global, Action::Digit, 3, false, HelpPage::None, nullptr, nullptr},
    {0, 4, BindScope::Global, Action::Digit, 4, false, HelpPage::None, nullptr, nullptr},
    {0, 5, BindScope::Global, Action::Digit, 5, false, HelpPage::None, nullptr, nullptr},
    {0, 6, BindScope::Global, Action::Digit, 6, false,
     HelpPage::GlobalPage2, i18n::help_key_1_0, i18n::help_slot_num_desc},
    {0, 7, BindScope::Global, Action::Digit, 7, false, HelpPage::None, nullptr, nullptr},
    {0, 8, BindScope::Global, Action::Digit, 8, false, HelpPage::None, nullptr, nullptr},
    {0, 9, BindScope::Global, Action::Digit, 9, false, HelpPage::None, nullptr, nullptr},
    {0, 10, BindScope::Global, Action::Digit, 0, false, HelpPage::None, nullptr, nullptr},

    // --- Help Page 3 (Text / Wi-Fi password input Fn rules) ---
    {keys::R_H, keys::C_H, BindScope::TextInputFn, Action::TextChar, 0, false,
     HelpPage::InputFnPage3, i18n::help_fn_h_key, i18n::help_fn_h_desc},
    {keys::R_MINUS, keys::C_MINUS, BindScope::TextInputFn, Action::TextChar, 0, false,
     HelpPage::InputFnPage3, i18n::help_fn_me_key, i18n::help_fn_me_desc},
    {keys::R_EQUAL, keys::C_EQUAL, BindScope::TextInputFn, Action::TextChar, 0, false,
     HelpPage::None, nullptr, nullptr},
    {keys::R_SPACE, keys::C_SPACE, BindScope::TextInputFn, Action::TextChar, 0, false,
     HelpPage::InputFnPage3, i18n::help_fn_sp_key, i18n::help_fn_sp_desc},
    {keys::R_BACKSPACE, keys::C_BACKSPACE, BindScope::TextInputFn, Action::TextBackspace, 0, false,
     HelpPage::InputFnPage3, i18n::help_fn_del_key, i18n::help_fn_del_desc},
    {keys::R_SEMICOLON, keys::C_SEMICOLON, BindScope::TextInputFn, Action::TextChar, 0, false,
     HelpPage::InputFnPage3, i18n::help_fn_sym_key, i18n::help_fn_sym_desc},
    {keys::R_COMMA, keys::C_COMMA, BindScope::TextInputFn, Action::TextChar, 0, false,
     HelpPage::None, nullptr, nullptr},
    {keys::R_DOT, keys::C_DOT, BindScope::TextInputFn, Action::TextChar, 0, false,
     HelpPage::None, nullptr, nullptr},
    {keys::R_SLASH, keys::C_SLASH, BindScope::TextInputFn, Action::TextChar, 0, false,
     HelpPage::None, nullptr, nullptr},
};

static bool is_modifier_pos(uint8_t r, uint8_t c) {
  return (r == keys::R_FN && c == keys::C_FN) ||
         (r == keys::R_AA && c == keys::C_AA) ||
         (r == keys::R_CTRL && c == keys::C_CTRL) ||
         (r == keys::R_OPT && c == keys::C_OPT) ||
         (r == keys::R_ALT && c == keys::C_ALT);
}

static char resolve_fn_input_char(const keys::RawKeyEvent& ev) {
  if (ev.row == keys::R_H && ev.col == keys::C_H) {
    bool upper = ev.aa ^ ev.caps_lock;
    return upper ? 'H' : 'h';
  }
  if (ev.row == keys::R_MINUS && ev.col == keys::C_MINUS) return ev.aa ? '_' : '-';
  if (ev.row == keys::R_EQUAL && ev.col == keys::C_EQUAL) return ev.aa ? '+' : '=';
  if (ev.row == keys::R_SPACE && ev.col == keys::C_SPACE) return ' ';
  if (ev.row == keys::R_SEMICOLON && ev.col == keys::C_SEMICOLON) return ev.aa ? ':' : ';';
  if (ev.row == keys::R_COMMA && ev.col == keys::C_COMMA) return ev.aa ? '<' : ',';
  if (ev.row == keys::R_DOT && ev.col == keys::C_DOT) return ev.aa ? '>' : '.';
  if (ev.row == keys::R_SLASH && ev.col == keys::C_SLASH) return ev.aa ? '?' : '/';
  return 0;
}

static const KeyBinding* find_global_binding(const keys::RawKeyEvent& ev, bool in_text_input) {
  for (const auto& b : kKeyBindings) {
    if (b.row != ev.row || b.col != ev.col) continue;
    if (b.scope == BindScope::TextInputFn) continue;
    if (ev.is_repeat && !b.repeatable) continue;

    if (b.scope == BindScope::GlobalAllowFnArrow) {
      // Outside text input: accept both bare arrow and Fn+arrow (once per press)
      // Inside text input: only bare arrow acts as navigation; Fn+arrow inputs punctuation
      if (in_text_input && ev.fn) continue;
      return &b;
    }

    if (b.scope == BindScope::Global) {
      if (ev.fn) continue;
      // In text input mode, digits 0-9 are text characters rather than slot shortcuts
      if (in_text_input && b.action == Action::Digit) continue;
      return &b;
    }
  }
  return nullptr;
}

static const KeyBinding* find_input_fn_binding(const keys::RawKeyEvent& ev) {
  if (!ev.fn) return nullptr;
  for (const auto& b : kKeyBindings) {
    if (b.scope != BindScope::TextInputFn) continue;
    if (b.row == ev.row && b.col == ev.col) return &b;
  }
  return nullptr;
}

RoutedEvent KeyRouter::route(const keys::RawKeyEvent& ev,
                             bool screen_on,
                             bool in_help,
                             bool in_text_input) {
  RoutedEvent out{};
  if (!ev.pressed) return out;
  if (is_modifier_pos(ev.row, ev.col)) {
    if (!screen_on && !ev.is_repeat) {
      out.action = Action::WakeOnly;
      out.woke_screen = true;
    }
    return out;
  }

  // Wakeup rule when screen is off (SPEC_V2 4.2)
  if (!screen_on) {
    if (ev.is_repeat) return out;
    out.woke_screen = true;
    const KeyBinding* gb = find_global_binding(ev, false);
    if (gb && (gb->action == Action::ToggleHelp ||
               gb->action == Action::VolDown ||
               gb->action == Action::VolUp)) {
      out.action = gb->action;
      return out;
    }
    out.action = Action::WakeOnly;
    return out;
  }

  // Text / Wi-Fi password input mode (when Help overlay is not covering it)
  if (in_text_input && !in_help) {
    if (ev.fn) {
      const KeyBinding* fb = find_input_fn_binding(ev);
      if (fb) {
        out.action = fb->action;
        if (fb->action == Action::TextChar) {
          out.text_char = resolve_fn_input_char(ev);
        }
        return out;
      }
      return out;
    }

    // Standalone H, -, =, Backspace, Space, Enter, and ; , . / retain global semantics
    const KeyBinding* gb = find_global_binding(ev, true);
    if (gb) {
      out.action = gb->action;
      out.digit = gb->digit;
      return out;
    }

    // Ordinary letters, digits, and non-reserved symbols type directly
    if (!ev.is_repeat) {
      char base = keys::base_char(ev.row, ev.col);
      if (base != 0) {
        bool is_alpha = (base >= 'a' && base <= 'z');
        char ch = base;
        if (is_alpha) {
          ch = (ev.aa ^ ev.caps_lock) ? keys::shifted_char(ev.row, ev.col) : base;
        } else if (ev.aa) {
          ch = keys::shifted_char(ev.row, ev.col);
        }
        if (ch != 0) {
          out.action = Action::TextChar;
          out.text_char = ch;
        }
      }
    }
    return out;
  }

  // Normal / Help global routing
  const KeyBinding* gb = find_global_binding(ev, false);
  if (gb) {
    out.action = gb->action;
    out.digit = gb->digit;
  }
  return out;
}

std::vector<HelpEntry> KeyRouter::help_entries(bool include_input_page) {
  std::vector<HelpEntry> entries;
  for (const auto& b : kKeyBindings) {
    if (b.help_page == HelpPage::None || !b.help_key || !b.help_desc) continue;
    if (b.help_page == HelpPage::InputFnPage3 && !include_input_page) continue;
    entries.push_back(HelpEntry{b.help_page, b.help_key, b.help_desc});
  }
  return entries;
}

}  // namespace input
