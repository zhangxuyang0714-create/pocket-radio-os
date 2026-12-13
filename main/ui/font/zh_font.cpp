#include "zh_font.h"

#include <algorithm>
#include <cstring>

extern "C" {

typedef struct {
    uint32_t codepoint;
    uint8_t  offset_0;
    uint8_t  offset_1;
    uint8_t  offset_2;
    uint8_t  width;
    uint8_t  height;
    int8_t   x_offset;
    int8_t   y_offset;
    uint8_t  advance;
} zh_glyph_rec_t;

typedef struct {
    uint8_t line_height;
    uint32_t glyph_count;
    const zh_glyph_rec_t* glyphs;
    const uint8_t* bitmap_data;
    uint32_t bitmap_bytes;
} zh_font_face_t;

const zh_font_face_t* zh_font_get_face(uint8_t size_px);

}  // extern "C"

namespace zhfont {
namespace {

constexpr uint32_t kFallbackCodepoint = 0x25A1u;  // □
constexpr uint32_t kEllipsisCodepoint = 0x2026u;  // …
constexpr uint32_t kReplacementChar   = 0xFFFDu;  // 

inline uint32_t glyph_offset(const zh_glyph_rec_t& g) {
    return static_cast<uint32_t>(g.offset_0) |
           (static_cast<uint32_t>(g.offset_1) << 8) |
           (static_cast<uint32_t>(g.offset_2) << 16);
}

const zh_glyph_rec_t* find_glyph_exact(const zh_font_face_t* face, uint32_t cp) {
    if (!face || !face->glyphs || face->glyph_count == 0) {
        return nullptr;
    }
    uint32_t lo = 0;
    uint32_t hi = face->glyph_count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        uint32_t mid_cp = face->glyphs[mid].codepoint;
        if (mid_cp == cp) {
            return &face->glyphs[mid];
        }
        if (mid_cp < cp) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return nullptr;
}

const zh_glyph_rec_t* find_glyph_or_fallback(const zh_font_face_t* face, uint32_t cp) {
    if (const zh_glyph_rec_t* g = find_glyph_exact(face, cp)) {
        return g;
    }
    return find_glyph_exact(face, kFallbackCodepoint);
}

// Strict UTF-8 decoder following Unicode maximal-subpart error recovery.
// Caller guarantees *p != '\0'. Always advances p by at least 1 byte.
uint32_t decode_utf8_next(const char*& p) {
    const uint8_t b0 = static_cast<uint8_t>(*p);
    if (b0 < 0x80u) {
        ++p;
        return b0;
    }

    if (b0 >= 0xC2u && b0 <= 0xDFu) {
        const uint8_t b1 = static_cast<uint8_t>(p[1]);
        if ((b1 & 0xC0u) != 0x80u) {
            ++p;
            return kReplacementChar;
        }
        p += 2;
        return (static_cast<uint32_t>(b0 & 0x1Fu) << 6) |
               static_cast<uint32_t>(b1 & 0x3Fu);
    }

    if (b0 >= 0xE0u && b0 <= 0xEFu) {
        const uint8_t b1 = static_cast<uint8_t>(p[1]);
        if ((b1 & 0xC0u) != 0x80u ||
            (b0 == 0xE0u && b1 < 0xA0u) ||
            (b0 == 0xEDu && b1 > 0x9Fu)) {
            ++p;
            return kReplacementChar;
        }
        const uint8_t b2 = static_cast<uint8_t>(p[2]);
        if ((b2 & 0xC0u) != 0x80u) {
            p += 2;
            return kReplacementChar;
        }
        p += 3;
        return (static_cast<uint32_t>(b0 & 0x0Fu) << 12) |
               (static_cast<uint32_t>(b1 & 0x3Fu) << 6) |
               static_cast<uint32_t>(b2 & 0x3Fu);
    }

    if (b0 >= 0xF0u && b0 <= 0xF4u) {
        const uint8_t b1 = static_cast<uint8_t>(p[1]);
        if ((b1 & 0xC0u) != 0x80u ||
            (b0 == 0xF0u && b1 < 0x90u) ||
            (b0 == 0xF4u && b1 > 0x8Fu)) {
            ++p;
            return kReplacementChar;
        }
        const uint8_t b2 = static_cast<uint8_t>(p[2]);
        if ((b2 & 0xC0u) != 0x80u) {
            p += 2;
            return kReplacementChar;
        }
        const uint8_t b3 = static_cast<uint8_t>(p[3]);
        if ((b3 & 0xC0u) != 0x80u) {
            p += 3;
            return kReplacementChar;
        }
        p += 4;
        return (static_cast<uint32_t>(b0 & 0x07u) << 18) |
               (static_cast<uint32_t>(b1 & 0x3Fu) << 12) |
               (static_cast<uint32_t>(b2 & 0x3Fu) << 6) |
               static_cast<uint32_t>(b3 & 0x3Fu);
    }

    // Invalid lead byte (0x80..0xBF, 0xC0..0xC1, 0xF5..0xFF)
    ++p;
    return kReplacementChar;
}

struct LayoutPlan {
    int keep_chars;
    bool append_ellipsis;
    int total_width;
    const zh_glyph_rec_t* ellipsis_glyph;
};

LayoutPlan plan_layout(const zh_font_face_t* face, const char* utf8, int max_width) {
    LayoutPlan plan{0, false, 0, nullptr};
    if (!face || !utf8 || *utf8 == '\0') {
        return plan;
    }

    int full_width = 0;
    int count = 0;
    const char* p = utf8;
    while (*p != '\0') {
        const uint32_t cp = decode_utf8_next(p);
        const zh_glyph_rec_t* g = find_glyph_or_fallback(face, cp);
        if (g) {
            full_width += g->advance;
        }
        ++count;
    }

    if (max_width <= 0 || full_width <= max_width) {
        plan.keep_chars = count;
        plan.append_ellipsis = false;
        plan.total_width = full_width;
        return plan;
    }

    const zh_glyph_rec_t* ell = find_glyph_or_fallback(face, kEllipsisCodepoint);
    if (!ell || ell->advance > max_width) {
        return plan;
    }

    int acc = 0;
    int kept = 0;
    p = utf8;
    while (*p != '\0') {
        const uint32_t cp = decode_utf8_next(p);
        const zh_glyph_rec_t* g = find_glyph_or_fallback(face, cp);
        const int adv = g ? g->advance : 0;
        if (acc + adv + ell->advance <= max_width) {
            acc += adv;
            ++kept;
        } else {
            break;
        }
    }

    plan.keep_chars = kept;
    plan.append_ellipsis = true;
    plan.ellipsis_glyph = ell;
    plan.total_width = acc + ell->advance;
    return plan;
}

void build_palette(uint16_t fg, uint16_t bg, lgfx::rgb565_t palette[4]) {
    const uint16_t fg_r = (fg >> 11) & 0x1Fu;
    const uint16_t fg_g = (fg >> 5) & 0x3Fu;
    const uint16_t fg_b = fg & 0x1Fu;

    const uint16_t bg_r = (bg >> 11) & 0x1Fu;
    const uint16_t bg_g = (bg >> 5) & 0x3Fu;
    const uint16_t bg_b = bg & 0x1Fu;

    auto mix = [](uint16_t fg_c, uint16_t bg_c, int fg_w, int bg_w) -> uint16_t {
        return static_cast<uint16_t>((fg_c * fg_w + bg_c * bg_w + 1) / 3);
    };

    palette[0] = lgfx::rgb565_t(bg);
    palette[1] = lgfx::rgb565_t(static_cast<uint16_t>(
        (mix(fg_r, bg_r, 1, 2) << 11) |
        (mix(fg_g, bg_g, 1, 2) << 5) |
        mix(fg_b, bg_b, 1, 2)));
    palette[2] = lgfx::rgb565_t(static_cast<uint16_t>(
        (mix(fg_r, bg_r, 2, 1) << 11) |
        (mix(fg_g, bg_g, 2, 1) << 5) |
        mix(fg_b, bg_b, 2, 1)));
    palette[3] = lgfx::rgb565_t(fg);
}

void composite_glyph_into_strip(
    const zh_font_face_t* face,
    const zh_glyph_rec_t* g,
    int cursor_x,
    int tile_x,
    int tile_w,
    int strip_y,
    int strip_h,
    const lgfx::rgb565_t palette[4],
    lgfx::rgb565_t* pix_buf,
    uint8_t* alpha_buf) {
    if (!g || g->width == 0 || g->height == 0) {
        return;
    }

    const int gx0 = cursor_x + g->x_offset;
    const int gy0 = g->y_offset;
    const int gw = g->width;
    const int gh = g->height;

    const int vis_x0 = std::max(gx0, tile_x);
    const int vis_x1 = std::min(gx0 + gw, tile_x + tile_w);
    const int vis_y0 = std::max(gy0, strip_y);
    const int vis_y1 = std::min(gy0 + gh, strip_y + strip_h);
    if (vis_x0 >= vis_x1 || vis_y0 >= vis_y1) {
        return;
    }

    const uint32_t base_off = glyph_offset(*g);
    const uint8_t* bmp = face->bitmap_data + base_off;

    for (int sy = vis_y0; sy < vis_y1; ++sy) {
        const int gy = sy - gy0;
        const int buf_row = (sy - strip_y) * tile_w;
        for (int sx = vis_x0; sx < vis_x1; ++sx) {
            const int gx = sx - gx0;
            const int pidx = gy * gw + gx;
            const uint8_t byte_val = bmp[pidx >> 2];
            const uint8_t lv = (byte_val >> ((3 - (pidx & 3)) * 2)) & 0x03u;
            if (lv == 0) {
                continue;
            }
            const int bidx = buf_row + (sx - tile_x);
            if (lv > alpha_buf[bidx]) {
                alpha_buf[bidx] = lv;
                pix_buf[bidx] = palette[lv];
            }
        }
    }
}

}  // namespace

int line_height(Size size) {
    const zh_font_face_t* face = zh_font_get_face(static_cast<uint8_t>(size));
    return face ? static_cast<int>(face->line_height) : 0;
}

bool has_glyph(uint32_t codepoint, Size size) {
    const zh_font_face_t* face = zh_font_get_face(static_cast<uint8_t>(size));
    return find_glyph_exact(face, codepoint) != nullptr;
}

int measure(const char* utf8, Size size, int max_width) {
    const zh_font_face_t* face = zh_font_get_face(static_cast<uint8_t>(size));
    if (!face) {
        return 0;
    }
    return plan_layout(face, utf8, max_width).total_width;
}

int draw(lgfx::LovyanGFX& gfx, int x, int y, const char* utf8, Size size,
         uint16_t fg, uint16_t bg, Align align, int max_width) {
    const zh_font_face_t* face = zh_font_get_face(static_cast<uint8_t>(size));
    if (!face) {
        return 0;
    }

    const LayoutPlan plan = plan_layout(face, utf8, max_width);
    if (plan.total_width <= 0) {
        return 0;
    }

    int start_x = x;
    if (align == Align::Right) {
        start_x = x - plan.total_width;
    } else if (align == Align::Center) {
        start_x = x - plan.total_width / 2;
    }

    lgfx::rgb565_t palette[4];
    build_palette(fg, bg, palette);

    constexpr int kBufPixels = 1024;
    constexpr int kMaxTileW = 240;
    lgfx::rgb565_t pix_buf[kBufPixels];
    uint8_t alpha_buf[kBufPixels];

    const int lh = static_cast<int>(face->line_height);
    gfx.startWrite();

    for (int tile_x = 0; tile_x < plan.total_width; tile_x += kMaxTileW) {
        const int tile_w = std::min(kMaxTileW, plan.total_width - tile_x);
        const int max_strip_rows = std::max(1, std::min(lh, kBufPixels / tile_w));

        for (int strip_y = 0; strip_y < lh; strip_y += max_strip_rows) {
            const int strip_h = std::min(max_strip_rows, lh - strip_y);
            const int pix_count = tile_w * strip_h;

            std::memset(alpha_buf, 0, static_cast<size_t>(pix_count));
            for (int i = 0; i < pix_count; ++i) {
                pix_buf[i] = palette[0];
            }

            int cursor_x = 0;
            int idx = 0;
            const char* p = utf8;
            while (*p != '\0' && idx < plan.keep_chars) {
                const uint32_t cp = decode_utf8_next(p);
                const zh_glyph_rec_t* g = find_glyph_or_fallback(face, cp);
                composite_glyph_into_strip(
                    face, g, cursor_x, tile_x, tile_w, strip_y, strip_h,
                    palette, pix_buf, alpha_buf);
                cursor_x += g ? g->advance : 0;
                ++idx;
            }

            if (plan.append_ellipsis && plan.ellipsis_glyph) {
                composite_glyph_into_strip(
                    face, plan.ellipsis_glyph, cursor_x, tile_x, tile_w, strip_y, strip_h,
                    palette, pix_buf, alpha_buf);
            }

            gfx.pushImage(start_x + tile_x, y + strip_y, tile_w, strip_h, pix_buf);
        }
    }

    gfx.endWrite();
    return plan.total_width;
}

}  // namespace zhfont
