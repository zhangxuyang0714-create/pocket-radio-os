#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>
#include "board/tca8418_keys.h"

namespace input {

enum class Action : uint8_t {
  None = 0,
  WakeOnly,
  ToggleHelp,
  VolDown,
  VolUp,
  Back,
  PlayPause,
  Confirm,
  NavUp,
  NavDown,
  NavLeft,
  NavRight,
  Digit,          // digit 0..9
  TextChar,       // text_char != 0
  TextBackspace,  // Fn+Del in text input
};

enum class HelpPage : uint8_t {
  None = 0,
  GlobalPage1 = 1,
  GlobalPage2 = 2,
  InputFnPage3 = 3,
};

enum class BindScope : uint8_t {
  Global = 0,           // Matches physical key without Fn (or H regardless of Aa)
  GlobalAllowFnArrow,   // Matches physical key with or without Fn (outside text input)
  TextInputFn,          // Matches physical key WITH Fn in text input mode
};

struct KeyBinding {
  uint8_t row;
  uint8_t col;
  BindScope scope;
  Action action;
  uint8_t digit;        // 0..9 when action == Digit
  bool repeatable;
  HelpPage help_page;   // Non-None entries populate H help screen
  const char* help_key;
  const char* help_desc;
};

struct HelpEntry {
  HelpPage page;
  const char* key_label;
  const char* desc;
};

struct RoutedEvent {
  Action action = Action::None;
  uint8_t digit = 0;
  char text_char = 0;
  bool woke_screen = false;
};

class KeyRouter {
 public:
  static RoutedEvent route(const keys::RawKeyEvent& ev,
                           bool screen_on,
                           bool in_help,
                           bool in_text_input);

  static std::vector<HelpEntry> help_entries(bool include_input_page);
};

}  // namespace input
