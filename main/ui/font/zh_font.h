#pragma once
#include <stdint.h>
#include <M5GFX.h>
namespace zhfont {
enum class Size : uint8_t { S12 = 12, S16 = 16, S20 = 20 };
enum class Align : uint8_t { Left, Right, Center };
// y = top of text box. x = anchor (left / right edge / center per align).
// fg/bg are RGB565; glyphs are 2bpp anti-aliased, blended between fg and bg (bg pixels are also painted inside the glyph cell).
// max_width > 0: truncate by whole characters and append "…" so result fits. Returns drawn width in px.
int draw(lgfx::LovyanGFX& gfx, int x, int y, const char* utf8, Size size,
         uint16_t fg, uint16_t bg, Align align = Align::Left, int max_width = 0);
int measure(const char* utf8, Size size, int max_width = 0);
int line_height(Size size);
bool has_glyph(uint32_t codepoint, Size size);  // missing glyph renders as □ (U+25A1), invalid UTF-8 -> U+FFFD rendered as □
}
