#pragma once

#include <cstddef>
#include <cstdint>

namespace audio {

enum class AudioState : uint8_t {
  Idle = 0,
  Connecting,
  Buffering,
  Playing,
  Paused,
  Recording,
  Saving,
  Stopping,
  Error,
};

enum class SourceKind : uint8_t {
  None = 0,
  Ambient,
  RecordingCapture,
  RecordingPlayback,
  Radio,
  Synth,
};

struct AudioStatus {
  AudioState state = AudioState::Idle;
  SourceKind source_kind = SourceKind::None;
  int active_ambient_id = 0;     // Authoritative confirmed playing/paused ambient ID (0 when stopped/error)
  int requested_ambient_id = 0;  // Last requested ambient ID (for Buffering/Error display)
  uint32_t ambient_req_seq = 0;  // Monotonic request counter
  uint32_t sample_rate = 16000;
  uint32_t underrun_count = 0;
  uint64_t elapsed_ms = 0;
  uint64_t duration_ms = 0;
  uint32_t stack_hwm = 0;
  const char* error_i18n_key = nullptr;

  // Stage 3 recorder telemetry
  bool record_paused = false;
  uint32_t rec_index = 0;
  uint32_t rec_bytes_written = 0;
  uint32_t rec_overflow_count = 0;
  uint16_t rec_peak_level = 0;
  char active_filename[48]{};
  char last_saved_filename[48]{};
  int boot_recovered_count = 0;

  // Stage 4 network radio telemetry
  int active_radio_id = 0;
  int requested_radio_id = 0;
  uint16_t radio_bitrate_kbps = 0;
  uint8_t radio_buf_pct = 0;
  uint8_t radio_reconnect_count = 0;
  char radio_station_name[48]{};
  char radio_stream_title[64]{};

  // Stage 5 sound synthesizer telemetry
  int active_synth_preset_id = 0;
  int requested_synth_preset_id = 0;
  uint8_t synth_gains[3] = {65, 25, 20};
};

class AudioEngine {
 public:
  static constexpr size_t kWaveformBars = 40;

  static bool init(uint8_t initial_volume_pct);

  // Ambient playback (Stage 2)
  static bool start_ambient(int id);

  // Recorder capture & playback (Stage 3)
  static bool start_record();
  static void stop_record();
  static bool start_record_file_play(const char* filename);
  static void set_boot_recovered_count(int count);

  // Network radio playback (Stage 4)
  static bool start_radio(int station_id);
  static bool start_radio_url(const char* url, const char* label = nullptr);

  // Sound synthesizer playback (Stage 5)
  static bool start_synth(int preset_id);
  static void set_synth_track_gain(int track_idx, uint8_t pct);

  // Shared transport & volume controls
  static void toggle_pause();
  static void pause();
  static void stop();
  static bool stop_and_wait_idle(uint32_t timeout_ms = 3000);
  static void set_volume(uint8_t pct);
  static void set_sleep_fade_q15(uint16_t q15);

  static AudioStatus status();
  static bool is_playing_or_paused();
  static bool is_recording();
  static bool has_live_rec_zombie();
  static bool has_live_zombie();
  static void get_waveform(uint8_t* out_bars, size_t count);
};

}  // namespace audio
