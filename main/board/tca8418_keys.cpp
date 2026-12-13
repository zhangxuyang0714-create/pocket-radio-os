#include "board/tca8418_keys.h"
#include "board/board.h"
#include "board/key_tables.h"

#include <M5Unified.h>
#include <cstring>
#include "esp_log.h"
#include "esp_timer.h"
#include "ui/i18n_zh.h"

namespace keys {

static const char* TAG = "tca8418";

static constexpr uint8_t kAddr = 0x34;
static constexpr uint32_t kFreq = 400000;
static constexpr uint8_t kRegCfg = 0x01;
static constexpr uint8_t kRegIntStat = 0x02;
static constexpr uint8_t kRegKeyLckEc = 0x03;
static constexpr uint8_t kRegKeyEventA = 0x04;
static constexpr uint8_t kRegKpGpio1 = 0x1D;
static constexpr uint8_t kRegKpGpio2 = 0x1E;
static constexpr uint8_t kRegKpGpio3 = 0x1F;

static constexpr int64_t kDebounceMs = 20;
static constexpr int64_t kRepeatDelayMs = 420;
static constexpr int64_t kRepeatIntervalMs = 90;

static const char* const kLabels[kRows][kCols] = {
    {"`", "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "-", "=", i18n::key_del},
    {i18n::key_tab, "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "[", "]", "\\"},
    {i18n::key_fn, i18n::key_aa, "A", "S", "D", "F", "G", "H", "J", "K", "L", ";↑", "'", i18n::key_ok},
    {i18n::key_ctrl, i18n::key_opt, i18n::key_alt, "Z", "X", "C", "V", "B", "N", "M", ",←", ".↓", "/→", i18n::key_space},
};

static bool s_ready = false;
static bool s_down[kRows][kCols]{};
static int64_t s_last_press_ms[kRows][kCols]{};
static bool s_caps_lock = false;
static bool s_aa_chord_used = false;

struct RepeatTracker {
  bool active = false;
  uint8_t row = 0;
  uint8_t col = 0;
  uint8_t code = 0;
  int64_t next_fire_ms = 0;
};
static RepeatTracker s_repeat{};

static int64_t now_ms() {
  return esp_timer_get_time() / 1000;
}

static bool is_repeatable_key(int r, int c) {
  return (r == R_MINUS && c == C_MINUS) ||
         (r == R_EQUAL && c == C_EQUAL) ||
         (r == R_SEMICOLON && c == C_SEMICOLON) ||
         (r == R_COMMA && c == C_COMMA) ||
         (r == R_DOT && c == C_DOT) ||
         (r == R_SLASH && c == C_SLASH);
}

static bool is_modifier(int r, int c) {
  return (r == R_FN && c == C_FN) ||
         (r == R_AA && c == C_AA) ||
         (r == R_CTRL && c == C_CTRL) ||
         (r == R_OPT && c == C_OPT) ||
         (r == R_ALT && c == C_ALT);
}

static void decode_phys(uint8_t code, int& row, int& col) {
  if (code == 0) {
    row = -1;
    col = -1;
    return;
  }
  int b = static_cast<int>(code) - 1;
  int tr = b / 10;
  int tc = b % 10;
  col = tr * 2 + (tc > 3 ? 1 : 0);
  row = tc % 4;
}

bool begin() {
  auto& i2c = M5.In_I2C;
  if (!i2c.scanID(kAddr, kFreq)) {
    ESP_LOGW(TAG, "TCA8418 not found at 0x%02X (SDA=%d SCL=%d)",
             kAddr, i2c.getSDA(), i2c.getSCL());
    s_ready = false;
    return false;
  }

  // Matrix 7 rows x 8 cols per M5Cardputer ADV schematic
  i2c.writeRegister8(kAddr, kRegKpGpio1, 0x7F, kFreq);
  i2c.writeRegister8(kAddr, kRegKpGpio2, 0xFF, kFreq);
  i2c.writeRegister8(kAddr, kRegKpGpio3, 0x00, kFreq);

  for (int i = 0; i < 16 && (i2c.readRegister8(kAddr, kRegKeyLckEc, kFreq) & 0x0F); ++i) {
    i2c.readRegister8(kAddr, kRegKeyEventA, kFreq);
  }
  i2c.writeRegister8(kAddr, kRegIntStat, 0x1F, kFreq);
  i2c.writeRegister8(kAddr, kRegCfg, 0x01 | 0x08, kFreq);

  memset(s_down, 0, sizeof(s_down));
  memset(s_last_press_ms, 0, sizeof(s_last_press_ms));
  s_repeat = {};
  s_caps_lock = false;
  s_aa_chord_used = false;
  s_ready = true;
  ESP_LOGI(TAG, "TCA8418 initialized at 0x%02X", kAddr);
  return true;
}

bool is_ready() {
  return s_ready;
}

ModState mod_state() {
  return ModState{
      .fn = s_down[R_FN][C_FN],
      .aa = s_down[R_AA][C_AA],
      .caps_lock = s_caps_lock,
      .ctrl = s_down[R_CTRL][C_CTRL],
      .opt = s_down[R_OPT][C_OPT],
      .alt = s_down[R_ALT][C_ALT],
  };
}

void reset_caps_lock() {
  s_caps_lock = false;
}

void poll(EventCallback cb) {
  if (!s_ready) return;

  auto& i2c = M5.In_I2C;
  const int64_t t_now = now_ms();
  uint8_t fifo[16]{};
  uint8_t fifo_n = 0;

  board::i2c_lock();
  uint8_t ec = i2c.readRegister8(kAddr, kRegKeyLckEc, kFreq) & 0x0F;
  if (ec > 15) ec = 15;
  while (ec--) {
    uint8_t raw = i2c.readRegister8(kAddr, kRegKeyEventA, kFreq);
    if (raw == 0) break;
    fifo[fifo_n++] = raw;
  }
  uint8_t st = i2c.readRegister8(kAddr, kRegIntStat, kFreq);
  if (st) {
    i2c.writeRegister8(kAddr, kRegIntStat, st, kFreq);
  }
  board::i2c_unlock();

  for (uint8_t fi = 0; fi < fifo_n; ++fi) {
    uint8_t raw = fifo[fi];

    uint8_t code = raw & 0x7F;
    bool pressed = (raw & 0x80) != 0;
    int r = -1, c = -1;
    decode_phys(code, r, c);
    if (r < 0 || r >= kRows || c < 0 || c >= kCols) continue;

    if (pressed) {
      if (t_now - s_last_press_ms[r][c] < kDebounceMs) {
        continue;
      }
      s_last_press_ms[r][c] = t_now;
      s_down[r][c] = true;

      if (r == R_AA && c == C_AA) {
        s_aa_chord_used = false;
      } else if (s_down[R_AA][C_AA] && !is_modifier(r, c)) {
        s_aa_chord_used = true;
      }

      if (is_repeatable_key(r, c)) {
        s_repeat.active = true;
        s_repeat.row = static_cast<uint8_t>(r);
        s_repeat.col = static_cast<uint8_t>(c);
        s_repeat.code = code;
        s_repeat.next_fire_ms = t_now + kRepeatDelayMs;
      } else if (!is_modifier(r, c)) {
        s_repeat.active = false;
      }
    } else {
      s_down[r][c] = false;
      if (r == R_AA && c == C_AA && !s_aa_chord_used) {
        s_caps_lock = !s_caps_lock;
      }
      if (s_repeat.active && s_repeat.row == r && s_repeat.col == c) {
        s_repeat.active = false;
      }
    }

    if (cb) {
      RawKeyEvent ev{};
      ev.raw_byte = raw;
      ev.code = code;
      ev.row = static_cast<uint8_t>(r);
      ev.col = static_cast<uint8_t>(c);
      ev.pressed = pressed;
      ev.is_repeat = false;
      ev.fn = s_down[R_FN][C_FN];
      ev.aa = s_down[R_AA][C_AA];
      ev.caps_lock = s_caps_lock;
      ev.ctrl = s_down[R_CTRL][C_CTRL];
      ev.opt = s_down[R_OPT][C_OPT];
      ev.alt = s_down[R_ALT][C_ALT];
      ev.timestamp_ms = t_now;
      cb(ev);
    }
  }

  // Firmware key repeat: only for volume (-/=) and directional (; , . /) keys
  if (s_repeat.active && s_down[s_repeat.row][s_repeat.col] && t_now >= s_repeat.next_fire_ms) {
    s_repeat.next_fire_ms = t_now + kRepeatIntervalMs;
    if (cb) {
      RawKeyEvent ev{};
      ev.raw_byte = static_cast<uint8_t>(0x80u | s_repeat.code);
      ev.code = s_repeat.code;
      ev.row = s_repeat.row;
      ev.col = s_repeat.col;
      ev.pressed = true;
      ev.is_repeat = true;
      ev.fn = s_down[R_FN][C_FN];
      ev.aa = s_down[R_AA][C_AA];
      ev.caps_lock = s_caps_lock;
      ev.ctrl = s_down[R_CTRL][C_CTRL];
      ev.opt = s_down[R_OPT][C_OPT];
      ev.alt = s_down[R_ALT][C_ALT];
      ev.timestamp_ms = t_now;
      cb(ev);
    }
  }
}

char base_char(int row, int col) {
  return lookup_base_char(row, col);
}

char shifted_char(int row, int col) {
  return lookup_shifted_char(row, col);
}

const char* key_label(int row, int col) {
  if (row < 0 || row >= kRows || col < 0 || col >= kCols) return "?";
  return kLabels[row][col];
}

}  // namespace keys
