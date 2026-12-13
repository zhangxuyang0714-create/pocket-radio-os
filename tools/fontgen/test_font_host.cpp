#include "zh_font.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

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
}

static bool boxes_equal(const lgfx::LovyanGFX& a, int ax, int ay,
                        const lgfx::LovyanGFX& b, int bx, int by,
                        int w, int h) {
    for (int r = 0; r < h; ++r) {
        for (int c = 0; c < w; ++c) {
            uint16_t pa = a.fb[(ay + r) * lgfx::LovyanGFX::kW + (ax + c)];
            uint16_t pb = b.fb[(by + r) * lgfx::LovyanGFX::kW + (bx + c)];
            if (pa != pb) return false;
        }
    }
    return true;
}

int main() {
    using namespace zhfont;

    // 1. Verify sorted codepoint order for binary search on all 3 faces
    for (uint8_t sz : {uint8_t(12), uint8_t(16), uint8_t(20)}) {
        const zh_font_face_t* face = zh_font_get_face(sz);
        assert(face != nullptr);
        assert(face->glyph_count > 0);
        for (uint32_t i = 1; i < face->glyph_count; ++i) {
            assert(face->glyphs[i - 1].codepoint < face->glyphs[i].codepoint);
        }
    }

    // 2. line_height contract
    assert(line_height(Size::S12) == 16);
    assert(line_height(Size::S16) == 20);
    assert(line_height(Size::S20) == 25);

    // 3. has_glyph checks (ASCII, punct, symbols, GB2312 L1, non-GB2312 '阪', missing)
    for (Size sz : {Size::S12, Size::S16, Size::S20}) {
        assert(has_glyph('A', sz));
        assert(has_glyph(' ', sz));
        assert(has_glyph('~', sz));
        assert(has_glyph(0x25A1u, sz));  // □
        assert(has_glyph(0x2026u, sz));  // …
        assert(has_glyph(0x962Au, sz));  // 阪 (from sd_payload, outside GB2312 L1)
        assert(!has_glyph(0xFFFDu, sz)); // U+FFFD is missing -> renders as □
        assert(!has_glyph(0x1F600u, sz)); // emoji missing
    }
    // GB2312 Level-1 char '啊' (U+554A) is in S12/S16, not in S20 (unless in UI/SD)
    assert(has_glyph(0x554Au, Size::S12));
    assert(has_glyph(0x554Au, Size::S16));
    assert(!has_glyph(0x554Au, Size::S20));
    // Extended S12/S16 coverage: GB2312 L2, Big5 Traditional, Kana, Music, Latin-1
    for (Size sz : {Size::S12, Size::S16}) {
        assert(has_glyph(0x82B8u, sz));  // 芸 (GB2312 L2)
        assert(has_glyph(0x6642u, sz));  // 時 (Traditional)
        assert(has_glyph(0x5EE3u, sz));  // 廣 (Traditional)
        assert(has_glyph(0x96FBu, sz));  // 電 (Traditional)
        assert(has_glyph(0x570Bu, sz));  // 國 (Traditional)
        assert(has_glyph(0x3042u, sz));  // あ (Hiragana)
        assert(has_glyph(0x30A2u, sz));  // ア (Katakana)
        assert(has_glyph(0x266Au, sz));  // ♪ (Music)
        assert(has_glyph(0x00E9u, sz));  // é (Latin-1)
    }

    // 4. Null / empty string
    lgfx::LovyanGFX gfx;
    constexpr uint16_t kFg = 0xEEF8u;
    constexpr uint16_t kBg = 0x18C2u;
    assert(measure(nullptr, Size::S12) == 0);
    assert(measure("", Size::S16) == 0);
    assert(draw(gfx, 10, 10, nullptr, Size::S12, kFg, kBg) == 0);
    assert(draw(gfx, 10, 10, "", Size::S16, kFg, kBg) == 0);
    assert(gfx.push_calls == 0);

    // 5. Measure vs Draw consistency & opaque bg painting
    const char* sample = "口袋电台 101.7 调频";
    for (Size sz : {Size::S12, Size::S16, Size::S20}) {
        gfx.clear(0x1234u);  // sentinel value not equal to kBg
        int mw = measure(sample, sz);
        int dw = draw(gfx, 10, 10, sample, sz, kFg, kBg, Align::Left);
        assert(mw > 0);
        assert(mw == dw);
        assert(gfx.write_depth == 0);
        assert(gfx.last_x == 10);
        assert(gfx.last_y == 10);
        assert(gfx.last_w == dw);
        assert(gfx.last_h == line_height(sz));
        // Ensure every pixel inside the bounding box was overwritten (no 0x1234 sentinel left)
        for (int r = 0; r < line_height(sz); ++r) {
            for (int c = 0; c < dw; ++c) {
                uint16_t p = gfx.fb[(10 + r) * lgfx::LovyanGFX::kW + (10 + c)];
                assert(p != 0x1234u);
            }
        }
    }

    // 6. Alignment checks (Right & Center)
    {
        gfx.clear();
        int w = measure("动感101", Size::S16);
        int dw_r = draw(gfx, 231, 40, "动感101", Size::S16, kFg, kBg, Align::Right);
        assert(dw_r == w);
        assert(gfx.last_x == 231 - w);
        assert(gfx.last_w == w);

        gfx.clear();
        int dw_c = draw(gfx, 120, 40, "动感101", Size::S16, kFg, kBg, Align::Center);
        assert(dw_c == w);
        assert(gfx.last_x == 120 - w / 2);
        assert(gfx.last_w == w);
    }

    // 7. max_width truncation + "…"
    {
        const char* long_str = "夜晚雨声森林风扇";
        int full_w = measure(long_str, Size::S16);
        int ell_w = measure("…", Size::S16);
        assert(full_w == 8 * 16);

        // Exact fit should NOT truncate
        assert(measure(long_str, Size::S16, full_w) == full_w);

        // max_width = 64 -> keeps 3 chars (48) + "…" (16) = 64
        int trunc_w = measure(long_str, Size::S16, 64);
        assert(trunc_w == 64);

        lgfx::LovyanGFX g_trunc, g_expected;
        int d_trunc = draw(g_trunc, 10, 10, long_str, Size::S16, kFg, kBg, Align::Left, 64);
        int d_exp = draw(g_expected, 10, 10, "夜晚雨…", Size::S16, kFg, kBg, Align::Left);
        assert(d_trunc == 64 && d_exp == 64);
        assert(boxes_equal(g_trunc, 10, 10, g_expected, 10, 10, 64, line_height(Size::S16)));

        // max_width smaller than ellipsis width returns 0 and draws nothing
        g_trunc.clear();
        assert(measure(long_str, Size::S16, ell_w - 1) == 0);
        assert(draw(g_trunc, 10, 10, long_str, Size::S16, kFg, kBg, Align::Left, ell_w - 1) == 0);
        assert(g_trunc.push_calls == 0);
    }

    // 8. Strict UTF-8 invalid sequence handling -> U+FFFD rendered as □ (U+25A1)
    {
        lgfx::LovyanGFX g_bad, g_ref;
        const int lh = line_height(Size::S12);

        // Lone continuation byte 0x80
        int w1 = draw(g_bad, 0, 0, "\x80", Size::S12, kFg, kBg);
        int w_box = draw(g_ref, 0, 0, "\xE2\x96\xA1", Size::S12, kFg, kBg);  // U+25A1 □
        assert(w1 == w_box);
        assert(boxes_equal(g_bad, 0, 0, g_ref, 0, 0, w1, lh));

        // Overlong encoding 0xC0 0xAF (2 bytes invalid -> 2 replacement chars)
        g_bad.clear(); g_ref.clear();
        int w_over = draw(g_bad, 0, 0, "\xC0\xAF", Size::S12, kFg, kBg);
        int w_2box = draw(g_ref, 0, 0, "\xE2\x96\xA1\xE2\x96\xA1", Size::S12, kFg, kBg);
        assert(w_over == w_2box);
        assert(boxes_equal(g_bad, 0, 0, g_ref, 0, 0, w_over, lh));

        // Truncated 3-byte UTF-8 followed by 'A': "\xE4\xB8" "A" -> "□A"
        g_bad.clear(); g_ref.clear();
        int w_trunc_utf8 = draw(g_bad, 0, 0, "\xE4\xB8" "A", Size::S12, kFg, kBg);
        int w_box_a = draw(g_ref, 0, 0, "\xE2\x96\xA1" "A", Size::S12, kFg, kBg);
        assert(w_trunc_utf8 == w_box_a);
        assert(boxes_equal(g_bad, 0, 0, g_ref, 0, 0, w_trunc_utf8, lh));

        // Surrogate U+D800 (\xED\xA0\x80) -> all invalid bytes replaced
        assert(measure("\xED\xA0\x80", Size::S12) == 3 * w_box);

        // Codepoint > U+10FFFF (\xF4\x90\x80\x80)
        assert(measure("\xF4\x90\x80\x80", Size::S12) == 4 * w_box);

        // Missing valid UTF-8 codepoint (emoji U+1F600) -> single □
        g_bad.clear(); g_ref.clear();
        int w_emoji = draw(g_bad, 0, 0, "\xF0\x9F\x98\x80", Size::S12, kFg, kBg);
        int w_1box = draw(g_ref, 0, 0, "\xE2\x96\xA1", Size::S12, kFg, kBg);
        assert(w_emoji == w_1box);
        assert(boxes_equal(g_bad, 0, 0, g_ref, 0, 0, w_emoji, lh));
    }

    printf("ALL HOST FONT UNIT TESTS PASSED!\n");
    return 0;
}
