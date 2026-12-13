#include "audio/audio_engine.h"

#include <M5Unified.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <string>

#include "ambient/ambient_library.h"
#include "ambient/noise_generator.h"
#include "ambient/wav_source.h"
#include "audio/session_lifecycle.h"
#include "audio/wav_recorder.h"
#include "board/board.h"
#include "driver/gpio.h"
#include "driver/i2s_std.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_tls.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "net/wifi_manager.h"
#include "radio/icy_mp3_decoder.h"
#include "radio/station_store.h"
#include "storage/sd_manager.h"
#include "synth/preset_store.h"
#include "synth/synth_engine.h"
#include "ui/i18n_zh.h"
#include "ui/ui_manager.h"

namespace audio {

static const char* TAG = "audio_eng";

static constexpr gpio_num_t kPinBclk = GPIO_NUM_41;
static constexpr gpio_num_t kPinWs   = GPIO_NUM_43;
static constexpr gpio_num_t kPinDout = GPIO_NUM_42;
static constexpr gpio_num_t kPinDin  = GPIO_NUM_46;
static constexpr size_t kBlockFrames = 256;
static constexpr uint32_t kTaskStackBytes = 10240;
static constexpr UBaseType_t kTaskPrio = 6;

static constexpr size_t kRecRingSamples = 8192;          // 16 KiB (~512 ms @ 16kHz mono)
static constexpr uint32_t kRecWriterStackBytes = 4096;
static constexpr UBaseType_t kRecWriterPrio = 4;
static constexpr uint32_t kRecSyncIntervalBytes = kRecSampleRate * kRecFrameBytes * 5u;  // ~5s

// Stage 4 network radio constants (no-PSRAM bounded memory budget, 4 KiB paged ring)
static constexpr size_t kRadioRingBytesHttp = 49152;      // 12x4 KiB pages (~1.2s @ 320k / ~3.0s @ 128k HTTP)
static constexpr size_t kRadioRingBytesHttps = 32768;     // 8x4 KiB pages (~2.0s @ 128 kbps HTTPS)
static constexpr size_t kRadioRingBytesFallback = 16384;  // 4x4 KiB OOM fallback
static constexpr size_t kNetReadChunk = 1536;
static constexpr uint32_t kRadioNetStackBytes = 8192;
static constexpr UBaseType_t kRadioNetPrio = 5;
static constexpr int kRadioHttpConnectTimeoutMs = 3500;
static constexpr int kRadioHttpReadTimeoutMs = 2400;
static constexpr uint32_t kRadioStopTimeoutMs = 5000;
static constexpr uint32_t kRecStopTimeoutMs = 3000;

enum class CmdType : uint8_t {
  StartAmbient = 0,
  StartRecord,
  StopRecord,
  StartRecordFilePlay,
  StartRadio,
  StartRadioUrl,
  StartSynth,
  SetSynthTrackGain,
  TogglePause,
  Pause,
  Stop,
  SetVolume,
  SetSleepFadeQ15,
};

struct AudioCmd {
  CmdType type;
  int arg_int;
  int arg_int2;
  char arg_str[48];
};

static QueueHandle_t s_cmd_q = nullptr;
static SemaphoreHandle_t s_status_mtx = nullptr;
static TaskHandle_t s_task = nullptr;
static AudioStatus s_status{};

static i2s_chan_handle_t s_tx_chan = nullptr;
static i2s_chan_handle_t s_rx_chan = nullptr;
static bool s_tx_enabled = false;
static bool s_rx_enabled = false;
static uint32_t s_cur_sample_rate = 0;

static ambient::WavSource s_wav;
static ambient::NoiseGenerator s_noise;
static ambient::ItemKind s_active_kind = ambient::ItemKind::Noise;
static SourceKind s_source_kind = SourceKind::None;
static uint16_t s_source_gain_q15 = 26214;
static uint8_t s_volume_pct = 50;
static uint16_t s_sleep_fade_q15 = 32768;

// Software ~20ms anti-pop envelope
static int32_t s_fade_cur_q15 = 0;
static int32_t s_fade_step_q15 = 100;
static bool s_fading_out = false;
static AudioState s_fade_target_state = AudioState::Idle;

static int64_t s_play_start_us = 0;
static uint64_t s_accum_play_ms = 0;
static uint64_t s_play_duration_ms = 0;

// Shared session lifecycle guard (P0-01 / P0-02): prevents resource release
// or new session start while any previous worker task has not confirmed exit.
static SessionZombieGuard s_zombie_guard;

static void freertos_signal_sem(void* sig) {
  if (sig) xSemaphoreGive(static_cast<SemaphoreHandle_t>(sig));
}
static void freertos_destroy_sem(void* sig) {
  if (sig) vSemaphoreDelete(static_cast<SemaphoreHandle_t>(sig));
}

template <typename T>
static std::shared_ptr<T> make_shared_malloc() {
  void* mem = std::calloc(1, sizeof(T));
  if (!mem) return nullptr;
  T* obj = new (mem) T();
  return std::shared_ptr<T>(obj, [](T* p) {
    if (p) {
      p->~T();
      std::free(p);
    }
  });
}

template <typename T>
static std::shared_ptr<T>* alloc_task_holder(const std::shared_ptr<T>& s) {
  void* mem = std::malloc(sizeof(std::shared_ptr<T>));
  if (!mem) return nullptr;
  return new (mem) std::shared_ptr<T>(s);
}

template <typename T>
static std::shared_ptr<T> take_task_holder(void* arg) {
  auto* holder = static_cast<std::shared_ptr<T>*>(arg);
  if (!holder) return nullptr;
  std::shared_ptr<T> out = *holder;
  holder->~shared_ptr();
  std::free(holder);
  return out;
}

// Stage 3 recorder state (per-session refcounted RecorderSession)
static std::shared_ptr<RecorderSession> s_rec_session;
static bool s_rec_paused = false;
static int s_rec_warmup_blocks = 0;
static int s_wave_decim = 0;
static uint16_t s_wave_block_peak = 0;
static uint8_t s_wave_bars[AudioEngine::kWaveformBars]{};

// Stage 4 network radio state (per-session refcounted RadioSession)
static std::shared_ptr<RadioSession> s_radio_session;
static std::atomic<uint32_t> s_active_radio_gen{0};
static radio::Mp3StreamDecoder s_mp3_dec;
static char s_pending_radio_url[192]{};
static char s_pending_radio_label[48]{};
static char s_radio_last_url[192]{};
static char s_radio_last_fallback_url[192]{};
static char s_radio_last_name[48]{};
static int s_radio_active_id = 0;
static bool s_radio_codec_armed = false;
static bool s_radio_rebuf_mode = false;
static int64_t s_radio_buf_enter_ms = 0;
static int16_t s_radio_pcm_fifo[radio::Mp3StreamDecoder::kMaxFrameSamples]{};
static size_t s_radio_pcm_pos = 0;
static size_t s_radio_pcm_len = 0;

// Stage 5 sound synthesizer state
static synth::SynthEngine s_synth;

static uint16_t volume_pct_to_q15(uint8_t pct) {
  if (pct == 0) return 0;
  if (pct >= 100) return 32768;
  const float norm = static_cast<float>(pct) / 100.0f;
  const float curved = std::pow(norm, 1.5f);
  int32_t q = static_cast<int32_t>(curved * 32768.0f + 0.5f);
  return static_cast<uint16_t>(std::clamp<int32_t>(q, 1, 32768));
}

static void clear_waveform_locked() {
  std::memset(s_wave_bars, 0, sizeof(s_wave_bars));
  s_status.rec_peak_level = 0;
}

static void push_waveform_bar(uint16_t peak) {
  const float norm = std::min(1.0f, static_cast<float>(peak) / 24000.0f);
  const uint8_t pct = static_cast<uint8_t>(std::clamp<int>(
      static_cast<int>(std::sqrt(norm) * 100.0f + 0.5f), 0, 100));
  if (!s_status_mtx) return;
  xSemaphoreTake(s_status_mtx, portMAX_DELAY);
  std::memmove(s_wave_bars, s_wave_bars + 1, sizeof(s_wave_bars) - 1);
  s_wave_bars[AudioEngine::kWaveformBars - 1] = pct;
  s_status.rec_peak_level = peak;
  xSemaphoreGive(s_status_mtx);
}

static void update_status_locked(AudioState st,
                                 SourceKind kind,
                                 int active_id,
                                 uint32_t rate,
                                 const char* err_key,
                                 const char* active_file = nullptr,
                                 int requested_id = -1) {
  if (!s_status_mtx) return;
  xSemaphoreTake(s_status_mtx, portMAX_DELAY);
  s_status.state = st;
  s_status.source_kind = kind;

  if (kind == SourceKind::Ambient) {
    s_status.active_ambient_id = active_id;
    if (requested_id >= 0) {
      s_status.requested_ambient_id = requested_id;
    } else if (st == AudioState::Playing || st == AudioState::Paused) {
      s_status.requested_ambient_id = active_id;
    } else if (st == AudioState::Idle) {
      s_status.requested_ambient_id = 0;
    }
    s_status.active_radio_id = 0;
    s_status.active_synth_preset_id = 0;
  } else if (kind == SourceKind::Radio) {
    s_status.active_radio_id = active_id;
    if (requested_id >= 0) {
      s_status.requested_radio_id = requested_id;
    } else if (st == AudioState::Playing || st == AudioState::Paused) {
      s_status.requested_radio_id = active_id;
    } else if (st == AudioState::Idle) {
      s_status.requested_radio_id = 0;
    }
    s_status.active_ambient_id = 0;
    s_status.requested_ambient_id = 0;
    s_status.active_synth_preset_id = 0;
  } else if (kind == SourceKind::Synth) {
    s_status.active_synth_preset_id = active_id;
    if (requested_id >= 0) {
      s_status.requested_synth_preset_id = requested_id;
    } else if (st == AudioState::Playing || st == AudioState::Paused) {
      s_status.requested_synth_preset_id = active_id;
    } else if (st == AudioState::Idle) {
      s_status.requested_synth_preset_id = 0;
    }
    s_status.active_ambient_id = 0;
    s_status.requested_ambient_id = 0;
    s_status.active_radio_id = 0;
  } else {
    s_status.active_ambient_id = 0;
    s_status.requested_ambient_id = 0;
    s_status.active_radio_id = 0;
    s_status.active_synth_preset_id = 0;
  }

  s_status.sample_rate = rate;
  s_status.error_i18n_key = err_key;
  s_status.duration_ms = s_play_duration_ms;
  s_status.record_paused = (kind == SourceKind::RecordingCapture) ? s_rec_paused : false;

  if (active_file) {
    std::snprintf(s_status.active_filename, sizeof(s_status.active_filename), "%s", active_file);
  } else if (kind != SourceKind::RecordingCapture && kind != SourceKind::RecordingPlayback) {
    s_status.active_filename[0] = '\0';
  }
  if (kind != SourceKind::RecordingCapture) {
    s_status.rec_index = 0;
    s_status.rec_bytes_written = 0;
    s_status.rec_overflow_count = 0;
    clear_waveform_locked();
  }
  if (kind != SourceKind::Radio) {
    s_status.radio_bitrate_kbps = 0;
    s_status.radio_buf_pct = 0;
    s_status.radio_reconnect_count = 0;
    s_status.radio_stream_title[0] = '\0';
  }
  s_status.stack_hwm = s_task ? static_cast<uint32_t>(uxTaskGetStackHighWaterMark(nullptr)) : 0;
  xSemaphoreGive(s_status_mtx);
  ui::mark_dirty(true);
}

// ES8311 DAC playback sequence (no MCLK: uses BCLK as MCLK, must be called AFTER I2S TX starts)
static void codec_on_es8311_dac(uint32_t sample_rate) {
  static constexpr uint8_t kEs8311Addr = 0x18;
  static constexpr uint32_t kFreq = 100000;
  const uint8_t reg02 = (sample_rate == 8000u) ? 0x10 : 0x18;
  const uint8_t dac_osr = (sample_rate <= 16000u) ? 0x20 : 0x10;
  const uint8_t kSeq[][2] = {
      {0x44, 0x08}, {0x44, 0x08}, {0x01, 0x30}, {0x02, 0x00}, {0x03, 0x10},
      {0x04, dac_osr}, {0x05, 0x00}, {0x06, 0x03}, {0x07, 0x00}, {0x08, 0xFF},
      {0x09, 0x0C}, {0x0A, 0x0C}, {0x0B, 0x00}, {0x0C, 0x00}, {0x10, 0x1F},
      {0x11, 0x7F}, {0x00, 0x80}, {0x01, 0xBF}, {0x02, reg02}, {0x0D, 0x01},
      {0x0E, 0x02}, {0x12, 0x00}, {0x13, 0x10}, {0x37, 0x08}, {0x45, 0x00},
      {0x31, 0x00}, {0x32, 0xD3},
  };
  for (const auto& reg : kSeq) {
    board::i2c_lock();
    M5.In_I2C.writeRegister8(kEs8311Addr, reg[0], reg[1], kFreq);
    board::i2c_unlock();
    vTaskDelay(pdMS_TO_TICKS(2));
  }
}

// ES8311 ADC microphone sequence (no MCLK: uses BCLK as MCLK, must be called AFTER I2S RX starts)
static void codec_on_es8311_adc() {
  static constexpr uint8_t kEs8311Addr = 0x18;
  static constexpr uint32_t kFreq = 100000;
  vTaskDelay(pdMS_TO_TICKS(25));

  const uint8_t kSeq[][2] = {
      {0x44, 0x08}, {0x44, 0x08}, {0x01, 0x30}, {0x02, 0x00}, {0x03, 0x10},
      {0x04, 0x20}, {0x05, 0x00}, {0x06, 0x03}, {0x07, 0x00}, {0x08, 0xFF},
      {0x09, 0x0C}, {0x0A, 0x0C}, {0x0B, 0x00}, {0x0C, 0x00}, {0x10, 0x1F},
      {0x11, 0x7F}, {0x00, 0x80}, {0x01, 0xBF}, {0x02, 0x18}, {0x0D, 0x01},
      {0x0E, 0x02}, {0x12, 0x02}, {0x13, 0x00}, {0x31, 0x60}, {0x32, 0x00},
      {0x14, 0x1A}, {0x15, 0x40}, {0x16, 0x24}, {0x17, 0xDF}, {0x1B, 0x0A},
      {0x1C, 0x6A}, {0x45, 0x00},
  };
  for (const auto& reg : kSeq) {
    board::i2c_lock();
    M5.In_I2C.writeRegister8(kEs8311Addr, reg[0], reg[1], kFreq);
    board::i2c_unlock();
    vTaskDelay(pdMS_TO_TICKS(2));
  }
  vTaskDelay(pdMS_TO_TICKS(35));
  board::i2c_lock();
  M5.In_I2C.writeRegister8(kEs8311Addr, 0x0D, 0x01, kFreq);
  const uint8_t r00 = M5.In_I2C.readRegister8(kEs8311Addr, 0x00, kFreq);
  const uint8_t r01 = M5.In_I2C.readRegister8(kEs8311Addr, 0x01, kFreq);
  const uint8_t r0e = M5.In_I2C.readRegister8(kEs8311Addr, 0x0E, kFreq);
  const uint8_t r14 = M5.In_I2C.readRegister8(kEs8311Addr, 0x14, kFreq);
  const uint8_t r15 = M5.In_I2C.readRegister8(kEs8311Addr, 0x15, kFreq);
  const uint8_t r16 = M5.In_I2C.readRegister8(kEs8311Addr, 0x16, kFreq);
  const uint8_t r17 = M5.In_I2C.readRegister8(kEs8311Addr, 0x17, kFreq);
  board::i2c_unlock();
  ESP_LOGI(TAG, "ES8311 ADC on: r00=%02X r01=%02X r0E=%02X r14=%02X r15=%02X r16=%02X r17=%02X",
           r00, r01, r0e, r14, r15, r16, r17);
}

static void shutdown_rx_hardware() {
  if (s_rx_chan) {
    if (s_rx_enabled) {
      i2s_channel_disable(s_rx_chan);
      s_rx_enabled = false;
    }
    i2s_del_channel(s_rx_chan);
    s_rx_chan = nullptr;
  }
  s_cur_sample_rate = 0;
  board::codec_off();
}

static void shutdown_output_hardware() {
  if (s_tx_chan) {
    if (s_tx_enabled) {
      static int16_t zeros[kBlockFrames * 2]{};
      const uint32_t rate = (s_cur_sample_rate > 0) ? s_cur_sample_rate : 16000u;
      const size_t min_frames = std::max<size_t>(kBlockFrames, (rate / 50u));
      size_t sent_frames = 0;
      while (sent_frames < min_frames) {
        size_t written = 0;
        if (i2s_channel_write(s_tx_chan, zeros, sizeof(zeros), &written, pdMS_TO_TICKS(50)) != ESP_OK) {
          break;
        }
        sent_frames += kBlockFrames;
      }
      vTaskDelay(pdMS_TO_TICKS(25));
      i2s_channel_disable(s_tx_chan);
      s_tx_enabled = false;
    }
    i2s_del_channel(s_tx_chan);
    s_tx_chan = nullptr;
  }
  s_cur_sample_rate = 0;
  board::codec_off();
}

static bool ensure_i2s_tx_rate(uint32_t sample_rate) {
  if (s_rx_chan) shutdown_rx_hardware();
  if (s_tx_chan && s_cur_sample_rate == sample_rate) {
    if (!s_tx_enabled) {
      if (i2s_channel_enable(s_tx_chan) != ESP_OK) return false;
      s_tx_enabled = true;
    }
    return true;
  }

  if (!s_tx_chan) {
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan_cfg.dma_desc_num = 10;
    chan_cfg.dma_frame_num = 256;
    chan_cfg.auto_clear = true;
    if (i2s_new_channel(&chan_cfg, &s_tx_chan, nullptr) != ESP_OK) {
      s_tx_chan = nullptr;
      return false;
    }

    i2s_std_config_t std_cfg{};
    std_cfg.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(sample_rate);
    std_cfg.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);
    std_cfg.gpio_cfg = {
        .mclk = I2S_GPIO_UNUSED,
        .bclk = kPinBclk,
        .ws = kPinWs,
        .dout = kPinDout,
        .din = I2S_GPIO_UNUSED,
        .invert_flags = {.mclk_inv = 0, .bclk_inv = 0, .ws_inv = 0},
    };
    if (i2s_channel_init_std_mode(s_tx_chan, &std_cfg) != ESP_OK ||
        i2s_channel_enable(s_tx_chan) != ESP_OK) {
      i2s_del_channel(s_tx_chan);
      s_tx_chan = nullptr;
      return false;
    }
    s_tx_enabled = true;
    s_cur_sample_rate = sample_rate;
    return true;
  }

  if (s_tx_enabled) {
    i2s_channel_disable(s_tx_chan);
    s_tx_enabled = false;
  }
  i2s_std_clk_config_t clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(sample_rate);
  if (i2s_channel_reconfig_std_clock(s_tx_chan, &clk_cfg) != ESP_OK ||
      i2s_channel_enable(s_tx_chan) != ESP_OK) {
    return false;
  }
  s_tx_enabled = true;
  s_cur_sample_rate = sample_rate;
  return true;
}

static bool ensure_i2s_rx_16k() {
  if (s_tx_chan) shutdown_output_hardware();
  if (s_rx_chan) shutdown_rx_hardware();

  gpio_reset_pin(kPinDin);
  gpio_set_direction(kPinDin, GPIO_MODE_INPUT);
  gpio_set_pull_mode(kPinDin, GPIO_PULLDOWN_ONLY);

  i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
  chan_cfg.dma_desc_num = 8;
  chan_cfg.dma_frame_num = 256;
  chan_cfg.auto_clear = true;
  if (i2s_new_channel(&chan_cfg, nullptr, &s_rx_chan) != ESP_OK) {
    s_rx_chan = nullptr;
    return false;
  }

  i2s_std_config_t std_cfg{};
  std_cfg.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(kRecSampleRate);
  std_cfg.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);
  std_cfg.gpio_cfg = {
      .mclk = I2S_GPIO_UNUSED,
      .bclk = kPinBclk,
      .ws = kPinWs,
      .dout = I2S_GPIO_UNUSED,
      .din = kPinDin,
      .invert_flags = {.mclk_inv = 0, .bclk_inv = 0, .ws_inv = 0},
  };
  if (i2s_channel_init_std_mode(s_rx_chan, &std_cfg) != ESP_OK ||
      i2s_channel_enable(s_rx_chan) != ESP_OK) {
    i2s_del_channel(s_rx_chan);
    s_rx_chan = nullptr;
    return false;
  }
  s_rx_enabled = true;
  s_cur_sample_rate = kRecSampleRate;
  return true;
}

// ================= Stage 4 Radio Network Task =================

struct RadioHttpCtx {
  uint32_t icy_metaint = 0;
  char content_type[64]{};
  bool tls_cert_error = false;
};

static esp_err_t radio_http_event_cb(esp_http_client_event_t* evt) {
  auto* ctx = static_cast<RadioHttpCtx*>(evt->user_data);
  if (!ctx) return ESP_OK;

  if (evt->event_id == HTTP_EVENT_ON_HEADER && evt->header_key && evt->header_value) {
    if (strcasecmp(evt->header_key, "icy-metaint") == 0) {
      long v = std::strtol(evt->header_value, nullptr, 10);
      if (v > 0 && v <= 1048576L) {
        ctx->icy_metaint = static_cast<uint32_t>(v);
      }
    } else if (strcasecmp(evt->header_key, "content-type") == 0) {
      std::snprintf(ctx->content_type, sizeof(ctx->content_type), "%s", evt->header_value);
    }
  } else if (evt->event_id == HTTP_EVENT_ERROR && evt->data) {
    auto* tls_err = static_cast<esp_tls_error_handle_t>(evt->data);
    if (tls_err->esp_tls_flags != 0 || tls_err->last_error == ESP_ERR_MBEDTLS_SSL_HANDSHAKE_FAILED) {
      ctx->tls_cert_error = true;
    }
  }
  return ESP_OK;
}

static bool sleep_interruptible_ms(const RadioSession& sess, uint32_t total_ms) {
  uint32_t elapsed = 0;
  while (elapsed < total_ms && !sess.stop_requested.load(std::memory_order_acquire)) {
    vTaskDelay(pdMS_TO_TICKS(50));
    elapsed += 50;
  }
  return !sess.stop_requested.load(std::memory_order_acquire);
}

static void radio_net_task_fn(void* arg) {
  std::shared_ptr<RadioSession> sess = take_task_holder<RadioSession>(arg);
  if (!sess) {
    vTaskDelete(nullptr);
    return;
  }

  auto* raw_buf = static_cast<uint8_t*>(std::malloc(kNetReadChunk));
  auto* audio_buf = static_cast<uint8_t*>(std::malloc(kNetReadChunk));
  if (!raw_buf || !audio_buf) {
    std::free(raw_buf);
    std::free(audio_buf);
    sess->err_key.store(i18n::sd_err_oom, std::memory_order_release);
    sess->eof.store(true, std::memory_order_release);
    sess->notify_exited();
    sess.reset();
    vTaskDelete(nullptr);
    return;
  }

  radio::IcyStripper icy;
  RadioReconnectPolicy policy;
  const char* cur_url = sess->url;
  const char* last_err = i18n::connection_failed;

  while (!sess->stop_requested.load(std::memory_order_acquire)) {
    const uint64_t now_ms = static_cast<uint64_t>(esp_timer_get_time() / 1000);
    if (!(net::snapshot().status == net::WifiStatus::ConnectedIp)) {
      last_err = i18n::network_unavailable;
      const auto dec = policy.on_disconnect_or_error(true, now_ms);
      if (!dec.should_retry) break;
      sess->reconnect_count.store(dec.total_reconnects, std::memory_order_release);
      if (s_status_mtx && s_active_radio_gen.load(std::memory_order_acquire) == sess->generation) {
        xSemaphoreTake(s_status_mtx, portMAX_DELAY);
        if (s_active_radio_gen.load(std::memory_order_acquire) == sess->generation) {
          s_status.radio_reconnect_count = dec.total_reconnects;
        }
        xSemaphoreGive(s_status_mtx);
        ui::mark_dirty(true);
      }
      if (!sleep_interruptible_ms(*sess, dec.backoff_ms)) break;
      cur_url = (dec.use_fallback && sess->fallback_url[0]) ? sess->fallback_url : sess->url;
      continue;
    }

    RadioHttpCtx hctx{};
    esp_http_client_config_t cfg{};
    cfg.url = cur_url;
    cfg.timeout_ms = kRadioHttpConnectTimeoutMs;
    cfg.buffer_size = (std::strncmp(cur_url, "https://", 8) == 0) ? 3072 : 4096;
    cfg.buffer_size_tx = 512;
    cfg.keep_alive_enable = true;
    cfg.keep_alive_idle = 10;
    cfg.keep_alive_interval = 5;
    cfg.keep_alive_count = 3;
    cfg.crt_bundle_attach = esp_crt_bundle_attach;  // TLS verification ALWAYS enabled
    cfg.user_agent = "PocketRadioOS/1.0 (ESP32-S3)";
    cfg.max_redirection_count = 4;
    cfg.event_handler = radio_http_event_cb;
    cfg.user_data = &hctx;

    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) {
      last_err = i18n::sd_err_oom;
      break;
    }
    esp_http_client_set_header(client, "Icy-MetaData", "1");

    bool retryable_err = true;
    esp_err_t err = ESP_OK;
    int status_code = 0;
    for (int hop = 0; hop <= 4 && !sess->stop_requested.load(std::memory_order_acquire); ++hop) {
      hctx.icy_metaint = 0;
      hctx.content_type[0] = '\0';
      err = esp_http_client_open(client, 0);
      if (err != ESP_OK || sess->stop_requested.load(std::memory_order_acquire)) {
        break;
      }
      esp_http_client_fetch_headers(client);
      if (sess->stop_requested.load(std::memory_order_acquire)) {
        esp_http_client_close(client);
        break;
      }
      status_code = esp_http_client_get_status_code(client);
      if ((status_code == 301 || status_code == 302 || status_code == 303 ||
           status_code == 307 || status_code == 308) && hop < 4) {
        ESP_LOGI(TAG, "Radio HTTP redirect %d (hop=%d) gen=%lu",
                 status_code, hop + 1, static_cast<unsigned long>(sess->generation));
        esp_err_t rerr = esp_http_client_set_redirection(client);
        esp_http_client_close(client);
        if (rerr != ESP_OK) {
          err = rerr;
          break;
        }
        continue;
      }
      break;
    }
    if (sess->stop_requested.load(std::memory_order_acquire)) {
      if (err == ESP_OK) esp_http_client_close(client);
      esp_http_client_cleanup(client);
      break;
    }
    if (err != ESP_OK) {
      ESP_LOGW(TAG, "Radio HTTP open failed (%s) gen=%lu url=%s",
               esp_err_to_name(err), static_cast<unsigned long>(sess->generation), cur_url);
      last_err = hctx.tls_cert_error ? i18n::certificate_error : i18n::connection_failed;
      retryable_err = !hctx.tls_cert_error;
      esp_http_client_cleanup(client);
    } else {
      if (status_code < 200 || status_code >= 300) {
        ESP_LOGW(TAG, "Radio HTTP status=%d gen=%lu url=%s",
                 status_code, static_cast<unsigned long>(sess->generation), cur_url);
        last_err = (status_code >= 400) ? i18n::station_unavailable : i18n::connection_failed;
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
      } else if (!radio::is_supported_radio_content_type(hctx.content_type)) {
        ESP_LOGW(TAG, "Radio unsupported Content-Type: %s", hctx.content_type);
        last_err = i18n::format_unsupported;
        retryable_err = false;
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
      } else {
        esp_http_client_set_timeout_ms(client, kRadioHttpReadTimeoutMs);
        icy.reset(hctx.icy_metaint);
        policy.on_connect_ok(static_cast<uint64_t>(esp_timer_get_time() / 1000));
        sess->connected.store(true, std::memory_order_release);
        ESP_LOGI(TAG, "Radio stream connected: gen=%lu status=%d type=%s metaint=%lu",
                 static_cast<unsigned long>(sess->generation), status_code,
                 hctx.content_type[0] ? hctx.content_type : "-",
                 static_cast<unsigned long>(hctx.icy_metaint));

        int eagain_streak = 0;
        int zero_fast_streak = 0;
        bool net_paused_full = false;
        const size_t resume_free_target =
            std::min<size_t>(8192u, std::max<size_t>(kNetReadChunk * 2u, sess->rb.capacity() / 5u));
        while (!sess->stop_requested.load(std::memory_order_acquire)) {
          const size_t free_sp = sess->rb.free_space();
          if (free_sp < kNetReadChunk) {
            net_paused_full = true;
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
          }
          if (net_paused_full) {
            if (free_sp < resume_free_target) {
              vTaskDelay(pdMS_TO_TICKS(10));
              continue;
            }
            net_paused_full = false;
          }
          const int64_t read_t0_ms = esp_timer_get_time() / 1000;
          int rlen = esp_http_client_read(client, reinterpret_cast<char*>(raw_buf), kNetReadChunk);
          const int64_t read_dt_ms = (esp_timer_get_time() / 1000) - read_t0_ms;
          if (rlen > 0) {
            eagain_streak = 0;
            zero_fast_streak = 0;
            bool title_changed = false;
            const size_t audio_n = icy.process(raw_buf, static_cast<size_t>(rlen), audio_buf, title_changed);
            policy.on_audio_bytes(audio_n, static_cast<uint64_t>(esp_timer_get_time() / 1000));
            if (title_changed && s_status_mtx &&
                s_active_radio_gen.load(std::memory_order_acquire) == sess->generation) {
              xSemaphoreTake(s_status_mtx, portMAX_DELAY);
              if (s_active_radio_gen.load(std::memory_order_acquire) == sess->generation) {
                std::snprintf(s_status.radio_stream_title, sizeof(s_status.radio_stream_title),
                              "%s", icy.last_title().c_str());
              }
              xSemaphoreGive(s_status_mtx);
              ui::mark_dirty(true);
            }
            size_t off = 0;
            while (off < audio_n && !sess->stop_requested.load(std::memory_order_acquire)) {
              size_t w = sess->rb.write(audio_buf + off, audio_n - off);
              off += w;
              if (w == 0) vTaskDelay(pdMS_TO_TICKS(5));
            }
          } else if (rlen == -ESP_ERR_HTTP_EAGAIN) {
            zero_fast_streak = 0;
            if (++eagain_streak >= 4) {
              last_err = i18n::connection_failed;
              break;
            }
            continue;
          } else if (rlen == 0) {
            if (esp_http_client_is_complete_data_received(client)) {
              last_err = i18n::connection_failed;
              break;
            }
            if (read_dt_ms >= 100) {
              zero_fast_streak = 0;
              if (++eagain_streak >= 4) {
                last_err = i18n::connection_failed;
                break;
              }
            } else if (++zero_fast_streak >= 8) {
              last_err = i18n::connection_failed;
              break;
            }
            vTaskDelay(pdMS_TO_TICKS(5));
          } else {
            last_err = (net::snapshot().status == net::WifiStatus::ConnectedIp)
                           ? i18n::connection_failed
                           : i18n::network_unavailable;
            break;
          }
        }

        esp_http_client_close(client);
        esp_http_client_cleanup(client);
      }
    }

    if (sess->stop_requested.load(std::memory_order_acquire)) {
      break;
    }

    sess->connected.store(false, std::memory_order_release);
    const auto dec = policy.on_disconnect_or_error(
        retryable_err, static_cast<uint64_t>(esp_timer_get_time() / 1000));
    if (!dec.should_retry) {
      break;
    }
    sess->reconnect_count.store(dec.total_reconnects, std::memory_order_release);
    if (s_status_mtx && s_active_radio_gen.load(std::memory_order_acquire) == sess->generation) {
      xSemaphoreTake(s_status_mtx, portMAX_DELAY);
      if (s_active_radio_gen.load(std::memory_order_acquire) == sess->generation) {
        s_status.radio_reconnect_count = dec.total_reconnects;
      }
      xSemaphoreGive(s_status_mtx);
      ui::mark_dirty(true);
    }
    if (!sleep_interruptible_ms(*sess, dec.backoff_ms)) break;
    cur_url = (dec.use_fallback && sess->fallback_url[0]) ? sess->fallback_url : sess->url;
  }

  std::free(raw_buf);
  std::free(audio_buf);

  if (!sess->stop_requested.load(std::memory_order_acquire)) {
    sess->err_key.store(last_err, std::memory_order_release);
  }
  sess->eof.store(true, std::memory_order_release);
  sess->notify_exited();
  sess.reset();
  vTaskDelete(nullptr);
}

// Returns true iff radio worker confirmed exited cleanly (or none was active).
// On timeout, parks the session in s_zombie_guard WITHOUT freeing its ring buffer
// and returns false so callers enter a safe error state and refuse new sessions.
static bool stop_radio_pipeline() {
  bool clean = true;
  if (s_radio_session) {
    auto sess = std::move(s_radio_session);
    s_active_radio_gen.store(0, std::memory_order_release);
    sess->stop_requested.store(true, std::memory_order_release);

    if (!sess->exited.load(std::memory_order_acquire)) {
      if (sess->done_signal) {
        xSemaphoreTake(static_cast<SemaphoreHandle_t>(sess->done_signal),
                       pdMS_TO_TICKS(kRadioStopTimeoutMs));
      }
    }
    if (!sess->exited.load(std::memory_order_acquire)) {
      ESP_LOGE(TAG, "Radio worker gen=%lu timed out on stop; parking zombie & blocking new sessions",
               static_cast<unsigned long>(sess->generation));
      s_zombie_guard.park_zombie_radio(std::move(sess));
      clean = false;
    }
  }
  s_mp3_dec.deinit();
  s_radio_pcm_pos = 0;
  s_radio_pcm_len = 0;
  s_radio_codec_armed = false;
  s_radio_rebuf_mode = false;
  s_radio_buf_enter_ms = 0;
  return clean && !s_zombie_guard.has_live_radio_zombie();
}

// ================= Stage 3 Recorder Writer Task =================

static void rec_writer_task_fn(void* arg) {
  std::shared_ptr<RecorderSession> sess = take_task_holder<RecorderSession>(arg);
  if (!sess) {
    vTaskDelete(nullptr);
    return;
  }

  auto* chunk_buf = static_cast<int16_t*>(std::malloc(1024u * sizeof(int16_t)));
  if (!chunk_buf) {
    sess->io_error.store(true, std::memory_order_release);
    sess->notify_exited();
    sess.reset();
    vTaskDelete(nullptr);
    return;
  }

  uint32_t since_sync_bytes = 0;
  while (!sess->abandoned_on_timeout.load(std::memory_order_acquire) &&
         (!sess->stop_requested.load(std::memory_order_acquire) || sess->rb.available() > 0)) {
    const size_t avail = sess->rb.available();
    if (avail == 0) {
      vTaskDelay(pdMS_TO_TICKS(10));
      continue;
    }
    const size_t n = sess->rb.read(chunk_buf, std::min<size_t>(avail, 1024u));
    if (n == 0) {
      vTaskDelay(pdMS_TO_TICKS(5));
      continue;
    }
    if (!sess->writer.write_pcm(chunk_buf, n)) {
      sess->io_error.store(true, std::memory_order_release);
      break;
    }
    const uint32_t written = sess->writer.data_bytes();
    sess->written_bytes.store(written, std::memory_order_relaxed);
    since_sync_bytes += static_cast<uint32_t>(n * sizeof(int16_t));

    if (since_sync_bytes >= kRecSyncIntervalBytes) {
      since_sync_bytes = 0;
      if (!sess->writer.sync_header()) {
        sess->io_error.store(true, std::memory_order_release);
        break;
      }
      sd::refresh_space();
      if (!sd::is_mounted() || sd::info().fs_free_bytes < kMinFreeSpaceBytes) {
        sess->low_space.store(true, std::memory_order_release);
        break;
      }
    }
  }

  std::free(chunk_buf);

  // P0-02: If audio_task timed out waiting for us, audio_task did NOT touch
  // writer or rb. Close the file here while preserving the .tmp file on disk
  // for boot recovery.
  if (sess->abandoned_on_timeout.load(std::memory_order_acquire) && sess->writer.is_open()) {
    sess->writer.close_preserve_tmp();
  }

  sess->notify_exited();
  sess.reset();
  vTaskDelete(nullptr);
}

// Returns true iff recording worker confirmed exited cleanly (or none was active).
// On timeout, does NOT touch rb/writer, preserves recoverable .tmp, parks zombie,
// enters safe Error state, and returns false.
static bool stop_and_finalize_recording(const char* override_err_key = nullptr) {
  const bool was_recording = (s_source_kind == SourceKind::RecordingCapture);
  if (!was_recording && !s_rx_chan && !s_rec_session) return !s_zombie_guard.has_live_rec_zombie();

  const char* fname = s_rec_session ? s_rec_session->writer.filename().c_str() : "";
  update_status_locked(AudioState::Saving, SourceKind::RecordingCapture, 0,
                       kRecSampleRate, nullptr, fname);

  shutdown_rx_hardware();
  s_rec_paused = false;
  s_source_kind = SourceKind::None;
  s_accum_play_ms = 0;
  s_play_start_us = 0;
  s_play_duration_ms = 0;

  if (!s_rec_session) {
    update_status_locked(override_err_key ? AudioState::Error : AudioState::Idle,
                         SourceKind::None, 0, kRecSampleRate, override_err_key);
    return !s_zombie_guard.has_live_rec_zombie();
  }

  auto sess = std::move(s_rec_session);
  sess->stop_requested.store(true, std::memory_order_release);

  if (!sess->exited.load(std::memory_order_acquire)) {
    if (sess->done_signal) {
      xSemaphoreTake(static_cast<SemaphoreHandle_t>(sess->done_signal),
                     pdMS_TO_TICKS(kRecStopTimeoutMs));
    }
  }

  if (!sess->exited.load(std::memory_order_acquire)) {
    // P0-02: Worker still blocked in SD write/fsync! Never touch rb or writer.
    sess->abandoned_on_timeout.store(true, std::memory_order_release);
    ESP_LOGE(TAG, "Recorder writer gen=%lu timed out on stop; preserving .tmp & parking zombie",
             static_cast<unsigned long>(sess->generation));
    s_zombie_guard.park_zombie_rec(std::move(sess));
    update_status_locked(AudioState::Error, SourceKind::None, 0, kRecSampleRate,
                         override_err_key ? override_err_key : i18n::rec_write_err);
    return false;
  }

  // Confirmed exited: audio_task now has exclusive ownership of sess->rb & sess->writer.
  if (!sess->io_error.load(std::memory_order_acquire) && sess->writer.is_open()) {
    int16_t tail_buf[256];
    while (sess->rb.available() > 0) {
      size_t n = sess->rb.read(tail_buf, 256);
      if (n == 0) break;
      if (!sess->writer.write_pcm(tail_buf, n)) {
        sess->io_error.store(true, std::memory_order_release);
        break;
      }
    }
  }

  const bool had_io_err = sess->io_error.load(std::memory_order_acquire);
  const bool had_low_space = sess->low_space.load(std::memory_order_acquire);
  const std::string saved_name = sess->writer.filename();
  std::string final_path;
  bool finalized = false;

  if (sess->writer.is_open()) {
    if (sess->writer.data_bytes() > 0 && (!had_io_err || had_low_space)) {
      finalized = sess->writer.finalize(&final_path);
    } else if (sess->writer.data_bytes() > 0) {
      sess->writer.close_preserve_tmp();
    } else {
      sess->writer.abort();
    }
  }

  sess.reset();
  sd::refresh_space();

  if (finalized && s_status_mtx) {
    xSemaphoreTake(s_status_mtx, portMAX_DELAY);
    std::snprintf(s_status.last_saved_filename, sizeof(s_status.last_saved_filename), "%s", saved_name.c_str());
    xSemaphoreGive(s_status_mtx);
  }

  const char* err_key = override_err_key;
  if (!err_key) {
    if (had_low_space) err_key = i18n::low_space;
    else if (had_io_err) err_key = sd::is_mounted() ? i18n::rec_write_err : i18n::card_removed;
    else if (!finalized) err_key = i18n::save_failed;
  }
  update_status_locked(err_key ? AudioState::Error : AudioState::Idle,
                       SourceKind::None, 0, kRecSampleRate, err_key);
  return true;
}

static bool close_current_source() {
  s_wav.close();
  s_synth.close();
  return stop_radio_pipeline();
}

static void start_fade_in(uint32_t sample_rate) {
  const int32_t frames = std::max<int32_t>(1, static_cast<int32_t>(sample_rate / 50u));
  s_fade_step_q15 = std::max<int32_t>(1, 32768 / frames);
  s_fade_cur_q15 = 0;
  s_fading_out = false;
}

static void start_fade_out(uint32_t sample_rate, AudioState target) {
  const int32_t frames = std::max<int32_t>(1, static_cast<int32_t>(sample_rate / 50u));
  s_fade_step_q15 = std::max<int32_t>(1, 32768 / frames);
  s_fading_out = true;
  s_fade_target_state = target;
}

static void finish_stop_or_error(AudioState next_state,
                                 SourceKind next_kind,
                                 int active_id,
                                 const char* err_key,
                                 const char* active_file = nullptr,
                                 int requested_id = -1) {
  const bool clean = close_current_source();
  if (!clean) {
    next_state = AudioState::Error;
    active_id = 0;
    if (!err_key) err_key = i18n::connection_failed;
  }
  shutdown_output_hardware();
  s_fading_out = false;
  s_fade_cur_q15 = 0;
  if (next_state != AudioState::Paused) {
    s_accum_play_ms = 0;
    s_play_start_us = 0;
    s_play_duration_ms = 0;
    s_source_kind = next_kind;
  }
  update_status_locked(next_state, next_kind, active_id,
                       s_cur_sample_rate ? s_cur_sample_rate : 16000u,
                       err_key, active_file, requested_id);
}

static bool stop_any_active_before_switch() {
  if (s_zombie_guard.has_live_zombie()) {
    ESP_LOGW(TAG, "Blocking session switch: previous worker task still exiting");
    return false;
  }
  if (s_source_kind == SourceKind::RecordingCapture || s_rx_chan || s_rec_session) {
    return stop_and_finalize_recording();
  }
  bool clean = true;
  if (s_tx_chan || s_wav.is_open() || s_synth.is_open() || s_radio_session) {
    if (s_tx_enabled && s_tx_chan) {
      int16_t zero_ramp[kBlockFrames * 2]{};
      size_t wr = 0;
      i2s_channel_write(s_tx_chan, zero_ramp, sizeof(zero_ramp), &wr, pdMS_TO_TICKS(30));
    }
    clean = close_current_source();
    shutdown_output_hardware();
    s_fading_out = false;
    s_fade_cur_q15 = 0;
    s_source_kind = SourceKind::None;
    s_play_duration_ms = 0;
  }
  return clean && !s_zombie_guard.has_live_zombie();
}

// ================= Source Start Handlers =================

static void handle_start_ambient(int id) {
  if (!stop_any_active_before_switch()) {
    update_status_locked(AudioState::Error, SourceKind::Ambient, 0, 16000, i18n::amb_audio_err, nullptr, id);
    return;
  }

  ambient::AmbientItem item{};
  if (!ambient::library_copy_by_id(id, item)) {
    finish_stop_or_error(AudioState::Error, SourceKind::Ambient, 0, i18n::file_missing, nullptr, id);
    return;
  }

  uint32_t target_rate = 16000;
  if (item.kind == ambient::ItemKind::Wav) {
    if (!sd::is_mounted()) {
      finish_stop_or_error(AudioState::Error, SourceKind::Ambient, 0, i18n::no_card, nullptr, id);
      return;
    }
    ambient::WavInfo winfo{};
    const auto res = s_wav.open(item.full_path.c_str(), winfo, true);
    if (res != ambient::WavOpenResult::Ok) {
      const char* err = (res == ambient::WavOpenResult::FileMissing) ? i18n::file_missing
                        : (res == ambient::WavOpenResult::FormatUnsupported) ? i18n::format_unsupported
                                                                           : i18n::mount_failed;
      finish_stop_or_error(AudioState::Error, SourceKind::Ambient, 0, err, nullptr, id);
      return;
    }
    target_rate = winfo.sample_rate;
    s_active_kind = ambient::ItemKind::Wav;
  } else {
    s_noise.reset(item.noise_type, 0xA5A50000u ^ static_cast<uint32_t>(id * 7919));
    target_rate = 16000;
    s_active_kind = ambient::ItemKind::Noise;
  }

  s_source_kind = SourceKind::Ambient;
  s_source_gain_q15 = item.gain_q15;
  s_play_duration_ms = 0;
  if (!ensure_i2s_tx_rate(target_rate)) {
    finish_stop_or_error(AudioState::Error, SourceKind::Ambient, 0, i18n::amb_audio_err, nullptr, id);
    return;
  }

  codec_on_es8311_dac(target_rate);
  start_fade_in(target_rate);
  s_accum_play_ms = 0;
  s_play_start_us = esp_timer_get_time();
  update_status_locked(AudioState::Playing, SourceKind::Ambient, id, target_rate, nullptr, nullptr, id);
}

static void handle_start_record_file_play(const char* filename) {
  if (!stop_any_active_before_switch()) {
    update_status_locked(AudioState::Error, SourceKind::RecordingPlayback, 0, 16000, i18n::rec_write_err, filename);
    return;
  }

  if (!sd::is_mounted()) {
    finish_stop_or_error(AudioState::Error, SourceKind::RecordingPlayback, 0, i18n::no_card, filename);
    return;
  }
  if (!is_safe_recording_name(filename)) {
    finish_stop_or_error(AudioState::Error, SourceKind::RecordingPlayback, 0, i18n::file_invalid, filename);
    return;
  }

  const std::string full_path = std::string(kRecordingsDir) + "/" + filename;
  ambient::WavInfo winfo{};
  const auto res = s_wav.open(full_path.c_str(), winfo, false);
  if (res != ambient::WavOpenResult::Ok) {
    const char* err = (res == ambient::WavOpenResult::FileMissing) ? i18n::file_missing
                      : (res == ambient::WavOpenResult::FormatUnsupported) ? i18n::format_unsupported
                                                                           : i18n::mount_failed;
    finish_stop_or_error(AudioState::Error, SourceKind::RecordingPlayback, 0, err, filename);
    return;
  }

  s_active_kind = ambient::ItemKind::Wav;
  s_source_kind = SourceKind::RecordingPlayback;
  s_source_gain_q15 = 32768;
  s_play_duration_ms = s_wav.duration_ms();

  if (!ensure_i2s_tx_rate(winfo.sample_rate)) {
    finish_stop_or_error(AudioState::Error, SourceKind::RecordingPlayback, 0, i18n::amb_audio_err, filename);
    return;
  }

  codec_on_es8311_dac(winfo.sample_rate);
  start_fade_in(winfo.sample_rate);
  s_accum_play_ms = 0;
  s_play_start_us = esp_timer_get_time();
  update_status_locked(AudioState::Playing, SourceKind::RecordingPlayback, 0, winfo.sample_rate, nullptr, filename);
}

static void handle_start_record() {
  if (!stop_any_active_before_switch()) {
    update_status_locked(AudioState::Error, SourceKind::None, 0, kRecSampleRate, i18n::rec_write_err);
    return;
  }

  if (!sd::is_mounted()) {
    update_status_locked(AudioState::Error, SourceKind::None, 0, kRecSampleRate, i18n::no_card);
    return;
  }
  sd::refresh_space();
  if (sd::info().fs_free_bytes < kMinFreeSpaceBytes) {
    update_status_locked(AudioState::Error, SourceKind::None, 0, kRecSampleRate, i18n::low_space);
    return;
  }

  auto sess = make_shared_malloc<RecorderSession>();
  SemaphoreHandle_t done_sem = xSemaphoreCreateBinary();
  if (!sess || !done_sem || !sess->rb.init(kRecRingSamples)) {
    if (done_sem) vSemaphoreDelete(done_sem);
    update_status_locked(AudioState::Error, SourceKind::None, 0, kRecSampleRate, i18n::sd_err_oom);
    return;
  }
  sess->generation = s_zombie_guard.next_rec_gen();
  sess->done_signal = done_sem;
  sess->signal_done_fn = freertos_signal_sem;
  sess->destroy_signal_fn = freertos_destroy_sem;

  const uint32_t next_idx = next_recording_index(kRecordingsDir);
  sess->rec_index = next_idx;
  if (!sess->writer.begin(kRecordingsDir, next_idx, kRecSampleRate)) {
    update_status_locked(AudioState::Error, SourceKind::None, 0, kRecSampleRate, i18n::rec_write_err);
    return;
  }

  if (!ensure_i2s_rx_16k()) {
    sess->writer.abort();
    update_status_locked(AudioState::Error, SourceKind::None, 0, kRecSampleRate, i18n::rec_mic_err);
    return;
  }

  codec_on_es8311_adc();

  auto* arg_holder = alloc_task_holder(sess);
  if (!arg_holder ||
      xTaskCreate(rec_writer_task_fn, "rec_writer", kRecWriterStackBytes,
                  arg_holder, kRecWriterPrio, nullptr) != pdPASS) {
    if (arg_holder) {
      arg_holder->~shared_ptr();
      std::free(arg_holder);
    }
    shutdown_rx_hardware();
    sess->writer.abort();
    update_status_locked(AudioState::Error, SourceKind::None, 0, kRecSampleRate, i18n::sd_err_oom);
    return;
  }

  s_rec_session = std::move(sess);
  s_source_kind = SourceKind::RecordingCapture;
  s_rec_paused = false;
  s_rec_warmup_blocks = 3;
  s_wave_decim = 0;
  s_wave_block_peak = 0;
  s_accum_play_ms = 0;
  s_play_duration_ms = 0;
  s_play_start_us = esp_timer_get_time();

  if (s_status_mtx) {
    xSemaphoreTake(s_status_mtx, portMAX_DELAY);
    clear_waveform_locked();
    s_status.rec_index = next_idx;
    s_status.rec_bytes_written = 0;
    s_status.rec_overflow_count = 0;
    s_status.elapsed_ms = 0;
    xSemaphoreGive(s_status_mtx);
  }

  update_status_locked(AudioState::Recording, SourceKind::RecordingCapture, 0,
                       kRecSampleRate, nullptr, s_rec_session->writer.filename().c_str());
}

static void start_radio_stream_internal(int station_id,
                                        const char* url,
                                        const char* fallback_url,
                                        const char* name) {
  if (!stop_any_active_before_switch()) {
    update_status_locked(AudioState::Error, SourceKind::Radio, 0, 44100, i18n::connection_failed, nullptr, station_id);
    return;
  }

  if (!url || !url[0]) {
    finish_stop_or_error(AudioState::Error, SourceKind::Radio, 0, i18n::not_configured, nullptr, station_id);
    return;
  }
  if (!(net::snapshot().status == net::WifiStatus::ConnectedIp)) {
    finish_stop_or_error(AudioState::Error, SourceKind::Radio, 0, i18n::network_unavailable, nullptr, station_id);
    return;
  }

  auto sess = make_shared_malloc<RadioSession>();
  if (!sess) {
    finish_stop_or_error(AudioState::Error, SourceKind::Radio, 0, i18n::sd_err_oom, nullptr, station_id);
    return;
  }
  sess->generation = s_zombie_guard.next_radio_gen();
  sess->station_id = station_id;
  std::snprintf(sess->url, sizeof(sess->url), "%s", url);
  std::snprintf(sess->fallback_url, sizeof(sess->fallback_url), "%s", fallback_url ? fallback_url : "");
  std::snprintf(sess->station_name, sizeof(sess->station_name), "%s", (name && name[0]) ? name : i18n::radio);

  SemaphoreHandle_t done_sem = xSemaphoreCreateBinary();
  const bool is_https = (std::strncmp(url, "https://", 8) == 0);
  const size_t want_ring = is_https ? kRadioRingBytesHttps : kRadioRingBytesHttp;
  const bool rb_ok = done_sem &&
                     (sess->rb.init(want_ring) ||
                      (!is_https && sess->rb.init(40960)) ||
                      sess->rb.init(kRadioRingBytesFallback));
  if (!rb_ok || !s_mp3_dec.init()) {
    if (done_sem) vSemaphoreDelete(done_sem);
    s_mp3_dec.deinit();
    finish_stop_or_error(AudioState::Error, SourceKind::Radio, 0, i18n::sd_err_oom, nullptr, station_id);
    return;
  }
  sess->done_signal = done_sem;
  sess->signal_done_fn = freertos_signal_sem;
  sess->destroy_signal_fn = freertos_destroy_sem;

  std::snprintf(s_radio_last_url, sizeof(s_radio_last_url), "%s", sess->url);
  std::snprintf(s_radio_last_fallback_url, sizeof(s_radio_last_fallback_url), "%s", sess->fallback_url);
  std::snprintf(s_radio_last_name, sizeof(s_radio_last_name), "%s", sess->station_name);
  s_radio_active_id = station_id;
  s_radio_codec_armed = false;
  s_radio_rebuf_mode = false;
  s_radio_buf_enter_ms = 0;
  s_radio_pcm_pos = 0;
  s_radio_pcm_len = 0;
  s_source_kind = SourceKind::Radio;
  s_source_gain_q15 = 24576;  // ~0.75 headroom for loud broadcast MP3 streams
  s_play_duration_ms = 0;
  s_accum_play_ms = 0;
  s_play_start_us = 0;

  if (s_status_mtx) {
    xSemaphoreTake(s_status_mtx, portMAX_DELAY);
    std::snprintf(s_status.radio_station_name, sizeof(s_status.radio_station_name), "%s", sess->station_name);
    s_status.radio_stream_title[0] = '\0';
    s_status.radio_bitrate_kbps = 0;
    s_status.radio_buf_pct = 0;
    s_status.radio_reconnect_count = 0;
    s_status.underrun_count = 0;
    xSemaphoreGive(s_status_mtx);
  }

  s_active_radio_gen.store(sess->generation, std::memory_order_release);
  auto* arg_holder = alloc_task_holder(sess);
  if (!arg_holder ||
      xTaskCreatePinnedToCore(radio_net_task_fn, "radio_net", kRadioNetStackBytes,
                              arg_holder, kRadioNetPrio, nullptr, 0) != pdPASS) {
    if (arg_holder) {
      arg_holder->~shared_ptr();
      std::free(arg_holder);
    }
    s_active_radio_gen.store(0, std::memory_order_release);
    s_mp3_dec.deinit();
    finish_stop_or_error(AudioState::Error, SourceKind::Radio, 0, i18n::sd_err_oom, nullptr, station_id);
    return;
  }

  s_radio_session = std::move(sess);
  update_status_locked(AudioState::Connecting, SourceKind::Radio, 0, 44100, nullptr, nullptr, station_id);
  ESP_LOGI(TAG, "Radio starting gen=%lu id=%d ring=%u name=%s url=%s",
           static_cast<unsigned long>(s_radio_session->generation),
           station_id,
           static_cast<unsigned>(s_radio_session->rb.capacity()),
           s_radio_session->station_name, s_radio_session->url);
}

static void handle_start_radio(int station_id) {
  const auto* st = radio::store().find_by_id(station_id);
  if (!st || !st->enabled || !st->url[0]) {
    if (!stop_any_active_before_switch()) {
      update_status_locked(AudioState::Error, SourceKind::Radio, 0, 44100, i18n::connection_failed, nullptr, station_id);
      return;
    }
    finish_stop_or_error(AudioState::Error, SourceKind::Radio, 0, i18n::not_configured, nullptr, station_id);
    return;
  }
  start_radio_stream_internal(st->id, st->url, st->fallback_url, st->name);
}

static void handle_start_radio_url() {
  char url[192]{};
  char label[48]{};
  if (s_status_mtx) {
    xSemaphoreTake(s_status_mtx, portMAX_DELAY);
    std::snprintf(url, sizeof(url), "%s", s_pending_radio_url);
    std::snprintf(label, sizeof(label), "%s", s_pending_radio_label);
    xSemaphoreGive(s_status_mtx);
  }
  start_radio_stream_internal(0, url, "", label);
}

static void handle_start_synth(int preset_id) {
  if (!stop_any_active_before_switch()) {
    update_status_locked(AudioState::Error, SourceKind::Synth, 0, synth::kSynthSampleRate, i18n::amb_audio_err, nullptr, preset_id);
    return;
  }

  const auto* p = synth::store().find_by_id(preset_id);
  if (!p) {
    finish_stop_or_error(AudioState::Error, SourceKind::Synth, 0, i18n::file_missing, nullptr, preset_id);
    return;
  }

  auto resolver = [](int source_id) -> std::string {
    if (!sd::is_mounted()) return {};
    ambient::AmbientItem item{};
    if (ambient::library_copy_by_id(source_id, item) && item.kind == ambient::ItemKind::Wav) {
      return item.full_path;
    }
    return {};
  };

  if (!s_synth.open_preset(*p, resolver)) {
    finish_stop_or_error(AudioState::Error, SourceKind::Synth, 0, i18n::amb_audio_err, nullptr, preset_id);
    return;
  }

  s_source_kind = SourceKind::Synth;
  s_source_gain_q15 = 26214;  // 0.80 clean headroom
  s_play_duration_ms = 0;

  if (!ensure_i2s_tx_rate(synth::kSynthSampleRate)) {
    finish_stop_or_error(AudioState::Error, SourceKind::Synth, 0, i18n::amb_audio_err, nullptr, preset_id);
    return;
  }

  codec_on_es8311_dac(synth::kSynthSampleRate);
  start_fade_in(synth::kSynthSampleRate);
  s_accum_play_ms = 0;
  s_play_start_us = esp_timer_get_time();

  if (s_status_mtx) {
    xSemaphoreTake(s_status_mtx, portMAX_DELAY);
    for (int i = 0; i < synth::kMaxTracks; ++i) {
      s_status.synth_gains[i] = s_synth.track_gain_pct(i);
    }
    xSemaphoreGive(s_status_mtx);
  }

  update_status_locked(AudioState::Playing, SourceKind::Synth, preset_id,
                       synth::kSynthSampleRate, nullptr, nullptr, preset_id);
  ESP_LOGI(TAG, "Synth playing preset=%d (%s)", preset_id, p->name);
}

static void handle_resume() {
  AudioStatus cur = AudioEngine::status();
  if (cur.source_kind == SourceKind::RecordingCapture && cur.state == AudioState::Recording && s_rec_paused) {
    s_rec_paused = false;
    s_play_start_us = esp_timer_get_time();
    update_status_locked(AudioState::Recording, SourceKind::RecordingCapture, 0,
                         kRecSampleRate, nullptr, cur.active_filename);
    return;
  }

  if (cur.state != AudioState::Paused) return;
  if (cur.source_kind == SourceKind::Radio) {
    // Live radio resumes by reconnecting cleanly to current stream
    start_radio_stream_internal(s_radio_active_id, s_radio_last_url, s_radio_last_fallback_url, s_radio_last_name);
    return;
  }
  if (s_zombie_guard.has_live_zombie()) {
    update_status_locked(AudioState::Error, cur.source_kind, 0,
                         cur.sample_rate ? cur.sample_rate : 16000u, i18n::amb_audio_err, cur.active_filename);
    return;
  }
  if (cur.source_kind == SourceKind::Ambient && cur.active_ambient_id <= 0) return;
  if (cur.source_kind == SourceKind::Synth && !s_synth.is_open()) return;
  if (cur.source_kind == SourceKind::RecordingPlayback && !s_wav.is_open()) return;

  const uint32_t rate = (cur.sample_rate > 0) ? cur.sample_rate : 16000u;
  if (!ensure_i2s_tx_rate(rate)) {
    const int aid = (cur.source_kind == SourceKind::Synth) ? cur.active_synth_preset_id : cur.active_ambient_id;
    finish_stop_or_error(AudioState::Error, cur.source_kind, aid, i18n::amb_audio_err, cur.active_filename);
    return;
  }
  codec_on_es8311_dac(rate);
  start_fade_in(rate);
  s_play_start_us = esp_timer_get_time();
  const int aid = (cur.source_kind == SourceKind::Synth) ? cur.active_synth_preset_id : cur.active_ambient_id;
  update_status_locked(AudioState::Playing, cur.source_kind, aid, rate, nullptr, cur.active_filename);
}

// ================= Main Audio Task =================

static void audio_task_fn(void* arg) {
  (void)arg;
  static int16_t mono_buf[kBlockFrames];
  static int16_t stereo_buf[kBlockFrames * 2];
  static uint8_t mp3_feed_tmp[512];

  while (true) {
    s_zombie_guard.reap_finished();
    AudioStatus st = AudioEngine::status();
    const bool streaming_play = (st.state == AudioState::Playing) || s_fading_out;
    const bool streaming_radio_wait = (s_source_kind == SourceKind::Radio) &&
                                      (st.state == AudioState::Connecting || st.state == AudioState::Buffering);
    const bool streaming_rec = (st.state == AudioState::Recording && s_source_kind == SourceKind::RecordingCapture);

    AudioCmd cmd{};
    const TickType_t wait_ticks = (streaming_play || streaming_rec) ? 0
                                  : (streaming_radio_wait ? pdMS_TO_TICKS(15) : pdMS_TO_TICKS(50));
    if (xQueueReceive(s_cmd_q, &cmd, wait_ticks) == pdTRUE) {
      switch (cmd.type) {
        case CmdType::StartAmbient: {
          AudioCmd next_cmd{};
          while (xQueuePeek(s_cmd_q, &next_cmd, 0) == pdTRUE && next_cmd.type == CmdType::StartAmbient) {
            if (xQueueReceive(s_cmd_q, &cmd, 0) != pdTRUE) break;
          }
          handle_start_ambient(cmd.arg_int);
          break;
        }
        case CmdType::StartRecord:
          handle_start_record();
          break;
        case CmdType::StopRecord:
          stop_and_finalize_recording();
          break;
        case CmdType::StartRecordFilePlay:
          handle_start_record_file_play(cmd.arg_str);
          break;
        case CmdType::StartRadio: {
          AudioCmd next_cmd{};
          while (xQueuePeek(s_cmd_q, &next_cmd, 0) == pdTRUE && next_cmd.type == CmdType::StartRadio) {
            if (xQueueReceive(s_cmd_q, &cmd, 0) != pdTRUE) break;
          }
          handle_start_radio(cmd.arg_int);
          break;
        }
        case CmdType::StartRadioUrl:
          handle_start_radio_url();
          break;
        case CmdType::StartSynth: {
          AudioCmd next_cmd{};
          while (xQueuePeek(s_cmd_q, &next_cmd, 0) == pdTRUE && next_cmd.type == CmdType::StartSynth) {
            if (xQueueReceive(s_cmd_q, &cmd, 0) != pdTRUE) break;
          }
          handle_start_synth(cmd.arg_int);
          break;
        }
        case CmdType::SetSynthTrackGain: {
          const int track = cmd.arg_int;
          const uint8_t pct = static_cast<uint8_t>(std::clamp(cmd.arg_int2, 0, 100));
          s_synth.set_track_gain(track, pct);
          if (s_status_mtx && track >= 0 && track < synth::kMaxTracks) {
            xSemaphoreTake(s_status_mtx, portMAX_DELAY);
            s_status.synth_gains[track] = pct;
            xSemaphoreGive(s_status_mtx);
          }
          break;
        }
        case CmdType::TogglePause: {
          AudioStatus now_st = AudioEngine::status();
          if (now_st.state == AudioState::Recording && now_st.source_kind == SourceKind::RecordingCapture) {
            if (!s_rec_paused) {
              if (s_play_start_us > 0) {
                s_accum_play_ms += static_cast<uint64_t>((esp_timer_get_time() - s_play_start_us) / 1000);
                s_play_start_us = 0;
              }
              s_rec_paused = true;
              update_status_locked(AudioState::Recording, SourceKind::RecordingCapture, 0,
                                   kRecSampleRate, nullptr, now_st.active_filename);
            } else {
              handle_resume();
            }
          } else if (now_st.state == AudioState::Playing && !s_fading_out) {
            if (s_play_start_us > 0) {
              s_accum_play_ms += static_cast<uint64_t>((esp_timer_get_time() - s_play_start_us) / 1000);
              s_play_start_us = 0;
            }
            start_fade_out(now_st.sample_rate, AudioState::Paused);
          } else if (now_st.state == AudioState::Paused) {
            handle_resume();
          } else if (now_st.source_kind == SourceKind::Radio &&
                     (now_st.state == AudioState::Connecting || now_st.state == AudioState::Buffering)) {
            const bool clean = stop_radio_pipeline();
            shutdown_output_hardware();
            update_status_locked(clean ? AudioState::Paused : AudioState::Error,
                                 SourceKind::Radio, clean ? s_radio_active_id : 0, 44100,
                                 clean ? nullptr : i18n::connection_failed);
          }
          break;
        }
        case CmdType::Pause: {
          AudioStatus now_st = AudioEngine::status();
          if (now_st.state == AudioState::Recording && now_st.source_kind == SourceKind::RecordingCapture) {
            if (!s_rec_paused) {
              if (s_play_start_us > 0) {
                s_accum_play_ms += static_cast<uint64_t>((esp_timer_get_time() - s_play_start_us) / 1000);
                s_play_start_us = 0;
              }
              s_rec_paused = true;
              update_status_locked(AudioState::Recording, SourceKind::RecordingCapture, 0,
                                   kRecSampleRate, nullptr, now_st.active_filename);
            }
          } else if (now_st.state == AudioState::Playing && !s_fading_out) {
            if (s_play_start_us > 0) {
              s_accum_play_ms += static_cast<uint64_t>((esp_timer_get_time() - s_play_start_us) / 1000);
              s_play_start_us = 0;
            }
            start_fade_out(now_st.sample_rate, AudioState::Paused);
          }
          break;
        }
        case CmdType::Stop: {
          AudioStatus now_st = AudioEngine::status();
          if (now_st.state == AudioState::Recording || s_source_kind == SourceKind::RecordingCapture) {
            stop_and_finalize_recording();
          } else if (now_st.state == AudioState::Playing && !s_fading_out) {
            start_fade_out(now_st.sample_rate, AudioState::Idle);
          } else if (now_st.state != AudioState::Idle) {
            finish_stop_or_error(AudioState::Idle, SourceKind::None, 0, nullptr);
          }
          break;
        }
        case CmdType::SetVolume:
          s_volume_pct = static_cast<uint8_t>(std::clamp(cmd.arg_int, 0, 100));
          break;
        case CmdType::SetSleepFadeQ15:
          s_sleep_fade_q15 = static_cast<uint16_t>(std::clamp(cmd.arg_int, 0, 32768));
          break;
      }
      continue;
    }

    st = AudioEngine::status();

    // --- Branch 1: Active Recording Capture ---
    if (st.state == AudioState::Recording && s_source_kind == SourceKind::RecordingCapture && s_rec_session) {
      if (s_rec_session->io_error.load(std::memory_order_acquire) ||
          s_rec_session->low_space.load(std::memory_order_acquire)) {
        stop_and_finalize_recording();
        continue;
      }
      size_t bytes_read = 0;
      const size_t want_bytes = kBlockFrames * 2 * sizeof(int16_t);
      esp_err_t rerr = i2s_channel_read(s_rx_chan, stereo_buf, want_bytes, &bytes_read, pdMS_TO_TICKS(100));
      if (rerr != ESP_OK || bytes_read == 0) {
        vTaskDelay(pdMS_TO_TICKS(5));
        continue;
      }
      const size_t frames = bytes_read / (2 * sizeof(int16_t));
      if (s_rec_warmup_blocks > 0) {
        --s_rec_warmup_blocks;
        continue;
      }
      if (!s_rec_paused && frames > 0) {
        uint16_t peak = 0;
        for (size_t i = 0; i < frames; ++i) {
          const int16_t s = stereo_buf[i * 2];
          mono_buf[i] = s;
          const int32_t a = (s < 0) ? -static_cast<int32_t>(s) : static_cast<int32_t>(s);
          if (a > peak) peak = static_cast<uint16_t>(std::min<int32_t>(a, 32767));
        }
        s_rec_session->rb.write(mono_buf, frames);
        if (peak > s_wave_block_peak) s_wave_block_peak = peak;
        if (++s_wave_decim >= 4) {
          push_waveform_bar(s_wave_block_peak);
          s_wave_decim = 0;
          s_wave_block_peak = 0;
        }
      }
      xSemaphoreTake(s_status_mtx, portMAX_DELAY);
      s_status.elapsed_ms = (!s_rec_paused && s_play_start_us > 0)
                                ? (s_accum_play_ms + static_cast<uint64_t>((esp_timer_get_time() - s_play_start_us) / 1000))
                                : s_accum_play_ms;
      s_status.rec_bytes_written = s_rec_session->written_bytes.load(std::memory_order_relaxed);
      s_status.rec_overflow_count = s_rec_session->rb.overflow_count();
      s_status.stack_hwm = static_cast<uint32_t>(uxTaskGetStackHighWaterMark(nullptr));
      xSemaphoreGive(s_status_mtx);
      continue;
    }

    // --- Branch 2: Stage 4 Radio Connecting / Buffering / Decoding ---
    if (s_source_kind == SourceKind::Radio && s_radio_session &&
        (st.state == AudioState::Connecting || st.state == AudioState::Buffering ||
         st.state == AudioState::Playing || s_fading_out)) {
      if (s_status_mtx) {
        xSemaphoreTake(s_status_mtx, portMAX_DELAY);
        s_status.radio_buf_pct = s_radio_session->rb.fill_pct();
        xSemaphoreGive(s_status_mtx);
      }

      if (s_radio_session->eof.load(std::memory_order_acquire) &&
          s_radio_session->rb.available() == 0 && s_mp3_dec.buffered_bytes() < 128 &&
          s_radio_pcm_pos >= s_radio_pcm_len) {
        const char* err_key = s_radio_session->err_key.load(std::memory_order_acquire);
        finish_stop_or_error(AudioState::Error, SourceKind::Radio, 0,
                             err_key ? err_key : i18n::connection_failed, nullptr, s_radio_active_id);
        continue;
      }

      if (st.state == AudioState::Connecting) {
        if (s_radio_session->connected.load(std::memory_order_acquire)) {
          s_radio_rebuf_mode = false;
          s_radio_buf_enter_ms = esp_timer_get_time() / 1000;
          update_status_locked(AudioState::Buffering, SourceKind::Radio, 0, 44100, nullptr, nullptr, s_radio_active_id);
        }
        continue;
      }

      if (st.state == AudioState::Buffering && !s_fading_out) {
        const int64_t wait_ms = (s_radio_buf_enter_ms > 0)
                                    ? ((esp_timer_get_time() / 1000) - s_radio_buf_enter_ms)
                                    : 0;
        const bool eof_now = s_radio_session->eof.load(std::memory_order_acquire);
        if (!radio_buffer_ready(s_radio_session->rb.available(),
                                s_radio_session->rb.capacity(),
                                s_radio_rebuf_mode,
                                wait_ms,
                                eof_now)) {
          continue;
        }
      }

      // Fill mono_buf from s_radio_pcm_fifo, decoding MP3 frames as needed
      size_t got = 0;
      while (got < kBlockFrames) {
        if (s_radio_pcm_pos < s_radio_pcm_len) {
          const size_t avail = s_radio_pcm_len - s_radio_pcm_pos;
          const size_t take = std::min(avail, kBlockFrames - got);
          std::memcpy(mono_buf + got, s_radio_pcm_fifo + s_radio_pcm_pos, take * sizeof(int16_t));
          s_radio_pcm_pos += take;
          got += take;
          continue;
        }

        // Pull compressed bytes from ring buffer into MP3 decoder
        while (s_mp3_dec.writable_bytes() >= 512 && s_radio_session->rb.available() > 0) {
          const size_t n = s_radio_session->rb.read(mp3_feed_tmp, std::min<size_t>(sizeof(mp3_feed_tmp), s_mp3_dec.writable_bytes()));
          if (n == 0) break;
          s_mp3_dec.feed(mp3_feed_tmp, n);
        }

        radio::Mp3FrameInfo finfo{};
        const bool at_eof = s_radio_session->eof.load(std::memory_order_acquire) &&
                            (s_radio_session->rb.available() == 0);
        if (s_mp3_dec.decode_next(s_radio_pcm_fifo, radio::Mp3StreamDecoder::kMaxFrameSamples, finfo, at_eof)) {
          s_radio_pcm_pos = 0;
          s_radio_pcm_len = static_cast<size_t>(finfo.samples_mono);

          const uint32_t rate = static_cast<uint32_t>(finfo.sample_rate);
          if (!s_radio_codec_armed || s_cur_sample_rate != rate) {
            if (!ensure_i2s_tx_rate(rate)) {
              finish_stop_or_error(AudioState::Error, SourceKind::Radio, 0,
                                   i18n::amb_audio_err, nullptr, s_radio_active_id);
              got = 0;
              break;
            }
            codec_on_es8311_dac(rate);
            start_fade_in(rate);
            s_radio_codec_armed = true;
            s_play_start_us = esp_timer_get_time();
          }

          if (s_status_mtx) {
            xSemaphoreTake(s_status_mtx, portMAX_DELAY);
            s_status.radio_bitrate_kbps = static_cast<uint16_t>(finfo.bitrate_kbps);
            xSemaphoreGive(s_status_mtx);
          }
          if (st.state != AudioState::Playing && !s_fading_out) {
            if (s_radio_rebuf_mode) {
              start_fade_in(rate);
              s_radio_rebuf_mode = false;
            }
            update_status_locked(AudioState::Playing, SourceKind::Radio, s_radio_active_id,
                                 rate, nullptr, nullptr, s_radio_active_id);
            st.state = AudioState::Playing;
          }
        } else {
          // Need more compressed data from network
          if (s_radio_session->eof.load(std::memory_order_acquire) && s_radio_session->rb.available() == 0) {
            const char* err_key = s_radio_session->err_key.load(std::memory_order_acquire);
            finish_stop_or_error(AudioState::Error, SourceKind::Radio, 0,
                                 err_key ? err_key : i18n::format_unsupported, nullptr, s_radio_active_id);
          } else if (st.state == AudioState::Playing && !s_fading_out) {
            s_radio_rebuf_mode = true;
            s_radio_buf_enter_ms = esp_timer_get_time() / 1000;
            if (s_tx_chan && s_tx_enabled) {
              std::memset(stereo_buf, 0, kBlockFrames * 2 * sizeof(int16_t));
              size_t wr_z = 0;
              i2s_channel_write(s_tx_chan, stereo_buf, kBlockFrames * 2 * sizeof(int16_t),
                                &wr_z, pdMS_TO_TICKS(20));
            }
            xSemaphoreTake(s_status_mtx, portMAX_DELAY);
            ++s_status.underrun_count;
            xSemaphoreGive(s_status_mtx);
            update_status_locked(AudioState::Buffering, SourceKind::Radio, s_radio_active_id,
                                 s_cur_sample_rate ? s_cur_sample_rate : 44100u, nullptr, nullptr, s_radio_active_id);
          }
          vTaskDelay(pdMS_TO_TICKS(15));
          break;
        }
      }

      if (got == 0 || !s_tx_chan) continue;

      const uint16_t vol_q15 = volume_pct_to_q15(s_volume_pct);
      const int64_t static_gain_num = static_cast<int64_t>(vol_q15) *
                                      static_cast<int64_t>(s_source_gain_q15) *
                                      static_cast<int64_t>(s_sleep_fade_q15);
      for (size_t i = 0; i < got; ++i) {
        if (s_fading_out) s_fade_cur_q15 = std::max<int32_t>(0, s_fade_cur_q15 - s_fade_step_q15);
        else if (s_fade_cur_q15 < 32768) s_fade_cur_q15 = std::min<int32_t>(32768, s_fade_cur_q15 + s_fade_step_q15);
        const int64_t combined_q15 = (static_gain_num >> 30);
        int64_t sample = (static_cast<int64_t>(mono_buf[i]) * combined_q15) >> 15;
        sample = (sample * s_fade_cur_q15) >> 15;
        const int16_t s16 = static_cast<int16_t>(std::clamp<int64_t>(sample, -32768, 32767));
        stereo_buf[i * 2] = s16;
        stereo_buf[i * 2 + 1] = s16;
      }

      size_t bytes_written = 0;
      i2s_channel_write(s_tx_chan, stereo_buf, got * 2 * sizeof(int16_t), &bytes_written, pdMS_TO_TICKS(100));

      xSemaphoreTake(s_status_mtx, portMAX_DELAY);
      s_status.elapsed_ms = (s_play_start_us > 0)
                                ? (s_accum_play_ms + static_cast<uint64_t>((esp_timer_get_time() - s_play_start_us) / 1000))
                                : s_accum_play_ms;
      s_status.stack_hwm = static_cast<uint32_t>(uxTaskGetStackHighWaterMark(nullptr));
      xSemaphoreGive(s_status_mtx);

      if (s_fading_out && s_fade_cur_q15 == 0) {
        if (s_fade_target_state == AudioState::Paused) {
          const bool clean = stop_radio_pipeline();
          shutdown_output_hardware();
          s_fading_out = false;
          update_status_locked(clean ? AudioState::Paused : AudioState::Error,
                               SourceKind::Radio, clean ? s_radio_active_id : 0,
                               st.sample_rate, clean ? nullptr : i18n::connection_failed);
        } else {
          finish_stop_or_error(AudioState::Idle, SourceKind::None, 0, nullptr);
        }
      }
      continue;
    }

    // --- Branch 3: Active Local Playback (Ambient / Recording WAV / Stage 5 Synth) ---
    if (st.state != AudioState::Playing && !s_fading_out) {
      continue;
    }

    size_t got = 0;
    bool io_err = false;
    bool reached_natural_eof = false;

    if (s_source_kind == SourceKind::Synth) {
      s_synth.render_block(mono_buf, kBlockFrames);
      got = kBlockFrames;
    } else if (s_active_kind == ambient::ItemKind::Wav) {
      got = s_wav.read_frames(mono_buf, kBlockFrames, io_err);
      if (io_err) {
        close_current_source();
        shutdown_output_hardware();
        const bool card_ok = sd::detect_and_mount();
        const char* err = card_ok ? i18n::file_missing : i18n::card_removed;
        s_fading_out = false;
        s_fade_cur_q15 = 0;
        update_status_locked(AudioState::Error, st.source_kind, 0,
                             st.sample_rate, err, st.active_filename, st.active_ambient_id);
        continue;
      }
      if (got == 0) {
        if (!s_wav.is_looping() && s_wav.reached_eof()) {
          finish_stop_or_error(AudioState::Idle, SourceKind::None, 0, nullptr);
        }
        continue;
      }
      if (!s_wav.is_looping() && s_wav.reached_eof()) {
        reached_natural_eof = true;
      }
    } else {
      s_noise.generate(mono_buf, kBlockFrames);
      got = kBlockFrames;
    }

    const uint16_t vol_q15 = volume_pct_to_q15(s_volume_pct);
    const int64_t static_gain_num = static_cast<int64_t>(vol_q15) *
                                    static_cast<int64_t>(s_source_gain_q15) *
                                    static_cast<int64_t>(s_sleep_fade_q15);

    for (size_t i = 0; i < got; ++i) {
      if (s_fading_out) {
        s_fade_cur_q15 = std::max<int32_t>(0, s_fade_cur_q15 - s_fade_step_q15);
      } else if (s_fade_cur_q15 < 32768) {
        s_fade_cur_q15 = std::min<int32_t>(32768, s_fade_cur_q15 + s_fade_step_q15);
      }
      const int64_t combined_q15 = (static_gain_num >> 30);
      int64_t sample = (static_cast<int64_t>(mono_buf[i]) * combined_q15) >> 15;
      sample = (sample * s_fade_cur_q15) >> 15;
      const int16_t s16 = static_cast<int16_t>(std::clamp<int64_t>(sample, -32768, 32767));
      stereo_buf[i * 2] = s16;
      stereo_buf[i * 2 + 1] = s16;
    }

    size_t bytes_written = 0;
    const size_t bytes_to_write = got * 2 * sizeof(int16_t);
    esp_err_t werr = i2s_channel_write(s_tx_chan, stereo_buf, bytes_to_write, &bytes_written, pdMS_TO_TICKS(100));
    if (werr != ESP_OK || bytes_written < bytes_to_write) {
      xSemaphoreTake(s_status_mtx, portMAX_DELAY);
      ++s_status.underrun_count;
      xSemaphoreGive(s_status_mtx);
    }

    xSemaphoreTake(s_status_mtx, portMAX_DELAY);
    s_status.elapsed_ms = (s_play_start_us > 0)
                              ? (s_accum_play_ms + static_cast<uint64_t>((esp_timer_get_time() - s_play_start_us) / 1000))
                              : s_accum_play_ms;
    s_status.stack_hwm = static_cast<uint32_t>(uxTaskGetStackHighWaterMark(nullptr));
    xSemaphoreGive(s_status_mtx);

    if (reached_natural_eof) {
      finish_stop_or_error(AudioState::Idle, SourceKind::None, 0, nullptr);
      continue;
    }

    if (s_fading_out && s_fade_cur_q15 == 0) {
      if (s_fade_target_state == AudioState::Paused) {
        shutdown_output_hardware();
        s_fading_out = false;
        const int aid = (st.source_kind == SourceKind::Synth) ? st.active_synth_preset_id : st.active_ambient_id;
        update_status_locked(AudioState::Paused, st.source_kind, aid, st.sample_rate, nullptr, st.active_filename);
      } else {
        finish_stop_or_error(AudioState::Idle, SourceKind::None, 0, nullptr);
      }
    }
  }
}

// ================= Public API =================

bool AudioEngine::init(uint8_t initial_volume_pct) {
  s_volume_pct = std::min<uint8_t>(initial_volume_pct, 100);
  s_sleep_fade_q15 = 32768;
  if (!s_status_mtx) s_status_mtx = xSemaphoreCreateMutex();
  if (!s_cmd_q) s_cmd_q = xQueueCreate(16, sizeof(AudioCmd));
  if (!s_status_mtx || !s_cmd_q) return false;
  if (!s_task) {
    if (xTaskCreatePinnedToCore(audio_task_fn, "audio_task", kTaskStackBytes, nullptr, kTaskPrio, &s_task, 1) != pdPASS) {
      s_task = nullptr;
      return false;
    }
  }
  return true;
}

static bool post_cmd(CmdType type, int arg = 0, const char* str = nullptr, int arg2 = 0) {
  if (!s_cmd_q) return false;
  AudioCmd cmd{};
  cmd.type = type;
  cmd.arg_int = arg;
  cmd.arg_int2 = arg2;
  if (str) std::snprintf(cmd.arg_str, sizeof(cmd.arg_str), "%s", str);
  return xQueueSend(s_cmd_q, &cmd, pdMS_TO_TICKS(20)) == pdTRUE;
}

bool AudioEngine::start_ambient(int id) {
  if (id <= 0) return false;
  if (!post_cmd(CmdType::StartAmbient, id)) return false;
  if (s_status_mtx) {
    xSemaphoreTake(s_status_mtx, portMAX_DELAY);
    s_status.requested_ambient_id = id;
    ++s_status.ambient_req_seq;
    s_status.source_kind = SourceKind::Ambient;
    s_status.state = AudioState::Buffering;
    s_status.error_i18n_key = nullptr;
    xSemaphoreGive(s_status_mtx);
  }
  ui::mark_dirty(true);
  return true;
}

bool AudioEngine::start_record() {
  return post_cmd(CmdType::StartRecord, 0);
}

void AudioEngine::stop_record() {
  post_cmd(CmdType::StopRecord, 0);
}

bool AudioEngine::start_record_file_play(const char* filename) {
  if (!is_safe_recording_name(filename)) return false;
  return post_cmd(CmdType::StartRecordFilePlay, 0, filename);
}

void AudioEngine::set_boot_recovered_count(int count) {
  if (!s_status_mtx) {
    s_status.boot_recovered_count = count;
    return;
  }
  xSemaphoreTake(s_status_mtx, portMAX_DELAY);
  s_status.boot_recovered_count = count;
  xSemaphoreGive(s_status_mtx);
}

bool AudioEngine::start_radio(int station_id) {
  if (station_id <= 0) return false;
  if (!post_cmd(CmdType::StartRadio, station_id)) return false;
  if (s_status_mtx) {
    xSemaphoreTake(s_status_mtx, portMAX_DELAY);
    s_status.requested_radio_id = station_id;
    s_status.source_kind = SourceKind::Radio;
    s_status.state = AudioState::Connecting;
    s_status.error_i18n_key = nullptr;
    xSemaphoreGive(s_status_mtx);
  }
  ui::mark_dirty(true);
  return true;
}

bool AudioEngine::start_radio_url(const char* url, const char* label) {
  if (!url || !url[0]) return false;
  if (s_status_mtx) {
    xSemaphoreTake(s_status_mtx, portMAX_DELAY);
    std::snprintf(s_pending_radio_url, sizeof(s_pending_radio_url), "%s", url);
    std::snprintf(s_pending_radio_label, sizeof(s_pending_radio_label), "%s", label ? label : i18n::radio);
    s_status.requested_radio_id = 0;
    s_status.source_kind = SourceKind::Radio;
    s_status.state = AudioState::Connecting;
    s_status.error_i18n_key = nullptr;
    xSemaphoreGive(s_status_mtx);
  }
  if (!post_cmd(CmdType::StartRadioUrl, 0)) return false;
  ui::mark_dirty(true);
  return true;
}

bool AudioEngine::start_synth(int preset_id) {
  if (preset_id <= 0) return false;
  if (!post_cmd(CmdType::StartSynth, preset_id)) return false;
  if (s_status_mtx) {
    xSemaphoreTake(s_status_mtx, portMAX_DELAY);
    s_status.requested_synth_preset_id = preset_id;
    s_status.source_kind = SourceKind::Synth;
    s_status.state = AudioState::Buffering;
    s_status.error_i18n_key = nullptr;
    xSemaphoreGive(s_status_mtx);
  }
  ui::mark_dirty(true);
  return true;
}

void AudioEngine::set_synth_track_gain(int track_idx, uint8_t pct) {
  post_cmd(CmdType::SetSynthTrackGain, track_idx, nullptr, static_cast<int>(pct));
}

void AudioEngine::toggle_pause() { post_cmd(CmdType::TogglePause, 0); }
void AudioEngine::pause() { post_cmd(CmdType::Pause, 0); }
void AudioEngine::stop() { post_cmd(CmdType::Stop, 0); }

bool AudioEngine::stop_and_wait_idle(uint32_t timeout_ms) {
  if (!s_cmd_q || !s_task) return !has_live_zombie();
  if (xTaskGetCurrentTaskHandle() == s_task) return !has_live_zombie();
  AudioStatus st = status();
  if ((st.state == AudioState::Idle || st.state == AudioState::Error) && !has_live_zombie()) {
    return true;
  }
  if (st.state == AudioState::Recording || st.source_kind == SourceKind::RecordingCapture) {
    stop_record();
  } else if (st.state != AudioState::Idle && st.state != AudioState::Error) {
    stop();
  }
  const int64_t deadline_us = esp_timer_get_time() + static_cast<int64_t>(timeout_ms) * 1000LL;
  while (esp_timer_get_time() < deadline_us) {
    st = status();
    if ((st.state == AudioState::Idle || st.state == AudioState::Error) && !has_live_zombie()) {
      return true;
    }
    vTaskDelay(pdMS_TO_TICKS(15));
  }
  return false;
}

void AudioEngine::set_volume(uint8_t pct) { post_cmd(CmdType::SetVolume, static_cast<int>(pct)); }
void AudioEngine::set_sleep_fade_q15(uint16_t q15) { post_cmd(CmdType::SetSleepFadeQ15, static_cast<int>(q15)); }

AudioStatus AudioEngine::status() {
  AudioStatus snap{};
  if (!s_status_mtx) return snap;
  xSemaphoreTake(s_status_mtx, portMAX_DELAY);
  snap = s_status;
  xSemaphoreGive(s_status_mtx);
  return snap;
}

bool AudioEngine::is_playing_or_paused() {
  const AudioStatus st = status();
  return st.state == AudioState::Playing || st.state == AudioState::Paused ||
         st.state == AudioState::Buffering || st.state == AudioState::Connecting;
}

bool AudioEngine::is_recording() {
  const AudioStatus st = status();
  return st.state == AudioState::Recording || st.state == AudioState::Saving;
}

bool AudioEngine::has_live_rec_zombie() {
  return s_zombie_guard.is_rec_zombie_live_atomic();
}

bool AudioEngine::has_live_zombie() {
  return s_zombie_guard.is_any_zombie_live_atomic();
}

void AudioEngine::get_waveform(uint8_t* out_bars, size_t count) {
  if (!out_bars || count == 0) return;
  const size_t n = std::min(count, kWaveformBars);
  if (!s_status_mtx) {
    std::memset(out_bars, 0, count);
    return;
  }
  xSemaphoreTake(s_status_mtx, portMAX_DELAY);
  std::memcpy(out_bars, s_wave_bars + (kWaveformBars - n), n);
  xSemaphoreGive(s_status_mtx);
  if (count > n) std::memset(out_bars + n, 0, count - n);
}

}  // namespace audio
