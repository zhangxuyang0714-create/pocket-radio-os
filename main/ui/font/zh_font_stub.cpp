#include "ui/font/zh_font.h"

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

namespace zhfont {
namespace {

const lgfx::IFont* select_font(Size size) {
  switch (size) {
    case Size::S12:
      return &fonts::efontCN_12;
    case Size::S16:
    case Size::S20:
    default:
      return &fonts::efontCN_16;
  }
}

void append_utf8(std::string& out, uint32_t cp) {
  if (cp <= 0x7F) {
    out.push_back(static_cast<char>(cp));
  } else if (cp <= 0x7FF) {
    out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp <= 0xFFFF) {
    out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else {
    out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  }
}

// Decode one UTF-8 codepoint; on invalid byte sequence consumes 1 byte and returns 0xFFFD.
uint32_t next_codepoint(const char*& p) {
  const uint8_t b0 = static_cast<uint8_t>(p[0]);
  if (b0 < 0x80) {
    ++p;
    return b0;
  }
  if ((b0 & 0xE0) == 0xC0) {
    const uint8_t b1 = static_cast<uint8_t>(p[1]);
    if ((b1 & 0xC0) != 0x80) {
      ++p;
      return 0xFFFD;
    }
    uint32_t cp = ((b0 & 0x1F) << 6) | (b1 & 0x3F);
    if (cp < 0x80) {
      ++p;
      return 0xFFFD;
    }
    p += 2;
    return cp;
  }
  if ((b0 & 0xF0) == 0xE0) {
    const uint8_t b1 = static_cast<uint8_t>(p[1]);
    if ((b1 & 0xC0) != 0x80) {
      ++p;
      return 0xFFFD;
    }
    const uint8_t b2 = static_cast<uint8_t>(p[2]);
    if ((b2 & 0xC0) != 0x80) {
      ++p;
      return 0xFFFD;
    }
    uint32_t cp = ((b0 & 0x0F) << 12) | ((b1 & 0x3F) << 6) | (b2 & 0x3F);
    if (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF)) {
      ++p;
      return 0xFFFD;
    }
    p += 3;
    return cp;
  }
  if ((b0 & 0xF8) == 0xF0) {
    const uint8_t b1 = static_cast<uint8_t>(p[1]);
    if ((b1 & 0xC0) != 0x80) {
      ++p;
      return 0xFFFD;
    }
    const uint8_t b2 = static_cast<uint8_t>(p[2]);
    if ((b2 & 0xC0) != 0x80) {
      ++p;
      return 0xFFFD;
    }
    const uint8_t b3 = static_cast<uint8_t>(p[3]);
    if ((b3 & 0xC0) != 0x80) {
      ++p;
      return 0xFFFD;
    }
    uint32_t cp = ((b0 & 0x07) << 18) | ((b1 & 0x3F) << 12) | ((b2 & 0x3F) << 6) | (b3 & 0x3F);
    if (cp < 0x10000 || cp > 0x10FFFF) {
      ++p;
      return 0xFFFD;
    }
    p += 4;
    return cp;
  }
  ++p;
  return 0xFFFD;
}

int measure_codepoints(const std::vector<uint32_t>& cps, size_t count, const lgfx::IFont* font) {
  if (count == 0) return 0;
  lgfx::FontMetrics metrics{};
  font->getDefaultMetric(&metrics);

  int32_t left = 0;
  int32_t right = 0;
  for (size_t i = 0; i < count; ++i) {
    uint32_t cp = cps[i];
    if (cp < 0x20) continue;
    if (cp > 0xFFFF || !font->updateFontMetric(&metrics, static_cast<uint16_t>(cp))) {
      font->updateFontMetric(&metrics, 0);
    }
    if (left == 0 && right == 0 && metrics.x_offset < 0) {
      left = right = -metrics.x_offset;
    }
    right = left + std::max<int32_t>(metrics.x_advance, metrics.width + metrics.x_offset);
    left += metrics.x_advance;
  }
  return static_cast<int>(right);
}

struct PreparedText {
  std::string utf8;
  int width = 0;
};

PreparedText prepare_text(const char* utf8, Size size, int max_width) {
  PreparedText res;
  if (!utf8 || !utf8[0]) return res;

  const lgfx::IFont* font = select_font(size);
  const bool has_box = has_glyph(0x25A1, size);
  const uint32_t fallback_cp = has_box ? 0x25A1u : static_cast<uint32_t>('?');

  std::vector<uint32_t> cps;
  const char* p = utf8;
  while (*p) {
    uint32_t cp = next_codepoint(p);
    if (cp == 0xFFFD || (cp >= 0x20 && !has_glyph(cp, size))) {
      cp = fallback_cp;
    }
    if (cp >= 0x20) {
      cps.push_back(cp);
    }
  }

  if (cps.empty()) return res;

  int full_w = measure_codepoints(cps, cps.size(), font);
  if (max_width <= 0 || full_w <= max_width) {
    for (uint32_t cp : cps) append_utf8(res.utf8, cp);
    res.width = full_w;
    return res;
  }

  // Need truncation with ellipsis.
  const bool has_ellip = has_glyph(0x2026, size);
  std::vector<uint32_t> ellip_cps;
  if (has_ellip) {
    ellip_cps.push_back(0x2026);
  } else {
    ellip_cps.push_back('.');
    ellip_cps.push_back('.');
    ellip_cps.push_back('.');
  }

  std::vector<uint32_t> cand = ellip_cps;
  int ellip_w = measure_codepoints(cand, cand.size(), font);
  if (ellip_w > max_width) {
    return res;
  }

  size_t best_n = 0;
  int best_w = ellip_w;
  for (size_t n = 1; n <= cps.size(); ++n) {
    cand.clear();
    cand.insert(cand.end(), cps.begin(), cps.begin() + n);
    cand.insert(cand.end(), ellip_cps.begin(), ellip_cps.end());
    int w = measure_codepoints(cand, cand.size(), font);
    if (w <= max_width) {
      best_n = n;
      best_w = w;
    } else {
      break;
    }
  }

  for (size_t i = 0; i < best_n; ++i) append_utf8(res.utf8, cps[i]);
  for (uint32_t cp : ellip_cps) append_utf8(res.utf8, cp);
  res.width = best_w;
  return res;
}

}  // namespace

int draw(lgfx::LovyanGFX& gfx, int x, int y, const char* utf8, Size size,
         uint16_t fg, uint16_t bg, Align align, int max_width) {
  PreparedText prep = prepare_text(utf8, size, max_width);
  if (prep.utf8.empty()) return 0;

  int draw_x = x;
  if (align == Align::Right) {
    draw_x = x - prep.width;
  } else if (align == Align::Center) {
    draw_x = x - prep.width / 2;
  }

  const lgfx::IFont* font = select_font(size);
  gfx.setFont(font);
  gfx.setTextSize(1.0f);
  gfx.setTextDatum(lgfx::top_left);
  gfx.setTextWrap(false, false);
  gfx.setTextColor(fg, bg);
  gfx.drawString(prep.utf8.c_str(), draw_x, y);
  return prep.width;
}

int measure(const char* utf8, Size size, int max_width) {
  return prepare_text(utf8, size, max_width).width;
}

int line_height(Size size) {
  switch (size) {
    case Size::S12:
      return 12;
    case Size::S16:
    case Size::S20:
    default:
      return 16;
  }
}

bool has_glyph(uint32_t codepoint, Size size) {
  if (codepoint > 0xFFFF) return false;
  if (codepoint < 0x20) return false;
  const lgfx::IFont* font = select_font(size);
  lgfx::FontMetrics metrics{};
  font->getDefaultMetric(&metrics);
  return font->updateFontMetric(&metrics, static_cast<uint16_t>(codepoint));
}

}  // namespace zhfont
