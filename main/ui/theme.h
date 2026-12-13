#pragma once

#include <cstdint>

namespace ui::theme {

constexpr uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b) {
  return static_cast<uint16_t>(((r & 0xF8u) << 8) | ((g & 0xFCu) << 3) | (b >> 3));
}

// Authoritative RGB888 palette from SPEC_V2 Section 4
inline constexpr uint16_t BG           = rgb565(0x19, 0x19, 0x15);  // #191915 -> 0x18C2
inline constexpr uint16_t TEXT_PRIMARY = rgb565(0xE8, 0xDE, 0xC5);  // #E8DEC5 -> 0xEEF8
inline constexpr uint16_t TEXT_MUTED   = rgb565(0x96, 0x93, 0x84);  // #969384 -> 0x9490
inline constexpr uint16_t ACCENT       = rgb565(0xE6, 0xAE, 0x60);  // #E6AE60 -> 0xE56C
inline constexpr uint16_t DIVIDER      = rgb565(0x46, 0x42, 0x38);  // #464238 -> 0x4207
inline constexpr uint16_t REC_RED      = rgb565(0xCF, 0x67, 0x5A);  // #CF675A -> 0xCB2B
inline constexpr uint16_t CHG_GREEN    = rgb565(0x78, 0xC2, 0x72);  // #78C272 soft retro charging green
inline constexpr uint16_t SEL_BG       = rgb565(0x2B, 0x25, 0x1A);  // Subtle warm dark amber row fill

// Fixed 240x135 layout constants (SPEC_V2 Section 4)
inline constexpr int kScreenW     = 240;
inline constexpr int kScreenH     = 135;
inline constexpr int kMarginX     = 9;
inline constexpr int kStatusH     = 20;  // y = 0..19
inline constexpr int kDividerY    = 20;  // y = 20
inline constexpr int kContentY    = 24;  // y = 24..113 (5 * 18px)
inline constexpr int kRowH        = 18;
inline constexpr int kMaxRows     = 5;
inline constexpr int kBottomY     = 117; // y = 117..134
inline constexpr int kBottomH     = 18;

}  // namespace ui::theme
