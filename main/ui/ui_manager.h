#pragma once

#include <M5GFX.h>
#include <cstdint>
#include "input/key_router.h"
#include "net/wifi_manager.h"

namespace ui {

enum class ScreenId : uint8_t {
  Home = 0,
  Radio,
  Ambient,
  Recorder,
  Synth,
  Settings,
  KbdDiag,
  Wifi,
  SdCard,
  Battery,
  About,
  Help,
};

// Shared 240x24 row strip sprite (11,520 B; never full-screen double buffer)
M5Canvas& strip();
void push_strip(int y, int height);

void init();
void mark_dirty(bool full = true);
void mark_status_dirty();
void render_if_needed();

void dispatch(const input::RoutedEvent& ev);
void on_raw_key_diag(const keys::RawKeyEvent& ev);

ScreenId current_screen();
bool is_in_help();
bool is_in_text_input();
void navigate_to(ScreenId scr);
void go_back();

// Common drawing helpers using the 240x24 strip
void draw_status_bar(const char* title, const char* right_badge = nullptr);
void draw_bottom_bar(const char* left_text,
                     const char* right_text,
                     uint16_t left_color = 0,
                     uint16_t right_color = 0);
void draw_list_row(int row_idx,
                   bool selected,
                   const char* left_prefix,
                   const char* label,
                   const char* right_val,
                   int label_x = 10,
                   uint16_t right_color = 0);
void clear_content_area();

// Screen render & input handlers (implemented across screens_*.cpp)
int home_debug_sel();
void render_home();
void handle_home(const input::RoutedEvent& ev);

void radio_screen_enter();
void radio_toggle_or_start_selected();
int radio_debug_subview();
int radio_debug_cursor();
void render_radio();
void handle_radio(const input::RoutedEvent& ev);

void ambient_screen_enter();
void ambient_toggle_or_start_selected();
int ambient_debug_subview();
int ambient_debug_preview_id();
void render_ambient();
void handle_ambient(const input::RoutedEvent& ev);

void recorder_screen_enter();
void recorder_toggle_or_start_selected();
void recorder_refresh_live_region();
int recorder_debug_subview();
void render_recorder();
void handle_recorder(const input::RoutedEvent& ev);

void synth_screen_enter();
void synth_toggle_or_start_selected();
int synth_debug_focus_row();
int synth_debug_preset_idx();
void render_synth();
void handle_synth(const input::RoutedEvent& ev);

int settings_debug_sel();
void render_settings();
void handle_settings(const input::RoutedEvent& ev);

void render_kbd_diag();
void handle_kbd_diag(const input::RoutedEvent& ev);

void battery_screen_enter();
void render_battery();
void handle_battery(const input::RoutedEvent& ev);
void battery_refresh_live_region(int64_t now_ms);

void render_about();
void handle_about(const input::RoutedEvent& ev);

void render_help(int page, int sel_row, bool from_input);
int help_page_count(bool from_input);

void wifi_screen_enter();
bool wifi_screen_in_text_input();
void wifi_screen_reset_buffers();
int wifi_debug_subview();
int wifi_debug_edit_len();
void render_wifi();
void handle_wifi(const input::RoutedEvent& ev);

void sd_screen_enter();
int sd_debug_subview();
void render_sd();
void handle_sd(const input::RoutedEvent& ev);

void format_debug_status(char* buf, size_t sz);

}  // namespace ui
