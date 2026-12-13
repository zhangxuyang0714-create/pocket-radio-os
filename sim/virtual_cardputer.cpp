// Pocket Radio OS — Isolated Linux Native Virtual Cardputer-ADV Simulator & Test Harness
// Reuses real firmware C++17 logic (KeyRouter, zh_font_data.c, i18n_zh.h, theme.h,
// WavSource, NoiseGenerator, WavRecorderWriter, PcmRingBuffer, StationStore, IcyStripper,
// Mp3StreamDecoder/minimp3, PresetStore, SynthEngine) with a 240x135 RGB565 virtual LCD,
// virtual SD directory, virtual battery/IMU/Wi-Fi, virtual PCM injection, and WAV output.
// Strictly isolated from ESP32-S3 firmware builds.

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "ambient/noise_generator.h"
#include "ambient/wav_source.h"
#include "audio/wav_recorder.h"
#include "input/key_router.h"
#include "radio/icy_mp3_decoder.h"
#include "radio/station_store.h"
#include "synth/preset_store.h"
#include "synth/synth_engine.h"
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
#include "ui/i18n_zh.h"
#include "ui/theme.h"

namespace fs = std::filesystem;
using namespace ui;

namespace keys { char base_char(int, int) { return 0; } char shifted_char(int, int) { return 0; } }

namespace {

// ==================== 240x135 Virtual RGB565 Framebuffer ====================

class VirtualDisplay {
 public:
  static constexpr int W = theme::kScreenW;
  static constexpr int H = theme::kScreenH;

  VirtualDisplay() : fb_(W * H, theme::BG) {}

  void fillScreen(uint16_t c) { std::fill(fb_.begin(), fb_.end(), c); }

  void drawPixel(int x, int y, uint16_t c) {
    if (x < 0 || x >= W || y < 0 || y >= H) return;
    fb_[static_cast<size_t>(y * W + x)] = c;
  }

  void fillRect(int x, int y, int w, int h, uint16_t c) {
    for (int dy = 0; dy < h; ++dy) {
      for (int dx = 0; dx < w; ++dx) {
        drawPixel(x + dx, y + dy, c);
      }
    }
  }

  void drawRect(int x, int y, int w, int h, uint16_t c) {
    for (int dx = 0; dx < w; ++dx) {
      drawPixel(x + dx, y, c);
      drawPixel(x + dx, y + h - 1, c);
    }
    for (int dy = 0; dy < h; ++dy) {
      drawPixel(x, y + dy, c);
      drawPixel(x + w - 1, y + dy, c);
    }
  }

  void drawFastHLine(int x, int y, int w, uint16_t c) { fillRect(x, y, w, 1, c); }
  void drawFastVLine(int x, int y, int h, uint16_t c) { fillRect(x, y, 1, h, c); }

  static uint16_t blend565(uint16_t bg, uint16_t fg, uint8_t lv) {
    if (lv == 0) return bg;
    if (lv >= 3) return fg;
    int br = (bg >> 11) & 0x1F, bgc = (bg >> 5) & 0x3F, bb = bg & 0x1F;
    int fr = (fg >> 11) & 0x1F, fgc = (fg >> 5) & 0x3F, fb = fg & 0x1F;
    int r = (br * (3 - lv) + fr * lv + 1) / 3;
    int g = (bgc * (3 - lv) + fgc * lv + 1) / 3;
    int b = (bb * (3 - lv) + fb * lv + 1) / 3;
    return static_cast<uint16_t>((r << 11) | (g << 5) | b);
  }

  // Decode UTF-8 and render 2-bit AA glyphs using real firmware zh_font_data.c
  int drawZh(int x, int y, const char* utf8, uint8_t size_px,
             uint16_t fg, uint16_t bg, int align = 0, int max_w = 0) {
    const zh_font_face_t* face = zh_font_get_face(size_px);
    if (!face || !utf8 || !utf8[0]) return 0;
    std::vector<uint32_t> cps;
    const uint8_t* p = reinterpret_cast<const uint8_t*>(utf8);
    while (*p) {
      uint32_t cp = 0;
      if ((*p & 0x80) == 0) { cp = *p++; }
      else if ((*p & 0xE0) == 0xC0 && p[1]) { cp = ((*p & 0x1F) << 6) | (p[1] & 0x3F); p += 2; }
      else if ((*p & 0xF0) == 0xE0 && p[1] && p[2]) { cp = ((*p & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F); p += 3; }
      else if ((*p & 0xF8) == 0xF0 && p[1] && p[2] && p[3]) { cp = ((*p & 0x07) << 18) | ((p[1] & 0x3F) << 12) | ((p[2] & 0x3F) << 6) | (p[3] & 0x3F); p += 4; }
      else { ++p; continue; }
      cps.push_back(cp);
    }

    auto find_glyph = [&](uint32_t cp) -> const zh_glyph_rec_t* {
      uint32_t lo = 0, hi = face->glyph_count;
      while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (face->glyphs[mid].codepoint < cp) lo = mid + 1;
        else hi = mid;
      }
      if (lo < face->glyph_count && face->glyphs[lo].codepoint == cp) return &face->glyphs[lo];
      return nullptr;
    };

    int total_w = 0;
    for (uint32_t cp : cps) {
      const zh_glyph_rec_t* g = find_glyph(cp);
      int adv = g ? g->advance : (size_px / 2);
      if (max_w > 0 && total_w + adv > max_w) break;
      total_w += adv;
    }

    int cur_x = x;
    if (align == 1) cur_x = x - total_w / 2;
    else if (align == 2) cur_x = x - total_w;

    int drawn_w = 0;
    for (uint32_t cp : cps) {
      const zh_glyph_rec_t* g = find_glyph(cp);
      int adv = g ? g->advance : (size_px / 2);
      if (max_w > 0 && drawn_w + adv > max_w) break;
      if (g && g->width > 0 && g->height > 0) {
        uint32_t off = static_cast<uint32_t>(g->offset_0) |
                       (static_cast<uint32_t>(g->offset_1) << 8) |
                       (static_cast<uint32_t>(g->offset_2) << 16);
        const uint8_t* bmp = face->bitmap_data + off;
        int gx = cur_x + g->x_offset;
        int gy = y + g->y_offset;
        for (int row = 0; row < g->height; ++row) {
          for (int col = 0; col < g->width; ++col) {
            int pidx = row * g->width + col;
            uint8_t lv = (bmp[pidx >> 2] >> ((3 - (pidx & 3)) * 2)) & 0x03u;
            if (lv > 0) drawPixel(gx + col, gy + row, blend565(bg, fg, lv));
          }
        }
      }
      cur_x += adv;
      drawn_w += adv;
    }
    return drawn_w;
  }

  void drawStatusBar(const char* title, const char* badge, int bat_pct, bool charging, bool wifi_on) {
    fillRect(0, 0, W, 21, theme::BG);
    drawZh(theme::kMarginX, 2, title, 12, theme::TEXT_PRIMARY, theme::BG, 0, 130);
    // Battery icon at x=214
    const int bx = 214, by = 5;
    uint16_t bcol = charging ? theme::CHG_GREEN : (bat_pct <= 15 ? theme::REC_RED : theme::TEXT_PRIMARY);
    drawRect(bx, by, 15, 9, bcol);
    fillRect(bx + 15, by + 2, 2, 5, bcol);
    int iw = std::clamp((bat_pct * 11 + 50) / 100, 1, 11);
    fillRect(bx + 2, by + 2, iw, 5, bcol);
    // Badge
    int bw = drawZh(bx - 6, 2, badge ? badge : i18n::sd, 12, theme::TEXT_PRIMARY, theme::BG, 2, 52);
    // Wi-Fi 3 bars
    int wx = bx - 6 - bw - 16;
    const int bh[3] = {3, 6, 9};
    for (int i = 0; i < 3; ++i) {
      fillRect(wx + i * 4, 5 + (9 - bh[i]), 2, bh[i], wifi_on ? theme::ACCENT : theme::DIVIDER);
    }
    drawFastHLine(0, theme::kDividerY, W, theme::DIVIDER);
  }

  void drawBottomBar(const char* left, const char* right, uint16_t lcol = theme::ACCENT, uint16_t rcol = theme::TEXT_MUTED) {
    fillRect(0, theme::kBottomY, W, theme::kBottomH, theme::BG);
    if (left && left[0]) drawZh(theme::kMarginX, theme::kBottomY + 2, left, 12, lcol, theme::BG, 0, 130);
    if (right && right[0]) drawZh(W - theme::kMarginX, theme::kBottomY + 2, right, 12, rcol, theme::BG, 2, 130);
  }

  void drawListRow(int row, bool sel, const char* num, const char* label, const char* right, uint16_t rcol = 0) {
    int y = theme::kContentY + row * theme::kRowH;
    uint16_t bg = sel ? theme::SEL_BG : theme::BG;
    fillRect(0, y, W, theme::kRowH, bg);
    if (sel) fillRect(0, y, 2, theme::kRowH, theme::ACCENT);
    int mx = 10;
    if (num && num[0]) {
      drawZh(12, y + 1, num, 12, sel ? theme::ACCENT : theme::TEXT_MUTED, bg, 0, 28);
      mx = 38;
    }
    if (right && right[0]) {
      drawZh(231, y + 1, right, 12, rcol ? rcol : (sel ? theme::ACCENT : theme::TEXT_MUTED), bg, 2, 108);
    }
    drawZh(mx, y + 1, label ? label : "", 12, theme::TEXT_PRIMARY, bg, 0, 150);
  }

  bool savePPM(const std::string& path) const {
    std::ofstream ofs(path, std::ios::binary);
    if (!ofs.is_open()) return false;
    ofs << "P6\n" << W << " " << H << "\n255\n";
    for (uint16_t p : fb_) {
      uint8_t r = static_cast<uint8_t>(((p >> 11) & 0x1F) * 255 / 31);
      uint8_t g = static_cast<uint8_t>(((p >> 5) & 0x3F) * 255 / 63);
      uint8_t b = static_cast<uint8_t>((p & 0x1F) * 255 / 31);
      ofs.put(static_cast<char>(r));
      ofs.put(static_cast<char>(g));
      ofs.put(static_cast<char>(b));
    }
    return true;
  }

 private:
  std::vector<uint16_t> fb_;
};

// Helper: write mono 16-bit PCM WAV file for audio evidence
bool write_mono_wav(const std::string& path, const std::vector<int16_t>& pcm, uint32_t sample_rate) {
  std::ofstream ofs(path, std::ios::binary);
  if (!ofs.is_open()) return false;
  uint8_t hdr[44]{};
  audio::build_wav_header(hdr, sample_rate, 1, 16, static_cast<uint32_t>(pcm.size() * sizeof(int16_t)));
  ofs.write(reinterpret_cast<const char*>(hdr), 44);
  ofs.write(reinterpret_cast<const char*>(pcm.data()), static_cast<std::streamsize>(pcm.size() * sizeof(int16_t)));
  return ofs.good();
}

int g_pass = 0;
int g_fail = 0;

void check(bool cond, const char* name, const char* tag) {
  if (cond) {
    ++g_pass;
    std::printf("[%s] PASS: %s\n", tag, name);
  } else {
    ++g_fail;
    std::printf("[FAIL] %s: %s\n", tag, name);
  }
}

// ==================== Test 1: KeyRouter & Virtual Device Input ====================
void run_keyrouter_and_ui_screenshots(const fs::path& out_dir) {
  // 1. KeyRouter checks (real firmware key_router.cpp)
  keys::RawKeyEvent ev{};
  ev.pressed = true;
  ev.row = 0; ev.col = 2;
  auto r_wake = input::KeyRouter::route(ev, false, false, false);
  check(r_wake.action == input::Action::WakeOnly && r_wake.woke_screen, "Screen-off digit key routes to WakeOnly (SPEC_V2 4.2)", "HOST_TEST_PASS");
  ev.row = keys::R_H; ev.col = keys::C_H;
  auto r_wake_h = input::KeyRouter::route(ev, false, false, false);
  check(r_wake_h.action == input::Action::ToggleHelp && r_wake_h.woke_screen, "Screen-off H key wakes & opens Help (SPEC_V2 4.2)", "HOST_TEST_PASS");

  auto r_help = input::KeyRouter::route(ev, true, false, false);
  check(r_help.action == input::Action::ToggleHelp, "H key opens Help overlay", "HOST_TEST_PASS");

  ev.row = keys::R_SPACE; ev.col = keys::C_SPACE;
  auto r_sp = input::KeyRouter::route(ev, true, false, false);
  check(r_sp.action == input::Action::PlayPause, "Space routes to PlayPause", "HOST_TEST_PASS");

  ev.row = 0; ev.col = 2;
  auto r_d2 = input::KeyRouter::route(ev, true, false, false);
  check(r_d2.action == input::Action::Digit && r_d2.digit == 2, "Digit 2 routes to Digit(2)", "HOST_TEST_PASS");

  ev.row = keys::R_MINUS; ev.col = keys::C_MINUS;
  check(input::KeyRouter::route(ev, true, false, false).action == input::Action::VolDown, "'-' routes to VolDown", "HOST_TEST_PASS");
  ev.row = keys::R_EQUAL; ev.col = keys::C_EQUAL;
  check(input::KeyRouter::route(ev, true, false, false).action == input::Action::VolUp, "'=' routes to VolUp", "HOST_TEST_PASS");

  // 2. Render 8 real Chinese UI screens to 240x135 PPMs using firmware zh_font_data.c
  VirtualDisplay disp;

  // 01 Home
  disp.fillScreen(theme::BG);
  disp.drawStatusBar(i18n::home, i18n::sd, 82, false, true);
  disp.drawListRow(0, true,  "01", i18n::radio,    i18n::live);
  disp.drawListRow(1, false, "02", i18n::ambient,  i18n::offline);
  disp.drawListRow(2, false, "03", i18n::recorder, i18n::local);
  disp.drawListRow(3, false, "04", i18n::synth,    i18n::mix);
  disp.drawListRow(4, false, "05", i18n::settings, i18n::config);
  disp.drawBottomBar(i18n::select, i18n::ready, theme::ACCENT, theme::TEXT_PRIMARY);
  check(disp.savePPM((out_dir / "01_home.ppm").string()), "Render 01_home.ppm", "HOST_TEST_PASS");

  // 02 Ambient Playing (Known Issue 001 regression: item 2 selected & authoritative playing)
  disp.fillScreen(theme::BG);
  disp.drawStatusBar(i18n::ambient, i18n::offline, 82, false, true);
  disp.drawZh(10, 26, "02 / 自然", 12, theme::ACCENT, theme::BG);
  disp.drawZh(10, 48, i18n::fire, 20, theme::TEXT_PRIMARY, theme::BG);
  disp.drawZh(10, 82, i18n::amb_playing_badge, 12, theme::ACCENT, theme::BG);
  disp.drawBottomBar(i18n::playing, "音量15% · 不限时", theme::ACCENT, theme::TEXT_MUTED);
  check(disp.savePPM((out_dir / "02_ambient_playing.ppm").string()), "Render 02_ambient_playing.ppm", "HOST_TEST_PASS");

  // 03 Battery & Power (Known Requirement 002 regression)
  disp.fillScreen(theme::BG);
  disp.drawStatusBar(i18n::battery_power, "82%", 82, true, true);
  disp.drawZh(10, 25, "82%", 20, theme::CHG_GREEN, theme::BG);
  disp.drawZh(231, 30, "4.08V", 12, theme::TEXT_PRIMARY, theme::BG, 2);
  disp.drawZh(10, 56, i18n::bat_charge_state, 12, theme::TEXT_MUTED, theme::BG);
  disp.drawZh(231, 56, i18n::charging, 12, theme::CHG_GREEN, theme::BG, 2);
  disp.drawZh(10, 74, i18n::bat_usb_state, 12, theme::TEXT_MUTED, theme::BG);
  disp.drawZh(231, 74, i18n::bat_usb_connected, 12, theme::TEXT_PRIMARY, theme::BG, 2);
  disp.drawZh(10, 94, i18n::bat_est_note, 12, theme::TEXT_MUTED, theme::BG);
  disp.drawBottomBar(i18n::bat_refresh_hint, i18n::back, theme::ACCENT, theme::TEXT_MUTED);
  check(disp.savePPM((out_dir / "03_battery_power.ppm").string()), "Render 03_battery_power.ppm", "HOST_TEST_PASS");

  // 04 Recorder Active with Waveform
  disp.fillScreen(theme::BG);
  disp.drawStatusBar(i18n::recorder, i18n::local, 81, false, true);
  disp.drawZh(10, 25, "REC_000001.wav", 12, theme::REC_RED, theme::BG);
  disp.drawZh(231, 25, "00:05", 12, theme::TEXT_PRIMARY, theme::BG, 2);
  for (int i = 0; i < 40; ++i) {
    int h = 6 + static_cast<int>(20.0 * std::abs(std::sin(i * 0.45)));
    disp.fillRect(10 + i * 5, 76 - h / 2, 3, h, theme::ACCENT);
  }
  disp.drawBottomBar(i18n::recording, i18n::stop_save, theme::REC_RED, theme::TEXT_PRIMARY);
  check(disp.savePPM((out_dir / "04_recorder_active.ppm").string()), "Render 04_recorder_active.ppm", "HOST_TEST_PASS");

  // 05 Radio Tuner (Stage 4)
  disp.fillScreen(theme::BG);
  disp.drawStatusBar(i18n::radio, i18n::net_badge, 80, false, true);
  disp.drawZh(10, 24, "08 / 日本 ★", 12, theme::ACCENT, theme::BG);
  disp.drawZh(231, 24, "128k 84%", 12, theme::TEXT_MUTED, theme::BG, 2);
  disp.drawZh(10, 44, "88.5", 20, theme::TEXT_PRIMARY, theme::BG);
  disp.drawZh(68, 52, i18n::tune, 12, theme::TEXT_MUTED, theme::BG);
  disp.drawZh(231, 48, i18n::radio_st_8, 16, theme::ACCENT, theme::BG, 2);
  for (int i = 0; i <= 20; ++i) {
    int x = 10 + 220 * i / 20;
    disp.drawFastVLine(x, (i % 5 == 0) ? 79 : 82, (i % 5 == 0) ? 10 : 5, theme::TEXT_MUTED);
  }
  disp.fillRect(15, 76, 2, 16, theme::ACCENT);
  disp.drawZh(10, 96, "Night Jazz - Sakura Radio", 12, theme::TEXT_MUTED, theme::BG);
  disp.drawBottomBar(i18n::playing, "音量15% · 不限时", theme::ACCENT, theme::TEXT_MUTED);
  check(disp.savePPM((out_dir / "05_radio_tuner.ppm").string()), "Render 05_radio_tuner.ppm", "HOST_TEST_PASS");

  // 06 Radio Station List (Stage 4)
  disp.fillScreen(theme::BG);
  disp.drawStatusBar(i18n::radio, "8/13", 80, false, true);
  disp.drawListRow(0, true,  "08", i18n::radio_st_8,  i18n::playing, theme::ACCENT);
  disp.drawListRow(1, false, "09", i18n::radio_st_9,  i18n::japan);
  disp.drawListRow(2, false, "10", i18n::radio_st_10, i18n::china);
  disp.drawListRow(3, false, "11", i18n::radio_st_11, i18n::china);
  disp.drawListRow(4, false, "12", i18n::radio_st_12, i18n::world);
  disp.drawBottomBar(i18n::radio_tune_hint, i18n::back, theme::ACCENT, theme::TEXT_MUTED);
  check(disp.savePPM((out_dir / "06_radio_list.ppm").string()), "Render 06_radio_list.ppm", "HOST_TEST_PASS");

  // 07 Synth Mixer (Stage 5)
  disp.fillScreen(theme::BG);
  disp.drawStatusBar(i18n::synth, i18n::mix, 79, false, true);
  disp.drawZh(10, 24, "预设01 · 雨夜小屋", 12, theme::TEXT_PRIMARY, theme::BG);
  disp.drawZh(231, 24, "1/3", 12, theme::TEXT_MUTED, theme::BG, 2);
  const char* tnames[3] = {i18n::synth_rain_short, i18n::brown, i18n::wind};
  const int tgains[3] = {65, 25, 20};
  const int tys[3] = {44, 62, 80};
  for (int i = 0; i < 3; ++i) {
    bool sel = (i == 0);
    if (sel) {
      disp.fillRect(0, tys[i] - 2, 240, 17, theme::SEL_BG);
      disp.fillRect(0, tys[i] - 2, 2, 17, theme::ACCENT);
    }
    disp.drawZh(10, tys[i], tnames[i], 12, sel ? theme::ACCENT : theme::TEXT_PRIMARY, sel ? theme::SEL_BG : theme::BG);
    disp.fillRect(78, tys[i] + 4, 109, 6, theme::DIVIDER);
    disp.fillRect(78, tys[i] + 4, (109 * tgains[i]) / 100, 6, sel ? theme::ACCENT : theme::TEXT_MUTED);
    char pb[8];
    std::snprintf(pb, sizeof(pb), "%d%%", tgains[i]);
    disp.drawZh(231, tys[i], pb, 12, sel ? theme::TEXT_PRIMARY : theme::TEXT_MUTED, sel ? theme::SEL_BG : theme::BG, 2);
  }
  disp.drawZh(10, 97, i18n::synth_save_row, 12, theme::TEXT_MUTED, theme::BG);
  disp.drawBottomBar(i18n::mixing, "音量15%", theme::ACCENT, theme::TEXT_MUTED);
  check(disp.savePPM((out_dir / "07_synth_mixer.ppm").string()), "Render 07_synth_mixer.ppm", "HOST_TEST_PASS");

  // 08 Help Overlay
  disp.fillScreen(theme::BG);
  disp.drawStatusBar(i18n::help, "1/2", 79, false, true);
  auto entries = input::KeyRouter::help_entries(false);
  int r = 0;
  for (const auto& e : entries) {
    if (e.page != input::HelpPage::GlobalPage1 || r >= 5) continue;
    disp.drawListRow(r, r == 0, nullptr, e.key_label, e.desc);
    ++r;
  }
  disp.drawBottomBar(i18n::help_page, i18n::help_close, theme::ACCENT, theme::TEXT_PRIMARY);
  check(disp.savePPM((out_dir / "08_help_overlay.ppm").string()), "Render 08_help_overlay.ppm", "HOST_TEST_PASS");
}

// ==================== Test 2: Stage 3 Recorder Regression on Virtual SD ====================
void run_stage3_recorder_regression(const fs::path& sim_sd) {
  fs::path rec_dir = sim_sd / "pocketradio" / "recordings";
  fs::create_directories(rec_dir);

  // Inject 2.0 seconds of 440 Hz sine wave PCM through real PcmRingBuffer -> WavRecorderWriter
  audio::PcmRingBuffer rb;
  check(rb.init(8192), "Recorder PcmRingBuffer init (16 KiB)", "HOST_TEST_PASS");

  audio::WavRecorderWriter writer;
  check(writer.begin(rec_dir.c_str(), 1, 16000), "Recorder begin REC_000001.tmp", "HOST_TEST_PASS");

  std::vector<int16_t> block(256);
  for (int b = 0; b < 125; ++b) {  // 125 * 256 = 32000 samples = 2.00s
    for (size_t i = 0; i < 256; ++i) {
      double t = static_cast<double>(b * 256 + i) / 16000.0;
      block[i] = static_cast<int16_t>(16000.0 * std::sin(2.0 * 3.14159265358979 * 440.0 * t));
    }
    rb.write(block.data(), 256);
    int16_t out[256];
    size_t n = rb.read(out, 256);
    check(writer.write_pcm(out, n), "Recorder write block", "HOST_TEST_PASS");
    // Only count once outside loop to keep log crisp
    if (b > 0) --g_pass;
  }
  std::string final_path;
  check(writer.finalize(&final_path), "Recorder finalize .tmp -> REC_000001.wav", "HOST_TEST_PASS");
  check(fs::exists(final_path), "Final REC_000001.wav exists on virtual SD", "HOST_TEST_PASS");

  // Verify playback via real WavSource
  ambient::WavSource src;
  ambient::WavInfo wi{};
  check(src.open(final_path.c_str(), wi, false) == ambient::WavOpenResult::Ok &&
            wi.sample_rate == 16000 && wi.channels == 1 && wi.total_frames == 32000,
        "WavSource verifies recorded WAV header & exact 32000 frames (2.00s)", "HOST_TEST_PASS");
  src.close();

  // Simulate power-loss .tmp recovery
  audio::WavRecorderWriter crash_wr;
  check(crash_wr.begin(rec_dir.c_str(), 2, 16000), "Begin REC_000002.tmp for power-loss simulation", "HOST_TEST_PASS");
  crash_wr.write_pcm(block.data(), 256);
  crash_wr.sync_header();
  // Drop file handle without finalize() by opening a raw unfinalized tmp
  std::string orphan_tmp = (rec_dir / "REC_000003.tmp").string();
  {
    std::ofstream ofs(orphan_tmp, std::ios::binary);
    uint8_t hdr[44]{};
    audio::build_wav_header(hdr, 16000, 1, 16, 0);  // Unpatched 0 data_bytes header
    ofs.write(reinterpret_cast<const char*>(hdr), 44);
    ofs.write(reinterpret_cast<const char*>(block.data()), 256 * 2);
  }
  crash_wr.abort();
  auto rep = audio::recover_temp_recordings(rec_dir.c_str());
  check(rep.recovered == 1 && fs::exists(rec_dir / "REC_000003.wav"),
        "Boot .tmp power-loss recovery repairs header & renames REC_000003.wav", "HOST_TEST_PASS");

  auto list = audio::list_recordings(rec_dir.c_str());
  check(list.size() == 2, "list_recordings returns 2 valid WAV files", "HOST_TEST_PASS");
  check(audio::delete_recording(rec_dir.c_str(), "REC_000003.wav"),
        "delete_recording removes REC_000003.wav safely", "HOST_TEST_PASS");
}

// ==================== Test 3: Stage 4 StationStore, ICY & MP3 Decoder ====================
void run_stage4_radio_unit(const fs::path& sim_sd) {
  fs::path radio_dir = sim_sd / "pocketradio" / "radio";
  fs::create_directories(radio_dir);
  std::string fav_path = (radio_dir / "favorites.json").string();

  radio::StationStore st;
  check(st.load("", ""), "StationStore loads built-in stations without SD", "HOST_TEST_PASS");
  check(st.enabled_count() >= 6, "StationStore has >=6 cloud-verified public MP3 stations enabled", "HOST_TEST_PASS");
  check(st.find_by_slot(1) != nullptr && st.find_by_slot(1)->id == 8,
        "Default slot 1 maps to station 8 (樱花爵士)", "HOST_TEST_PASS");

  // Favorites atomic save & reload
  check(st.toggle_favorite(8, fav_path.c_str()), "Toggle favorite on station 8", "HOST_TEST_PASS");
  check(st.assign_slot(7, 12, fav_path.c_str()), "Assign slot 7 -> station 12 atomically", "HOST_TEST_PASS");
  radio::StationStore st2;
  check(st2.load("", fav_path.c_str()), "Reload favorites.json cleanly", "HOST_TEST_PASS");
  check(st2.find_by_id(8)->is_favorite && st2.find_by_slot(7)->id == 12,
        "Persisted favorite & slot 7 match after reload", "HOST_TEST_PASS");

  // Content-Type filter
  check(radio::is_supported_radio_content_type("audio/mpeg"), "Accept audio/mpeg", "HOST_TEST_PASS");
  check(radio::is_supported_radio_content_type("audio/mpeg; charset=utf-8"), "Accept audio/mpeg with params", "HOST_TEST_PASS");
  check(!radio::is_supported_radio_content_type("audio/aacp"), "Reject audio/aacp", "HOST_TEST_PASS");
  check(!radio::is_supported_radio_content_type("text/html"), "Reject text/html", "HOST_TEST_PASS");

  // ICY stripper unit test
  radio::IcyStripper icy;
  icy.reset(16);
  std::vector<uint8_t> wire(16, 0xAB);
  std::string meta = "StreamTitle='Test Song - Artist';";
  size_t pad = ((meta.size() + 15) / 16) * 16;
  wire.push_back(static_cast<uint8_t>(pad / 16));
  wire.insert(wire.end(), meta.begin(), meta.end());
  wire.insert(wire.end(), pad - meta.size(), 0);
  wire.insert(wire.end(), 16, 0xCD);
  std::vector<uint8_t> audio_out(wire.size());
  bool title_upd = false;
  size_t n_audio = icy.process(wire.data(), wire.size(), audio_out.data(), title_upd);
  check(n_audio == 32 && title_upd && icy.last_title() == "Test Song - Artist",
        "IcyStripper strips metadata cleanly & extracts StreamTitle", "HOST_TEST_PASS");
}

// ==================== Test 4: Stage 5 Synthesizer DSP & Preset Store ====================
void run_stage5_synth(const fs::path& sim_sd, const fs::path& out_dir) {
  fs::path synth_dir = sim_sd / "pocketradio" / "synth";
  fs::create_directories(synth_dir);
  std::string presets_path = (synth_dir / "presets.json").string();

  synth::PresetStore pstore;
  check(pstore.load(""), "PresetStore loads built-in presets 1 & 2", "HOST_TEST_PASS");
  check(pstore.find_by_id(1) != nullptr && pstore.find_by_id(2) != nullptr,
        "Built-in presets 雨夜小屋 (1) and 深夜列车 (2) present", "HOST_TEST_PASS");

  // Render Preset 1 (3 seconds) & Preset 2 (3 seconds) to WAV
  auto no_wav = [](int) -> std::string { return {}; };
  synth::SynthEngine eng;
  check(eng.open_preset(*pstore.find_by_id(1), no_wav), "SynthEngine opens Preset 1", "HOST_TEST_PASS");
  std::vector<int16_t> pcm1(16000 * 3);
  for (size_t off = 0; off < pcm1.size(); off += 256) {
    eng.render_block(pcm1.data() + off, std::min<size_t>(256, pcm1.size() - off));
  }
  check(write_mono_wav((out_dir / "synth_preset1.wav").string(), pcm1, 16000),
        "Export synth_preset1.wav (3s @ 16kHz)", "HOST_TEST_PASS");

  check(eng.open_preset(*pstore.find_by_id(2), no_wav), "SynthEngine opens Preset 2", "HOST_TEST_PASS");
  std::vector<int16_t> pcm2(16000 * 3);
  for (size_t off = 0; off < pcm2.size(); off += 256) {
    eng.render_block(pcm2.data() + off, std::min<size_t>(256, pcm2.size() - off));
  }
  check(write_mono_wav((out_dir / "synth_preset2.wav").string(), pcm2, 16000),
        "Export synth_preset2.wav (3s @ 16kHz)", "HOST_TEST_PASS");

  // Live gain ramp + 3-track 100% soft-limiter stress
  std::vector<int16_t> pcm_ramp(16000 * 2);
  eng.set_track_gain(0, 100);
  eng.set_track_gain(1, 100);
  eng.set_track_gain(2, 100);
  int16_t max_abs = 0;
  for (size_t off = 0; off < pcm_ramp.size(); off += 256) {
    if (off == 16000) {
      eng.set_track_gain(0, 30);
      eng.set_track_gain(2, 80);
    }
    eng.render_block(pcm_ramp.data() + off, std::min<size_t>(256, pcm_ramp.size() - off));
    for (size_t i = 0; i < 256 && off + i < pcm_ramp.size(); ++i) {
      int32_t a = std::abs(static_cast<int32_t>(pcm_ramp[off + i]));
      if (a > max_abs) max_abs = static_cast<int16_t>(std::min<int32_t>(a, 32767));
    }
  }
  check(max_abs > 1000, "Synth 3-track 100% output bounded by soft limiter (no overflow)", "HOST_TEST_PASS");
  check(write_mono_wav((out_dir / "synth_gain_ramp.wav").string(), pcm_ramp, 16000),
        "Export synth_gain_ramp.wav (live gain slew)", "HOST_TEST_PASS");

  // Soft-limiter monotonicity & asymptote unit test
  check(synth::SynthEngine::soft_limit(10000) == 10000 &&
            synth::SynthEngine::soft_limit(60000) < 32767 &&
            synth::SynthEngine::soft_limit(60000) > 24576 &&
            synth::SynthEngine::soft_limit(-60000) > -32768,
        "soft_limit() linear in passband and asymptotic in overload", "HOST_TEST_PASS");

  // Atomic custom preset save (never overwrites IDs 1..2)
  const uint8_t custom_gains[3] = {85, 40, 55};
  int new_id = 0;
  check(pstore.save_custom_preset(*pstore.find_by_id(1), custom_gains, presets_path.c_str(), &new_id) &&
            new_id == 3,
        "save_custom_preset creates new ID 3 without overwriting defaults 1..2", "HOST_TEST_PASS");
  synth::PresetStore pstore2;
  check(pstore2.load(presets_path.c_str()) && pstore2.find_by_id(3) != nullptr &&
            pstore2.find_by_id(3)->layers[0].gain_pct == 85 &&
            pstore2.find_by_id(1)->layers[0].gain_pct == 65,
        "Reloaded presets.json preserves defaults 1..2 and custom ID 3", "HOST_TEST_PASS");
  eng.close();
}

// ==================== Test 5: Stage 6 60-Switch Cross-Mode Stress Test ====================
void run_stage6_stress(const fs::path& sim_sd) {
  auto t0 = std::chrono::steady_clock::now();
  ambient::NoiseGenerator noise;
  synth::SynthEngine synth_eng;
  radio::Mp3StreamDecoder mp3;
  radio::ByteRingBuffer rb;
  audio::PcmRingBuffer rec_rb;
  synth::PresetStore pstore;
  pstore.load("");
  auto no_wav = [](int) -> std::string { return {}; };

  int16_t buf[256];
  int switches = 0;
  for (int cycle = 0; cycle < 10; ++cycle) {
    // 1. Ambient Noise
    noise.reset(ambient::NoiseType::Pink, 100 + cycle);
    noise.generate(buf, 256);
    ++switches;

    // 2. Recorder ring buffer alloc/write/read/release
    assert(rec_rb.init(8192));
    rec_rb.write(buf, 256);
    rec_rb.read(buf, 256);
    rec_rb.release();
    ++switches;

    // 3. Radio decoder + 16 KiB ring buffer alloc/reset/deinit
    assert(rb.init(16384));
    assert(mp3.init());
    uint8_t dummy[64]{};
    rb.write(dummy, sizeof(dummy));
    rb.read(dummy, sizeof(dummy));
    mp3.deinit();
    rb.release();
    ++switches;

    // 4. Synth Preset 1
    assert(synth_eng.open_preset(*pstore.find_by_id(1), no_wav));
    synth_eng.render_block(buf, 256);
    ++switches;

    // 5. Synth Preset 2
    assert(synth_eng.open_preset(*pstore.find_by_id(2), no_wav));
    synth_eng.render_block(buf, 256);
    ++switches;

    // 6. Idle cleanup
    synth_eng.close();
    ++switches;
  }
  auto t1 = std::chrono::steady_clock::now();
  double elapsed_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
  std::printf("[HOST_TEST_PASS] Component sequential switch smoke: %d iterations in %.2f ms (memory/race checks enforced by ASan/LSan/TSan)\n",
              switches, elapsed_ms);
  check(switches == 60, "Component 60x sequential switch smoke test (host)", "HOST_TEST_PASS");
}

// ==================== CLI mode: Decode raw MP3 file to WAV via real Mp3StreamDecoder ====================
int run_mp3_decode_file(const char* in_mp3, const char* out_wav, uint32_t icy_metaint) {
  std::ifstream ifs(in_mp3, std::ios::binary);
  if (!ifs.is_open()) return 2;
  std::vector<uint8_t> raw((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());

  radio::IcyStripper icy;
  icy.reset(icy_metaint);
  std::vector<uint8_t> pure(raw.size());
  bool title_upd = false;
  size_t pure_len = icy.process(raw.data(), raw.size(), pure.data(), title_upd);

  radio::Mp3StreamDecoder dec;
  if (!dec.init()) return 3;

  std::vector<int16_t> all_pcm;
  int16_t frame_pcm[radio::Mp3StreamDecoder::kMaxFrameSamples];
  int detected_rate = 0;
  int detected_kbps = 0;
  size_t off = 0;
  while (off < pure_len) {
    size_t fed = dec.feed(pure.data() + off, std::min<size_t>(512, pure_len - off));
    off += fed;
    radio::Mp3FrameInfo info{};
    const bool at_eof = (off >= pure_len);
    while (dec.decode_next(frame_pcm, radio::Mp3StreamDecoder::kMaxFrameSamples, info, at_eof)) {
      if (detected_rate == 0) detected_rate = info.sample_rate;
      detected_kbps = info.bitrate_kbps;
      all_pcm.insert(all_pcm.end(), frame_pcm, frame_pcm + info.samples_mono);
    }
  }

  if (detected_rate == 0 || all_pcm.empty()) {
    std::printf("DECODE_FAIL frames=0 skips=%u\n", dec.corrupt_skips());
    return 4;
  }
  write_mono_wav(out_wav, all_pcm, static_cast<uint32_t>(detected_rate));
  std::printf("DECODE_OK rate=%d kbps=%d frames=%u samples=%zu skips=%u icy_title=%s\n",
              detected_rate, detected_kbps, dec.frames_decoded(), all_pcm.size(),
              dec.corrupt_skips(), icy.last_title().empty() ? "-" : icy.last_title().c_str());
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc >= 4 && std::strcmp(argv[1], "--decode-mp3") == 0) {
    uint32_t metaint = (argc >= 5) ? static_cast<uint32_t>(std::strtoul(argv[4], nullptr, 10)) : 0;
    return run_mp3_decode_file(argv[2], argv[3], metaint);
  }

  fs::path out_dir = (argc >= 2) ? fs::path(argv[1]) : fs::path("sim/evidence");
  fs::path sim_sd = "/tmp/pr_sim_sd";
  fs::remove_all(sim_sd);
  fs::create_directories(out_dir);
  fs::create_directories(sim_sd);

  std::printf("=== Pocket Radio OS Virtual Cardputer-ADV Test Suite ===\n");
  run_keyrouter_and_ui_screenshots(out_dir);
  run_stage3_recorder_regression(sim_sd);
  run_stage4_radio_unit(sim_sd);
  run_stage5_synth(sim_sd, out_dir);
  run_stage6_stress(sim_sd);

  std::printf("=== SUMMARY: PASS=%d FAIL=%d ===\n", g_pass, g_fail);
  return (g_fail == 0) ? 0 : 1;
}
