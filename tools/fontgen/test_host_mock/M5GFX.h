#pragma once
#include <cstdint>
#include <vector>

namespace lgfx {

struct rgb565_t {
    uint16_t raw;
    constexpr rgb565_t() : raw(0) {}
    constexpr rgb565_t(uint16_t v) : raw(v) {}
};

class LovyanGFX {
public:
    static constexpr int kW = 240;
    static constexpr int kH = 135;

    std::vector<uint16_t> fb;
    int push_calls = 0;
    int write_depth = 0;
    int last_x = 0;
    int last_y = 0;
    int last_w = 0;
    int last_h = 0;

    LovyanGFX() : fb(kW * kH, 0xFFFFu) {}

    void clear(uint16_t fill = 0xFFFFu) {
        std::fill(fb.begin(), fb.end(), fill);
        push_calls = 0;
        last_x = last_y = last_w = last_h = 0;
    }

    void startWrite() { ++write_depth; }
    void endWrite() { --write_depth; }

    void pushImage(int32_t x, int32_t y, int32_t w, int32_t h, const rgb565_t* data) {
        ++push_calls;
        if (push_calls == 1) {
            last_x = x;
            last_y = y;
            last_w = w;
            last_h = h;
        } else {
            int x1 = std::max(last_x + last_w, static_cast<int>(x + w));
            int y1 = std::max(last_y + last_h, static_cast<int>(y + h));
            last_x = std::min(last_x, static_cast<int>(x));
            last_y = std::min(last_y, static_cast<int>(y));
            last_w = x1 - last_x;
            last_h = y1 - last_y;
        }
        for (int32_t row = 0; row < h; ++row) {
            const int sy = y + row;
            if (sy < 0 || sy >= kH) continue;
            for (int32_t col = 0; col < w; ++col) {
                const int sx = x + col;
                if (sx < 0 || sx >= kW) continue;
                fb[static_cast<size_t>(sy * kW + sx)] = data[row * w + col].raw;
            }
        }
    }
};

}  // namespace lgfx
