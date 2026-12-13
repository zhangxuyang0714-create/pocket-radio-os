#include <cassert>
#include <cstdio>

#include "board/key_tables.h"
#include "board/tca8418_keys.h"
#include "input/key_router.h"

namespace keys {
char base_char(int row, int col) { return lookup_base_char(row, col); }
char shifted_char(int row, int col) { return lookup_shifted_char(row, col); }
}  // namespace keys

using input::Action;
using input::HelpPage;
using input::KeyRouter;

static keys::RawKeyEvent make_ev(int row,
                                 int col,
                                 bool pressed = true,
                                 bool fn = false,
                                 bool aa = false,
                                 bool caps = false,
                                 bool repeat = false) {
  keys::RawKeyEvent ev{};
  ev.row = static_cast<uint8_t>(row);
  ev.col = static_cast<uint8_t>(col);
  ev.pressed = pressed;
  ev.fn = fn;
  ev.aa = aa;
  ev.caps_lock = caps;
  ev.is_repeat = repeat;
  return ev;
}

static Action expected_normal_action(int r, int c, uint8_t& out_digit) {
  out_digit = 0;
  if (r == keys::R_H && c == keys::C_H) return Action::ToggleHelp;
  if (r == keys::R_MINUS && c == keys::C_MINUS) return Action::VolDown;
  if (r == keys::R_EQUAL && c == keys::C_EQUAL) return Action::VolUp;
  if (r == keys::R_BACKSPACE && c == keys::C_BACKSPACE) return Action::Back;
  if (r == keys::R_SPACE && c == keys::C_SPACE) return Action::PlayPause;
  if (r == keys::R_ENTER && c == keys::C_ENTER) return Action::Confirm;
  if (r == keys::R_SEMICOLON && c == keys::C_SEMICOLON) return Action::NavUp;
  if (r == keys::R_DOT && c == keys::C_DOT) return Action::NavDown;
  if (r == keys::R_COMMA && c == keys::C_COMMA) return Action::NavLeft;
  if (r == keys::R_SLASH && c == keys::C_SLASH) return Action::NavRight;
  if (r == 0 && c >= 1 && c <= 10) {
    out_digit = static_cast<uint8_t>(c == 10 ? 0 : c);
    return Action::Digit;
  }
  return Action::None;
}

static bool is_arrow(int r, int c) {
  return (r == keys::R_SEMICOLON && c == keys::C_SEMICOLON) ||
         (r == keys::R_DOT && c == keys::C_DOT) ||
         (r == keys::R_COMMA && c == keys::C_COMMA) ||
         (r == keys::R_SLASH && c == keys::C_SLASH);
}

static bool is_repeatable_global(int r, int c) {
  return is_arrow(r, c) ||
         (r == keys::R_MINUS && c == keys::C_MINUS) ||
         (r == keys::R_EQUAL && c == keys::C_EQUAL);
}

static void test_all_56_keys_normal_mode() {
  for (int r = 0; r < keys::kRows; ++r) {
    for (int c = 0; c < keys::kCols; ++c) {
      uint8_t exp_d = 0;
      const Action exp_a = expected_normal_action(r, c, exp_d);
      const auto res = KeyRouter::route(make_ev(r, c, true, false, false), true, false, false);
      assert(res.action == exp_a);
      if (exp_a == Action::Digit) {
        assert(res.digit == exp_d);
      }

      // Release events always produce Action::None
      const auto rel = KeyRouter::route(make_ev(r, c, false, false, false), true, false, false);
      assert(rel.action == Action::None);

      // Fn + key in normal mode: only arrows work (GlobalAllowFnArrow); digits/OK/H/-/+ return None
      const auto fn_res = KeyRouter::route(make_ev(r, c, true, true, false), true, false, false);
      if (is_arrow(r, c)) {
        assert(fn_res.action == exp_a);
      } else {
        assert(fn_res.action == Action::None);
      }

      // Repeat filter: only - = ; , . / repeat
      const auto rep_res = KeyRouter::route(make_ev(r, c, true, false, false, false, true), true, false, false);
      if (is_repeatable_global(r, c)) {
        assert(rep_res.action == exp_a);
      } else {
        assert(rep_res.action == Action::None);
      }
    }
  }

  // Explicitly ensure forbidden legacy shortcuts (A/D/W/S/T, Fn+R/Fn+L/Fn+Space) stay disabled
  assert(KeyRouter::route(make_ev(2, 2), true, false, false).action == Action::None);  // A
  assert(KeyRouter::route(make_ev(2, 4), true, false, false).action == Action::None);  // D
  assert(KeyRouter::route(make_ev(1, 2), true, false, false).action == Action::None);  // W
  assert(KeyRouter::route(make_ev(2, 3), true, false, false).action == Action::None);  // S
  assert(KeyRouter::route(make_ev(1, 5), true, false, false).action == Action::None);  // T
  assert(KeyRouter::route(make_ev(1, 4, true, true), true, false, false).action == Action::None);  // Fn+R
  assert(KeyRouter::route(make_ev(2, 10, true, true), true, false, false).action == Action::None); // Fn+L
  assert(KeyRouter::route(make_ev(keys::R_SPACE, keys::C_SPACE, true, true), true, false, false).action == Action::None);
  printf("  [PASS] test_all_56_keys_normal_mode\n");
}

static void test_screen_off_wake_protocol() {
  for (int r = 0; r < keys::kRows; ++r) {
    for (int c = 0; c < keys::kCols; ++c) {
      const auto res = KeyRouter::route(make_ev(r, c, true), false, false, false);
      assert(res.woke_screen);
      if (r == keys::R_H && c == keys::C_H) {
        assert(res.action == Action::ToggleHelp);
      } else if (r == keys::R_MINUS && c == keys::C_MINUS) {
        assert(res.action == Action::VolDown);
      } else if (r == keys::R_EQUAL && c == keys::C_EQUAL) {
        assert(res.action == Action::VolUp);
      } else {
        assert(res.action == Action::WakeOnly);
      }

      // Repeats while screen off must not fire actions or double-wake
      const auto rep = KeyRouter::route(make_ev(r, c, true, false, false, false, true), false, false, false);
      assert(rep.action == Action::None);
    }
  }
  printf("  [PASS] test_screen_off_wake_protocol\n");
}

static void test_text_input_mode_and_modifiers() {
  // Digits in text input act as TextChar (not Digit), and Aa produces shifted symbols
  const char shifted_digits[10] = {'!', '@', '#', '$', '%', '^', '&', '*', '(', ')'};
  for (int c = 1; c <= 10; ++c) {
    const char exp_base = (c == 10) ? '0' : static_cast<char>('0' + c);
    const auto r1 = KeyRouter::route(make_ev(0, c, true, false, false), true, false, true);
    assert(r1.action == Action::TextChar && r1.text_char == exp_base);

    const auto r2 = KeyRouter::route(make_ev(0, c, true, false, true), true, false, true);
    assert(r2.action == Action::TextChar && r2.text_char == shifted_digits[c - 1]);
  }

  // Letters with Aa ^ CapsLock XOR
  const auto a_low = KeyRouter::route(make_ev(2, 2, true, false, false, false), true, false, true);
  assert(a_low.action == Action::TextChar && a_low.text_char == 'a');
  const auto a_aa = KeyRouter::route(make_ev(2, 2, true, false, true, false), true, false, true);
  assert(a_aa.action == Action::TextChar && a_aa.text_char == 'A');
  const auto a_caps = KeyRouter::route(make_ev(2, 2, true, false, false, true), true, false, true);
  assert(a_caps.action == Action::TextChar && a_caps.text_char == 'A');
  const auto a_both = KeyRouter::route(make_ev(2, 2, true, false, true, true), true, false, true);
  assert(a_both.action == Action::TextChar && a_both.text_char == 'a');

  // Bare global keys keep global semantics in TextInput mode
  assert(KeyRouter::route(make_ev(keys::R_H, keys::C_H), true, false, true).action == Action::ToggleHelp);
  assert(KeyRouter::route(make_ev(keys::R_MINUS, keys::C_MINUS), true, false, true).action == Action::VolDown);
  assert(KeyRouter::route(make_ev(keys::R_EQUAL, keys::C_EQUAL), true, false, true).action == Action::VolUp);
  assert(KeyRouter::route(make_ev(keys::R_BACKSPACE, keys::C_BACKSPACE), true, false, true).action == Action::Back);
  assert(KeyRouter::route(make_ev(keys::R_SPACE, keys::C_SPACE), true, false, true).action == Action::PlayPause);
  assert(KeyRouter::route(make_ev(keys::R_ENTER, keys::C_ENTER), true, false, true).action == Action::Confirm);
  assert(KeyRouter::route(make_ev(keys::R_SEMICOLON, keys::C_SEMICOLON), true, false, true).action == Action::NavUp);
  assert(KeyRouter::route(make_ev(keys::R_DOT, keys::C_DOT), true, false, true).action == Action::NavDown);
  assert(KeyRouter::route(make_ev(keys::R_COMMA, keys::C_COMMA), true, false, true).action == Action::NavLeft);
  assert(KeyRouter::route(make_ev(keys::R_SLASH, keys::C_SLASH), true, false, true).action == Action::NavRight);

  // Fn+physical reserved keys in TextInput mode (including Aa shifted variants!)
  auto fn_h = KeyRouter::route(make_ev(keys::R_H, keys::C_H, true, true, false, false), true, false, true);
  assert(fn_h.action == Action::TextChar && fn_h.text_char == 'h');
  auto fn_H = KeyRouter::route(make_ev(keys::R_H, keys::C_H, true, true, true, false), true, false, true);
  assert(fn_H.action == Action::TextChar && fn_H.text_char == 'H');

  auto fn_minus = KeyRouter::route(make_ev(keys::R_MINUS, keys::C_MINUS, true, true, false), true, false, true);
  assert(fn_minus.action == Action::TextChar && fn_minus.text_char == '-');
  auto fn_under = KeyRouter::route(make_ev(keys::R_MINUS, keys::C_MINUS, true, true, true), true, false, true);
  assert(fn_under.action == Action::TextChar && fn_under.text_char == '_');

  auto fn_eq = KeyRouter::route(make_ev(keys::R_EQUAL, keys::C_EQUAL, true, true, false), true, false, true);
  assert(fn_eq.action == Action::TextChar && fn_eq.text_char == '=');
  auto fn_plus = KeyRouter::route(make_ev(keys::R_EQUAL, keys::C_EQUAL, true, true, true), true, false, true);
  assert(fn_plus.action == Action::TextChar && fn_plus.text_char == '+');

  auto fn_sp = KeyRouter::route(make_ev(keys::R_SPACE, keys::C_SPACE, true, true, false), true, false, true);
  assert(fn_sp.action == Action::TextChar && fn_sp.text_char == ' ');

  auto fn_del = KeyRouter::route(make_ev(keys::R_BACKSPACE, keys::C_BACKSPACE, true, true, false), true, false, true);
  assert(fn_del.action == Action::TextBackspace);

  assert(KeyRouter::route(make_ev(keys::R_SEMICOLON, keys::C_SEMICOLON, true, true, false), true, false, true).text_char == ';');
  assert(KeyRouter::route(make_ev(keys::R_SEMICOLON, keys::C_SEMICOLON, true, true, true), true, false, true).text_char == ':');
  assert(KeyRouter::route(make_ev(keys::R_COMMA, keys::C_COMMA, true, true, false), true, false, true).text_char == ',');
  assert(KeyRouter::route(make_ev(keys::R_COMMA, keys::C_COMMA, true, true, true), true, false, true).text_char == '<');
  assert(KeyRouter::route(make_ev(keys::R_DOT, keys::C_DOT, true, true, false), true, false, true).text_char == '.');
  assert(KeyRouter::route(make_ev(keys::R_DOT, keys::C_DOT, true, true, true), true, false, true).text_char == '>');
  assert(KeyRouter::route(make_ev(keys::R_SLASH, keys::C_SLASH, true, true, false), true, false, true).text_char == '/');
  assert(KeyRouter::route(make_ev(keys::R_SLASH, keys::C_SLASH, true, true, true), true, false, true).text_char == '?');

  // When Help overlay covers TextInput, Fn+Del / typing do NOT alter text buffer
  assert(KeyRouter::route(make_ev(keys::R_BACKSPACE, keys::C_BACKSPACE, true, true), true, true, true).action == Action::None);
  assert(KeyRouter::route(make_ev(2, 2), true, true, true).action == Action::None);
  printf("  [PASS] test_text_input_mode_and_modifiers\n");
}

static void test_help_entries() {
  const auto global_only = KeyRouter::help_entries(false);
  const auto with_input = KeyRouter::help_entries(true);
  int p1 = 0, p2 = 0, p3 = 0;
  for (const auto& e : with_input) {
    if (e.page == HelpPage::GlobalPage1) ++p1;
    else if (e.page == HelpPage::GlobalPage2) ++p2;
    else if (e.page == HelpPage::InputFnPage3) ++p3;
  }
  assert(global_only.size() == 10);
  assert(with_input.size() == 15);
  assert(p1 == 5 && p2 == 5 && p3 == 5);
  printf("  [PASS] test_help_entries\n");
}

int main() {
  printf("Running Pocket Radio OS key_logic_host tests...\n");
  test_all_56_keys_normal_mode();
  test_screen_off_wake_protocol();
  test_text_input_mode_and_modifiers();
  test_help_entries();
  printf("ALL KEY_LOGIC_HOST TESTS PASSED (4/4)\n");
  return 0;
}
