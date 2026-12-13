#pragma once

#include <cstdint>

namespace keys {

static constexpr int kRows = 4;
static constexpr int kCols = 14;

// Physical positions of special/modifier keys
enum : uint8_t {
  R_BACKSPACE = 0, C_BACKSPACE = 13,
  R_MINUS     = 0, C_MINUS     = 11,
  R_EQUAL     = 0, C_EQUAL     = 12,
  R_TAB       = 1, C_TAB       = 0,
  R_FN        = 2, C_FN        = 0,
  R_AA        = 2, C_AA        = 1,
  R_H         = 2, C_H         = 7,
  R_SEMICOLON = 2, C_SEMICOLON = 11,  // Orange Up
  R_ENTER     = 2, C_ENTER     = 13,  // OK
  R_CTRL      = 3, C_CTRL      = 0,
  R_OPT       = 3, C_OPT       = 1,
  R_ALT       = 3, C_ALT       = 2,
  R_COMMA     = 3, C_COMMA     = 10,  // Orange Left
  R_DOT       = 3, C_DOT       = 11,  // Orange Down
  R_SLASH     = 3, C_SLASH     = 12,  // Orange Right
  R_SPACE     = 3, C_SPACE     = 13,
};

struct RawKeyEvent {
  uint8_t raw_byte = 0;   // TCA8418 KEY_EVENT_A byte (0x80|code down, code up)
  uint8_t code = 0;       // 1..68
  uint8_t row = 0;        // 0..3
  uint8_t col = 0;        // 0..13
  bool pressed = false;
  bool is_repeat = false;
  bool fn = false;
  bool aa = false;
  bool caps_lock = false;
  bool ctrl = false;
  bool opt = false;
  bool alt = false;
  int64_t timestamp_ms = 0;
};

struct ModState {
  bool fn = false;
  bool aa = false;
  bool caps_lock = false;
  bool ctrl = false;
  bool opt = false;
  bool alt = false;
};

using EventCallback = void (*)(const RawKeyEvent& ev);

bool begin();
bool is_ready();
void poll(EventCallback cb);

ModState mod_state();
void reset_caps_lock();

// Character lookup for physical (row, col). Returns 0 for non-printable/modifier keys.
char base_char(int row, int col);
char shifted_char(int row, int col);
const char* key_label(int row, int col);

}  // namespace keys
