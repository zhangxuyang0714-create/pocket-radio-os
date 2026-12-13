#pragma once

#include <cstdint>

namespace power {

void init();
void tick(int64_t now_ms);

// User / key activity (wakes screen & resets dim/off timers)
void on_activity(int64_t now_ms);

// Sleep timer management (independent monotonic esp_timer_get_time() clock)
void on_playback_started();
void on_playback_stopped();
void on_sleep_minutes_changed();
int32_t sleep_remaining_sec();  // < 0 when unlimited / inactive
void force_sleep_remaining_for_test(int32_t sec);

// Debounced (5s) atomic persistence to /sd/pocketradio/config/settings.json
void mark_settings_dirty();
void flush_settings_if_due(int64_t now_ms, bool force = false);

// Apply Wi-Fi power-save policy (WIFI_PS_MIN_MODEM when idle, or stop if offline_wifi=true)
void sync_wifi_power_policy();

}  // namespace power
