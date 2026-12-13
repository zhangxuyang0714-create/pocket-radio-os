#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>

#include "audio/wav_recorder.h"
#include "radio/icy_mp3_decoder.h"

namespace audio {

// ============================================================================
// P1-01: Bounded Network Radio Reconnect Policy
// Prevents infinite reconnect loops on flaky servers that accept a TCP/HTTP
// connection and disconnect shortly after.
// ============================================================================
struct ReconnectDecision {
  bool should_retry = false;
  uint32_t backoff_ms = 0;
  bool use_fallback = false;
  uint8_t consecutive_failures = 0;
  uint8_t total_reconnects = 0;
};

class RadioReconnectPolicy {
 public:
  static constexpr uint64_t kDefaultStableWindowMs = 30000ULL;   // 30 s continuous playback
  static constexpr size_t kDefaultStableMinBytes = 32768u;       // >= 32 KiB audio received
  static constexpr uint8_t kDefaultMaxConsecutiveFailures = 3u;
  static constexpr uint8_t kDefaultMaxSessionReconnects = 8u;

  explicit RadioReconnectPolicy(uint64_t stable_window_ms = kDefaultStableWindowMs,
                                size_t stable_min_bytes = kDefaultStableMinBytes,
                                uint8_t max_consecutive_failures = kDefaultMaxConsecutiveFailures,
                                uint8_t max_session_reconnects = kDefaultMaxSessionReconnects)
      : stable_window_ms_(stable_window_ms),
        stable_min_bytes_(stable_min_bytes),
        max_consecutive_failures_(max_consecutive_failures),
        max_session_reconnects_(max_session_reconnects) {}

  void reset() {
    connected_ = false;
    connected_at_ms_ = 0;
    bytes_in_conn_ = 0;
    consecutive_failures_ = 0;
    total_reconnects_ = 0;
  }

  // Called when HTTP 2xx + valid Content-Type is established.
  // Deliberately does NOT reset consecutive_failures_ until the stream proves
  // stable over stable_window_ms_ and stable_min_bytes_.
  void on_connect_ok(uint64_t now_ms) {
    connected_ = true;
    connected_at_ms_ = now_ms;
    bytes_in_conn_ = 0;
  }

  // Called as decoded/stripped audio bytes arrive.
  void on_audio_bytes(size_t audio_bytes, uint64_t now_ms) {
    if (!connected_) return;
    bytes_in_conn_ += audio_bytes;
    if (consecutive_failures_ > 0 &&
        now_ms >= connected_at_ms_ &&
        (now_ms - connected_at_ms_) >= stable_window_ms_ &&
        bytes_in_conn_ >= stable_min_bytes_) {
      consecutive_failures_ = 0;
    }
  }

  // Called when connect fails or an established stream drops.
  ReconnectDecision on_disconnect_or_error(bool retryable, uint64_t now_ms) {
    // Check if the connection had already lasted long enough before dropping
    if (connected_ && consecutive_failures_ > 0 &&
        now_ms >= connected_at_ms_ &&
        (now_ms - connected_at_ms_) >= stable_window_ms_ &&
        bytes_in_conn_ >= stable_min_bytes_) {
      consecutive_failures_ = 0;
    }
    connected_ = false;
    connected_at_ms_ = 0;
    bytes_in_conn_ = 0;

    ReconnectDecision d{};
    if (!retryable) {
      d.should_retry = false;
      d.consecutive_failures = consecutive_failures_;
      d.total_reconnects = total_reconnects_;
      return d;
    }

    if (consecutive_failures_ < 255) ++consecutive_failures_;
    if (total_reconnects_ < 255) ++total_reconnects_;
    d.consecutive_failures = consecutive_failures_;
    d.total_reconnects = total_reconnects_;

    if (consecutive_failures_ > max_consecutive_failures_ ||
        total_reconnects_ > max_session_reconnects_) {
      d.should_retry = false;
      return d;
    }

    d.should_retry = true;
    d.backoff_ms = (consecutive_failures_ == 1) ? 500u
                   : ((consecutive_failures_ == 2) ? 1500u : 3000u);
    d.use_fallback = (consecutive_failures_ == 2);
    return d;
  }

  uint8_t consecutive_failures() const { return consecutive_failures_; }
  uint8_t total_reconnects() const { return total_reconnects_; }

 private:
  uint64_t stable_window_ms_ = kDefaultStableWindowMs;
  size_t stable_min_bytes_ = kDefaultStableMinBytes;
  uint8_t max_consecutive_failures_ = kDefaultMaxConsecutiveFailures;
  uint8_t max_session_reconnects_ = kDefaultMaxSessionReconnects;

  bool connected_ = false;
  uint64_t connected_at_ms_ = 0;
  size_t bytes_in_conn_ = 0;
  uint8_t consecutive_failures_ = 0;
  uint8_t total_reconnects_ = 0;
};

// ============================================================================
// P0-01: Independent Per-Session Network Radio Lifecycle Object
// Held by std::shared_ptr by BOTH AudioEngine and radio_net_task.
// Even if stop_radio_pipeline() times out waiting for a blocked HTTP syscall,
// this object (and its ring buffer, URLs, and stop flag) stays alive until the
// worker task exits and releases its own reference — zero UAF, zero cross-session
// flag interference.
// ============================================================================
struct RadioSession {
  uint32_t generation = 0;
  int station_id = 0;
  char url[192]{};
  char fallback_url[192]{};
  char station_name[48]{};

  std::atomic<bool> stop_requested{false};
  std::atomic<bool> exited{false};
  std::atomic<bool> connected{false};
  std::atomic<bool> eof{false};
  std::atomic<const char*> err_key{nullptr};
  std::atomic<uint8_t> reconnect_count{0};

  radio::ByteRingBuffer rb;

  // Optional platform-specific completion signal (FreeRTOS binary semaphore on ESP32)
  void* done_signal = nullptr;
  void (*signal_done_fn)(void*) = nullptr;
  void (*destroy_signal_fn)(void*) = nullptr;

  ~RadioSession() {
    rb.release();
    if (done_signal && destroy_signal_fn) {
      destroy_signal_fn(done_signal);
      done_signal = nullptr;
    }
  }

  void notify_exited() {
    exited.store(true, std::memory_order_release);
    if (done_signal && signal_done_fn) {
      signal_done_fn(done_signal);
    }
  }
};

// ============================================================================
// P0-02: Independent Per-Session Recorder Writer Lifecycle Object
// Held by std::shared_ptr by BOTH AudioEngine and rec_writer_task.
// If stop_and_finalize_recording() times out while SD write/fsync is blocked,
// AudioEngine sets abandoned_on_timeout=true and NEVER touches rb or writer.
// When rec_writer_task unblocks, it calls writer.close_preserve_tmp() so the
// .tmp recording remains intact on disk for boot recovery.
// ============================================================================
struct RecorderSession {
  uint32_t generation = 0;
  uint32_t rec_index = 0;

  std::atomic<bool> stop_requested{false};
  std::atomic<bool> abandoned_on_timeout{false};
  std::atomic<bool> exited{false};
  std::atomic<bool> io_error{false};
  std::atomic<bool> low_space{false};
  std::atomic<uint32_t> written_bytes{0};

  PcmRingBuffer rb;
  WavRecorderWriter writer;

  void* done_signal = nullptr;
  void (*signal_done_fn)(void*) = nullptr;
  void (*destroy_signal_fn)(void*) = nullptr;

  ~RecorderSession() {
    // Safety net: if writer is somehow still open on destruction, preserve .tmp
    // rather than unlinking potentially recoverable audio.
    if (writer.is_open()) {
      writer.close_preserve_tmp();
    }
    rb.release();
    if (done_signal && destroy_signal_fn) {
      destroy_signal_fn(done_signal);
      done_signal = nullptr;
    }
  }

  void notify_exited() {
    exited.store(true, std::memory_order_release);
    if (done_signal && signal_done_fn) {
      signal_done_fn(done_signal);
    }
  }
};

// ============================================================================
// Shared Zombie Guard (used by both AudioEngine and host ASan/TSan tests)
// Ensures NO new audio session may start while a previous worker task has not
// confirmed exit, and automatically reaps zombie references once exited==true.
// ============================================================================
class SessionZombieGuard {
 public:
  void reap_finished() {
    if (zombie_radio_ && zombie_radio_->exited.load(std::memory_order_acquire)) {
      zombie_radio_.reset();
      radio_zombie_live_.store(false, std::memory_order_release);
    }
    if (zombie_rec_ && zombie_rec_->exited.load(std::memory_order_acquire)) {
      zombie_rec_.reset();
      rec_zombie_live_.store(false, std::memory_order_release);
    }
  }

  bool has_live_zombie() {
    reap_finished();
    return (zombie_radio_ != nullptr) || (zombie_rec_ != nullptr);
  }

  bool has_live_radio_zombie() {
    reap_finished();
    return zombie_radio_ != nullptr;
  }

  bool has_live_rec_zombie() {
    reap_finished();
    return zombie_rec_ != nullptr;
  }

  // Thread-safe lock-free snapshots for external tasks (SD unmount, reboot, serial CLI)
  bool is_rec_zombie_live_atomic() const {
    return rec_zombie_live_.load(std::memory_order_acquire);
  }

  bool is_any_zombie_live_atomic() const {
    return rec_zombie_live_.load(std::memory_order_acquire) ||
           radio_zombie_live_.load(std::memory_order_acquire);
  }

  void park_zombie_radio(std::shared_ptr<RadioSession> s) {
    if (s && !s->exited.load(std::memory_order_acquire)) {
      zombie_radio_ = std::move(s);
      radio_zombie_live_.store(true, std::memory_order_release);
    }
  }

  void park_zombie_rec(std::shared_ptr<RecorderSession> s) {
    if (s && !s->exited.load(std::memory_order_acquire)) {
      zombie_rec_ = std::move(s);
      rec_zombie_live_.store(true, std::memory_order_release);
    }
  }

  uint32_t next_radio_gen() { return ++radio_gen_; }
  uint32_t next_rec_gen() { return ++rec_gen_; }

 private:
  std::shared_ptr<RadioSession> zombie_radio_;
  std::shared_ptr<RecorderSession> zombie_rec_;
  std::atomic<bool> radio_zombie_live_{false};
  std::atomic<bool> rec_zombie_live_{false};
  uint32_t radio_gen_ = 0;
  uint32_t rec_gen_ = 0;
};

// Pure hysteresis check deciding when Buffering can enter Playing.
// Initial start prebuffers aggressively enough to absorb initial network jitter
// while falling back to a smaller soft-start floor for low-bitrate streams.
// Rebuffering after an underrun demands deeper refill so playback does not ping-pong.
inline bool radio_buffer_ready(size_t avail_bytes,
                               size_t capacity_bytes,
                               bool rebuffering,
                               int64_t wait_ms,
                               bool eof) {
  if (eof) return true;
  const bool xl_ring = (capacity_bytes >= 40960u);     // 48 KiB HTTP (usable 49151)
  const bool large_ring = (capacity_bytes >= 28672u);  // >= 32 KiB HTTPS/HTTP (usable 32767)
  if (!rebuffering) {
    const size_t target = xl_ring ? 20480u : (large_ring ? 16384u : 10240u);
    const size_t soft_min = large_ring ? 10240u : 6144u;
    const int64_t soft_wait_ms = large_ring ? 2200 : 2000;
    return (avail_bytes >= target) || (avail_bytes >= soft_min && wait_ms >= soft_wait_ms);
  }
  const size_t target = xl_ring ? 28672u : (large_ring ? 22528u : 12288u);
  const size_t soft_min = large_ring ? 12288u : 8192u;
  const int64_t soft_wait_ms = 2500;
  return (avail_bytes >= target) || (avail_bytes >= soft_min && wait_ms >= soft_wait_ms);
}

}  // namespace audio
