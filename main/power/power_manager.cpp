#include "power/power_manager.h"
#include "power/power_logic.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sys/stat.h>
#include <unistd.h>

#include "audio/audio_engine.h"
#include "board/board.h"
#include "cJSON.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "net/wifi_manager.h"
#include "state/app_state.h"
#include "storage/sd_manager.h"
#include "ui/ui_manager.h"

namespace power {

static const char* TAG = "power_mgr";
static constexpr const char* kSettingsPath = "/sd/pocketradio/config/settings.json";
static constexpr const char* kSettingsTmp  = "/sd/pocketradio/config/settings.json.tmp";
static constexpr const char* kSettingsBak  = "/sd/pocketradio/config/settings.json.bak";
static constexpr int64_t kSaveDebounceMs = 5000;

static int64_t s_sleep_deadline_us = 0;
static uint16_t s_last_fade_q15 = 32768;
static bool s_settings_dirty = false;
static int64_t s_dirty_since_ms = 0;
static int64_t s_last_imu_ms = 0;
static int64_t s_last_sleep_ui_sec = -1;
static int s_ps_mode = -1;

static power::ImuSample to_imu_sample(const board::ImuData& d) {
  return {d.valid, d.ax, d.ay, d.az, d.gx, d.gy, d.gz};
}

static void check_motion_wake(int64_t now_ms, bool is_playing) {
  (void)is_playing;
  static board::ImuData prev_imu{};
  static board::ImuData rest_imu{};
  static int motion_hits = 0;

  auto& st = state::get();
  if (!st.motion_wake) {
    motion_hits = 0;
    prev_imu = {};
    rest_imu = {};
    return;
  }
  board::ImuData cur = board::read_imu();
  if (!cur.valid) return;

  if (st.screen_on && !st.screen_dimmed) {
    prev_imu = cur;
    rest_imu = cur;
    motion_hits = 0;
    return;
  }

  if (!rest_imu.valid) {
    rest_imu = prev_imu.valid ? prev_imu : cur;
  }

  if (prev_imu.valid) {
    if (is_pickup_motion_sample(to_imu_sample(prev_imu), to_imu_sample(rest_imu), to_imu_sample(cur))) {
      ++motion_hits;
      if (motion_hits >= 2) {
        on_activity(now_ms);
        ui::mark_dirty(true);
        motion_hits = 0;
        prev_imu = cur;
        rest_imu = cur;
        return;
      }
    } else {
      motion_hits = 0;
    }
  }
  prev_imu = cur;
}

void force_sleep_remaining_for_test(int32_t sec) {
  if (sec < 0) sec = 0;
  s_sleep_deadline_us = esp_timer_get_time() + static_cast<int64_t>(sec) * 1000000LL;
  s_last_sleep_ui_sec = -1;
}

static SleepAudioState to_sleep_audio_state(audio::AudioState s) {
  switch (s) {
    case audio::AudioState::Idle: return SleepAudioState::Idle;
    case audio::AudioState::Connecting: return SleepAudioState::Connecting;
    case audio::AudioState::Buffering: return SleepAudioState::Buffering;
    case audio::AudioState::Playing: return SleepAudioState::Playing;
    case audio::AudioState::Paused: return SleepAudioState::Paused;
    case audio::AudioState::Recording:
    case audio::AudioState::Saving:
    case audio::AudioState::Stopping:
      return SleepAudioState::Recording;
    case audio::AudioState::Error: return SleepAudioState::Error;
  }
  return SleepAudioState::Idle;
}

static void update_sleep_timer() {
  const auto ast = audio::AudioEngine::status();
  const auto sas = to_sleep_audio_state(ast.state);
  const auto& st = state::get();
  const int64_t now_us = esp_timer_get_time();

  if (!is_sleep_playback_state(sas)) {
    if (s_sleep_deadline_us != 0) {
      s_sleep_deadline_us = 0;
    }
    if (s_last_fade_q15 != 32768) {
      s_last_fade_q15 = 32768;
      audio::AudioEngine::set_sleep_fade_q15(32768);
    }
    s_last_sleep_ui_sec = -1;
    return;
  }

  // Arm sleep timer once playback first confirms Playing; keep deadline across Buffering/Connecting stalls
  s_sleep_deadline_us = next_sleep_deadline_us(sas, s_sleep_deadline_us, now_us, st.sleep_minutes);

  if (st.sleep_minutes == 0 || s_sleep_deadline_us == 0) {
    if (s_last_fade_q15 != 32768) {
      s_last_fade_q15 = 32768;
      audio::AudioEngine::set_sleep_fade_q15(32768);
    }
    return;
  }

  const int64_t rem_us = s_sleep_deadline_us - now_us;
  if (rem_us <= 0) {
    s_sleep_deadline_us = 0;
    s_last_fade_q15 = 0;
    s_last_sleep_ui_sec = -1;
    audio::AudioEngine::set_sleep_fade_q15(0);
    audio::AudioEngine::stop();
    ESP_LOGI(TAG, "Sleep timer expired -> AudioEngine::stop()");
    return;
  }

  const int64_t fade_us = static_cast<int64_t>(st.fade_out_sec) * 1000000LL;
  uint16_t fade_q15 = 32768;
  if (fade_us > 0 && rem_us < fade_us) {
    const double ratio = static_cast<double>(rem_us) / static_cast<double>(fade_us);
    fade_q15 = static_cast<uint16_t>(std::clamp<int32_t>(static_cast<int32_t>(ratio * 32768.0), 0, 32768));
  }
  if (fade_q15 != s_last_fade_q15) {
    s_last_fade_q15 = fade_q15;
    audio::AudioEngine::set_sleep_fade_q15(fade_q15);
  }

  const int64_t rem_sec = (rem_us + 999999LL) / 1000000LL;
  if (rem_sec != s_last_sleep_ui_sec) {
    s_last_sleep_ui_sec = rem_sec;
    const auto scr = ui::current_screen();
    if (scr == ui::ScreenId::Ambient || scr == ui::ScreenId::Radio || scr == ui::ScreenId::Synth) {
      ui::mark_dirty(true);
    }
  }
}

static bool write_settings_atomic() {
  if (!sd::is_mounted()) return false;

  const auto& st = state::get();
  // Preserve non-Stage-2 settings fields if existing valid file can be parsed
  cJSON* root = nullptr;
  struct stat fst{};
  if (stat(kSettingsPath, &fst) == 0 && fst.st_size > 0 && fst.st_size <= 8192) {
    FILE* rf = fopen(kSettingsPath, "rb");
    if (rf) {
      char* buf = static_cast<char*>(malloc(static_cast<size_t>(fst.st_size) + 1));
      if (buf) {
        size_t nr = fread(buf, 1, static_cast<size_t>(fst.st_size), rf);
        buf[nr] = '\0';
        root = cJSON_Parse(buf);
        free(buf);
      }
      fclose(rf);
    }
  }
  if (!root || !cJSON_IsObject(root)) {
    if (root) cJSON_Delete(root);
    root = cJSON_CreateObject();
  }
  if (!root) return false;

  auto set_num = [&](const char* k, double v) {
    cJSON_DeleteItemFromObject(root, k);
    cJSON_AddNumberToObject(root, k, v);
  };
  auto set_bool = [&](const char* k, bool v) {
    cJSON_DeleteItemFromObject(root, k);
    cJSON_AddBoolToObject(root, k, v);
  };

  set_num("version", 1);
  set_num("brightness_pct", st.brightness_pct);
  set_num("dim_after_sec", st.dim_after_sec);
  set_num("screen_off_after_sec", st.screen_off_sec);
  set_bool("motion_wake", st.motion_wake);
  set_bool("key_wake", true);
  set_num("sleep_minutes", st.sleep_minutes);
  set_num("fade_out_sec", st.fade_out_sec);
  set_num("volume_pct", st.volume_pct);
  set_bool("offline_wifi", st.offline_wifi);
  if (!cJSON_GetObjectItem(root, "bluetooth")) set_bool("bluetooth", false);
  if (!cJSON_GetObjectItem(root, "key_sound")) set_bool("key_sound", false);
  if (!cJSON_GetObjectItem(root, "rgb_led")) set_bool("rgb_led", false);

  char* printed = cJSON_PrintUnformatted(root);
  cJSON_Delete(root);
  if (!printed) return false;

  FILE* wf = fopen(kSettingsTmp, "wb");
  if (!wf) {
    free(printed);
    return false;
  }
  const size_t len = strlen(printed);
  size_t nw = fwrite(printed, 1, len, wf);
  nw += fwrite("\n", 1, 1, wf);
  fflush(wf);
  fsync(fileno(wf));
  fclose(wf);
  free(printed);

  if (nw != len + 1) {
    unlink(kSettingsTmp);
    return false;
  }

  // Rotate previous settings.json -> .bak, then promote .tmp -> settings.json
  unlink(kSettingsBak);
  if (stat(kSettingsPath, &fst) == 0) {
    rename(kSettingsPath, kSettingsBak);
  }
  if (rename(kSettingsTmp, kSettingsPath) != 0) {
    // Attempt rollback from .bak
    if (stat(kSettingsBak, &fst) == 0) {
      rename(kSettingsBak, kSettingsPath);
    }
    return false;
  }
  ESP_LOGI(TAG, "Settings persisted atomically to SD");
  return true;
}

void init() {
  s_sleep_deadline_us = 0;
  s_last_fade_q15 = 32768;
  s_settings_dirty = false;
  s_dirty_since_ms = 0;
  s_last_imu_ms = 0;
  s_ps_mode = -1;
}

void on_activity(int64_t now_ms) {
  state::touch_activity(now_ms);
}

void on_playback_started() {
  const auto& st = state::get();
  if (st.sleep_minutes > 0) {
    s_sleep_deadline_us = esp_timer_get_time() + static_cast<int64_t>(st.sleep_minutes) * 60LL * 1000000LL;
  } else {
    s_sleep_deadline_us = 0;
  }
  s_last_fade_q15 = 32768;
  audio::AudioEngine::set_sleep_fade_q15(32768);
}

void on_playback_stopped() {
  s_sleep_deadline_us = 0;
  s_last_fade_q15 = 32768;
  s_last_sleep_ui_sec = -1;
}

void on_sleep_minutes_changed() {
  const auto ast = audio::AudioEngine::status();
  if (is_sleep_playback_state(to_sleep_audio_state(ast.state))) {
    on_playback_started();
  }
}

int32_t sleep_remaining_sec() {
  const auto& st = state::get();
  if (st.sleep_minutes == 0 || s_sleep_deadline_us == 0) return -1;
  const int64_t rem_us = s_sleep_deadline_us - esp_timer_get_time();
  if (rem_us <= 0) return 0;
  return static_cast<int32_t>((rem_us + 999999LL) / 1000000LL);
}

void mark_settings_dirty() {
  s_settings_dirty = true;
  s_dirty_since_ms = esp_timer_get_time() / 1000;
}

void flush_settings_if_due(int64_t now_ms, bool force) {
  if (!s_settings_dirty) return;
  if (!force && (now_ms - s_dirty_since_ms < kSaveDebounceMs)) return;
  if (!sd::is_mounted()) return;
  if (write_settings_atomic()) {
    s_settings_dirty = false;
  } else {
    // Back off 5s before retrying
    s_dirty_since_ms = now_ms;
  }
}

void sync_wifi_power_policy() {
  const auto& st = state::get();
  const auto wsnap = net::snapshot();
  if (st.offline_wifi) {
    if (wsnap.enabled) {
      net::set_enabled(false);  // Stops Wi-Fi without erasing NVS creds
    }
    s_ps_mode = -1;
    return;
  }
  if (wsnap.enabled && !wsnap.scanning) {
    const auto ast = audio::AudioEngine::status();
    const bool radio_active = (ast.source_kind == audio::SourceKind::Radio) &&
                              (ast.state == audio::AudioState::Connecting ||
                               ast.state == audio::AudioState::Buffering ||
                               ast.state == audio::AudioState::Playing);
    const wifi_ps_type_t want_ps = radio_active ? WIFI_PS_NONE : WIFI_PS_MIN_MODEM;
    if (static_cast<int>(want_ps) != s_ps_mode) {
      if (esp_wifi_set_ps(want_ps) == ESP_OK) {
        s_ps_mode = static_cast<int>(want_ps);
      }
    }
  } else {
    s_ps_mode = -1;
  }
}

void tick(int64_t now_ms) {
  state::update_power_timers(now_ms);
  update_sleep_timer();

  if (now_ms - s_last_imu_ms >= 160) {
    s_last_imu_ms = now_ms;
    check_motion_wake(now_ms, audio::AudioEngine::is_playing_or_paused());
  }

  flush_settings_if_due(now_ms, false);
  sync_wifi_power_policy();
}

}  // namespace power
