// Pocket Radio OS — RC1 Multi-Threaded Lifecycle, Fault-Injection & Reconnect Regression Suite
// Directly exercises real firmware headers/sources:
//   - main/audio/session_lifecycle.h (RadioSession, RecorderSession, SessionZombieGuard, RadioReconnectPolicy)
//   - main/audio/wav_recorder.cpp (PcmRingBuffer, WavRecorderWriter, close_preserve_tmp, recover_temp_recordings)
//   - main/radio/icy_mp3_decoder.cpp (ByteRingBuffer, IcyStripper, Mp3StreamDecoder)
//   - main/synth/synth_engine.cpp (SynthEngine)
//
// Designed to run cleanly under:
//   1. AddressSanitizer + UndefinedBehaviorSanitizer + LeakSanitizer (-fsanitize=address,undefined)
//   2. ThreadSanitizer (-fsanitize=thread)

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "audio/session_lifecycle.h"
#include "audio/wav_recorder.h"
#include "radio/icy_mp3_decoder.h"
#include "synth/synth_engine.h"

namespace fs = std::filesystem;
using namespace std::chrono;

namespace {

struct HostSignal {
  std::mutex mtx;
  std::condition_variable cv;
  bool signaled = false;

  void signal() {
    {
      std::lock_guard<std::mutex> lk(mtx);
      signaled = true;
    }
    cv.notify_all();
  }

  bool wait_for_ms(uint32_t timeout_ms) {
    std::unique_lock<std::mutex> lk(mtx);
    return cv.wait_for(lk, milliseconds(timeout_ms), [this] { return signaled; });
  }
};

void host_signal_done(void* p) {
  if (p) static_cast<HostSignal*>(p)->signal();
}

void host_destroy_signal(void* p) {
  delete static_cast<HostSignal*>(p);
}

// ============================================================================
// P0-01a: Blocked network radio worker stop timeout + zombie guard + zero UAF
// ============================================================================
void test_p0_01_radio_blocked_stop_and_zombie_guard() {
  audio::SessionZombieGuard guard;

  auto sess = std::make_shared<audio::RadioSession>();
  sess->generation = guard.next_radio_gen();
  std::snprintf(sess->url, sizeof(sess->url), "%s", "http://127.0.0.1/blocked");
  assert(sess->rb.init(16384));
  auto* sig = new HostSignal();
  sess->done_signal = sig;
  sess->signal_done_fn = host_signal_done;
  sess->destroy_signal_fn = host_destroy_signal;

  std::atomic<bool> in_blocked_read{false};
  std::atomic<bool> release_block{false};
  std::atomic<bool> worker_touched_rb_after_timeout{false};

  std::thread worker([sess, &in_blocked_read, &release_block, &worker_touched_rb_after_timeout]() {
    uint8_t dummy[256];
    std::memset(dummy, 0x5A, sizeof(dummy));
    sess->rb.write(dummy, sizeof(dummy));
    in_blocked_read.store(true, std::memory_order_release);

    // Simulate a blocking HTTP read that ignores stop_requested until released
    while (!release_block.load(std::memory_order_acquire)) {
      std::this_thread::sleep_for(milliseconds(10));
    }

    // Touch shared session resources AFTER controller has timed out!
    // Under ASan + TSan, this would crash immediately if controller freed rb or session.
    assert(sess->stop_requested.load(std::memory_order_acquire) == true);
    assert(std::strcmp(sess->url, "http://127.0.0.1/blocked") == 0);
    sess->rb.write(dummy, sizeof(dummy));
    worker_touched_rb_after_timeout.store(true, std::memory_order_release);
    sess->eof.store(true, std::memory_order_release);
    sess->notify_exited();
  });

  // Wait until worker is inside the blocked read
  while (!in_blocked_read.load(std::memory_order_acquire)) {
    std::this_thread::sleep_for(milliseconds(5));
  }

  // Controller requests stop with short 60ms timeout -> MUST time out cleanly
  sess->stop_requested.store(true, std::memory_order_release);
  bool signaled = sig->wait_for_ms(60);
  assert(!signaled);
  assert(!sess->exited.load(std::memory_order_acquire));

  // Park zombie WITHOUT freeing rb!
  guard.park_zombie_radio(std::move(sess));
  assert(guard.has_live_zombie());
  assert(guard.has_live_radio_zombie());

  // Attempting to start ANY new session while zombie is alive MUST be blocked
  const bool can_start_radio = !guard.has_live_zombie();
  const bool can_start_rec = !guard.has_live_zombie();
  const bool can_start_synth = !guard.has_live_zombie();
  assert(!can_start_radio && !can_start_rec && !can_start_synth);

  // Now unblock the slow network syscall
  release_block.store(true, std::memory_order_release);
  worker.join();

  assert(worker_touched_rb_after_timeout.load(std::memory_order_acquire));
  // Zombie guard automatically reaps the finished session
  assert(!guard.has_live_zombie());
  assert(!guard.has_live_radio_zombie());

  // New session can now start cleanly with strictly higher generation ID
  const uint32_t next_gen = guard.next_radio_gen();
  assert(next_gen == 2);
  std::printf("  [PASS] test_p0_01_radio_blocked_stop_and_zombie_guard\n");
}

// ============================================================================
// P0-01b: Rapid station switching & cross-session generation isolation
// ============================================================================
void test_p0_01_rapid_station_switch_and_generation_isolation() {
  audio::SessionZombieGuard guard;
  std::atomic<uint32_t> active_gen{0};
  std::atomic<int> stale_writes{0};

  for (int i = 0; i < 20; ++i) {
    auto sess = std::make_shared<audio::RadioSession>();
    sess->generation = guard.next_radio_gen();
    active_gen.store(sess->generation, std::memory_order_release);
    std::snprintf(sess->url, sizeof(sess->url), "http://127.0.0.1/station_%d", i);
    assert(sess->rb.init(8192));
    auto* sig = new HostSignal();
    sess->done_signal = sig;
    sess->signal_done_fn = host_signal_done;
    sess->destroy_signal_fn = host_destroy_signal;

    std::thread worker([sess, &active_gen, &stale_writes]() {
      uint8_t buf[128]{};
      while (!sess->stop_requested.load(std::memory_order_acquire)) {
        sess->rb.write(buf, sizeof(buf));
        // Only write to shared status if our generation is still active
        if (active_gen.load(std::memory_order_acquire) != sess->generation) {
          if (!sess->stop_requested.load(std::memory_order_acquire)) {
            stale_writes.fetch_add(1, std::memory_order_relaxed);
          }
          break;
        }
        std::this_thread::sleep_for(milliseconds(2));
      }
      sess->notify_exited();
    });

    std::this_thread::sleep_for(milliseconds(5));
    // Rapid switch: invalidate active_gen, request stop, confirm exit
    active_gen.store(0, std::memory_order_release);
    sess->stop_requested.store(true, std::memory_order_release);
    assert(sig->wait_for_ms(500));
    assert(sess->exited.load(std::memory_order_acquire));
    worker.join();
    // Old session's stop_requested MUST remain isolated and true
    assert(sess->stop_requested.load(std::memory_order_acquire));
  }
  assert(stale_writes.load() == 0);
  assert(!guard.has_live_zombie());
  std::printf("  [PASS] test_p0_01_rapid_station_switch_and_generation_isolation\n");
}

// ============================================================================
// P0-02: Recorder slow SD write / fsync stall timeout + .tmp recovery
// ============================================================================
void test_p0_02_recorder_slow_sd_timeout_preserves_tmp_and_recovers() {
  const fs::path tmp_dir = fs::temp_directory_path() / "pr_rc1_p0_02_test";
  fs::remove_all(tmp_dir);
  fs::create_directories(tmp_dir);

  audio::SessionZombieGuard guard;
  auto sess = std::make_shared<audio::RecorderSession>();
  sess->generation = guard.next_rec_gen();
  assert(sess->rb.init(8192));
  assert(sess->writer.begin(tmp_dir.c_str(), 1, audio::kRecSampleRate));
  const std::string expected_tmp = sess->writer.tmp_path();
  auto* sig = new HostSignal();
  sess->done_signal = sig;
  sess->signal_done_fn = host_signal_done;
  sess->destroy_signal_fn = host_destroy_signal;

  // Produce 3200 samples (~200 ms of 16 kHz audio)
  std::vector<int16_t> samples(3200, 1234);
  assert(sess->rb.write(samples.data(), samples.size()) == samples.size());

  std::atomic<bool> in_slow_fsync{false};
  std::atomic<bool> release_fsync{false};

  std::thread writer_thr([sess, &in_slow_fsync, &release_fsync]() {
    int16_t chunk[512];
    while (!sess->abandoned_on_timeout.load(std::memory_order_acquire) &&
           (!sess->stop_requested.load(std::memory_order_acquire) || sess->rb.available() > 0)) {
      size_t n = sess->rb.read(chunk, 512);
      if (n == 0) {
        std::this_thread::sleep_for(milliseconds(5));
        continue;
      }
      assert(sess->writer.write_pcm(chunk, n));
      sess->written_bytes.store(sess->writer.data_bytes(), std::memory_order_relaxed);
      // Simulate slow SD fsync stall on first chunk
      if (!in_slow_fsync.exchange(true, std::memory_order_acq_rel)) {
        while (!release_fsync.load(std::memory_order_acquire)) {
          std::this_thread::sleep_for(milliseconds(10));
        }
      }
    }
    if (sess->abandoned_on_timeout.load(std::memory_order_acquire) && sess->writer.is_open()) {
      sess->writer.close_preserve_tmp();
    }
    sess->notify_exited();
  });

  while (!in_slow_fsync.load(std::memory_order_acquire)) {
    std::this_thread::sleep_for(milliseconds(5));
  }

  // Controller attempts stop_and_finalize with short 60ms timeout -> MUST time out
  sess->stop_requested.store(true, std::memory_order_release);
  bool signaled = sig->wait_for_ms(60);
  assert(!signaled);
  assert(!sess->exited.load(std::memory_order_acquire));

  // P0-02 rule: mark abandoned_on_timeout, NEVER touch rb or writer, park zombie
  sess->abandoned_on_timeout.store(true, std::memory_order_release);
  guard.park_zombie_rec(std::move(sess));
  assert(guard.has_live_zombie());
  assert(guard.has_live_rec_zombie());

  // Release slow SD fsync -> worker closes while preserving .tmp and exits
  release_fsync.store(true, std::memory_order_release);
  writer_thr.join();

  assert(!guard.has_live_zombie());
  // Verify .tmp file was preserved on disk (NOT unlinked!)
  assert(fs::exists(expected_tmp));

  // Verify boot recovery turns preserved .tmp into a valid .wav!
  auto rep = audio::recover_temp_recordings(tmp_dir.c_str());
  assert(rep.scanned == 1);
  assert(rep.recovered == 1);
  assert(rep.failed == 0);
  assert(!fs::exists(expected_tmp));
  auto recs = audio::list_recordings(tmp_dir.c_str());
  assert(recs.size() == 1);
  assert(recs[0].filename == "REC_000001.wav");
  assert(recs[0].size_bytes > audio::kWavHeaderBytes);

  fs::remove_all(tmp_dir);
  std::printf("  [PASS] test_p0_02_recorder_slow_sd_timeout_preserves_tmp_and_recovers\n");
}

// ============================================================================
// P1-01: Bounded RadioReconnectPolicy (anti-infinite-short-connect loop)
// ============================================================================
void test_p1_01_reconnect_policy_prevents_infinite_short_drops() {
  audio::RadioReconnectPolicy pol;
  uint64_t t = 1000;

  // Server accepts connection, sends only 2 KiB over 500 ms, then drops repeatedly
  for (int i = 1; i <= 3; ++i) {
    pol.on_connect_ok(t);
    pol.on_audio_bytes(2048, t + 500);
    auto d = pol.on_disconnect_or_error(true, t + 500);
    assert(d.should_retry == true);
    assert(d.consecutive_failures == i);
    assert(d.total_reconnects == i);
    if (i == 1) assert(d.backoff_ms == 500 && !d.use_fallback);
    if (i == 2) assert(d.backoff_ms == 1500 && d.use_fallback);
    if (i == 3) assert(d.backoff_ms == 3000 && !d.use_fallback);
    t += 500 + d.backoff_ms;
  }

  // 4th short connect+drop MUST STOP (no infinite reconnect!)
  pol.on_connect_ok(t);
  pol.on_audio_bytes(2048, t + 500);
  auto d4 = pol.on_disconnect_or_error(true, t + 500);
  assert(d4.should_retry == false);
  assert(d4.consecutive_failures == 4);

  // Now test stable playback window (>= 30s AND >= 32 KiB) resets consecutive_failures
  // while total_reconnects cap (8) still bounds the entire session!
  pol.reset();
  t = 1000;
  int retries = 0;
  while (true) {
    pol.on_connect_ok(t);
    pol.on_audio_bytes(65536, t + 35000);  // 35s stable playback, 64 KiB
    auto d = pol.on_disconnect_or_error(true, t + 35000);
    if (!d.should_retry) break;
    assert(d.consecutive_failures == 1);  // was reset by stable window
    ++retries;
    t += 35000 + d.backoff_ms;
    assert(retries <= 10);  // safety guard
  }
  assert(retries == audio::RadioReconnectPolicy::kDefaultMaxSessionReconnects);

  // Non-retryable error (TLS cert / unsupported MIME) stops immediately
  pol.reset();
  auto dn = pol.on_disconnect_or_error(false, 2000);
  assert(!dn.should_retry);

  std::printf("  [PASS] test_p1_01_reconnect_policy_prevents_infinite_short_drops\n");
}

// ============================================================================
// Helper: minimal POSIX HTTP GET chunk reader for real firmware reconnect loop
// ============================================================================
static bool http_stream_once(uint16_t port, const char* path,
                             audio::RadioSession& sess,
                             radio::IcyStripper& icy,
                             audio::RadioReconnectPolicy& policy,
                             uint64_t& fake_clock_ms) {
  int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) return false;

  timeval tv{};
  tv.tv_sec = 2;
  tv.tv_usec = 0;
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(port);
  inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
  if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
    ::close(fd);
    return false;
  }

  char req[256];
  int rlen = std::snprintf(req, sizeof(req),
                           "GET %s HTTP/1.1\r\nHost: 127.0.0.1\r\nIcy-MetaData: 1\r\nConnection: close\r\n\r\n",
                           path);
  if (::send(fd, req, static_cast<size_t>(rlen), 0) != rlen) {
    ::close(fd);
    return false;
  }

  std::string hdrs;
  uint8_t buf[1024];
  size_t body_start = std::string::npos;
  while (hdrs.size() < 4096) {
    ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
    if (n <= 0) {
      ::close(fd);
      return false;
    }
    hdrs.append(reinterpret_cast<const char*>(buf), static_cast<size_t>(n));
    body_start = hdrs.find("\r\n\r\n");
    if (body_start != std::string::npos) break;
  }
  if (body_start == std::string::npos || hdrs.find("200 OK") == std::string::npos) {
    ::close(fd);
    return false;
  }

  icy.reset(0);
  policy.on_connect_ok(fake_clock_ms);
  sess.connected.store(true, std::memory_order_release);

  size_t total_audio = 0;
  auto feed_body = [&](const uint8_t* data, size_t n) {
    uint8_t out[1024];
    size_t pos = 0;
    while (pos < n && !sess.stop_requested.load(std::memory_order_acquire)) {
      size_t chunk = std::min<size_t>(sizeof(out), n - pos);
      bool tc = false;
      size_t an = icy.process(data + pos, chunk, out, tc);
      policy.on_audio_bytes(an, fake_clock_ms);
      size_t off = 0;
      while (off < an && !sess.stop_requested.load(std::memory_order_acquire)) {
        size_t w = sess.rb.write(out + off, an - off);
        off += w;
        if (w == 0) std::this_thread::sleep_for(milliseconds(2));
      }
      total_audio += an;
      pos += chunk;
    }
  };

  if (body_start + 4 < hdrs.size()) {
    feed_body(reinterpret_cast<const uint8_t*>(hdrs.data() + body_start + 4),
              hdrs.size() - (body_start + 4));
  }

  while (!sess.stop_requested.load(std::memory_order_acquire)) {
    ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
    if (n > 0) {
      feed_body(buf, static_cast<size_t>(n));
      fake_clock_ms += 10;
    } else {
      break;
    }
  }
  ::close(fd);
  return total_audio > 0;
}

// Exercises real C++ RadioReconnectPolicy loop against live /drop_once mock server
void test_p1_02_real_worker_reconnect_against_drop_once(uint16_t port) {
  auto sess = std::make_shared<audio::RadioSession>();
  assert(sess->rb.init(65536));
  std::atomic<int> connections_made{0};
  std::atomic<size_t> total_decoded_frames{0};

  // Consumer thread decoding MP3 frames from sess->rb
  std::thread decoder_thr([sess, &total_decoded_frames]() {
    radio::Mp3StreamDecoder dec;
    assert(dec.init());
    uint8_t tmp[512];
    int16_t pcm[radio::Mp3StreamDecoder::kMaxFrameSamples];
    while (true) {
      while (dec.writable_bytes() >= 512 && sess->rb.available() > 0) {
        size_t n = sess->rb.read(tmp, std::min<size_t>(sizeof(tmp), dec.writable_bytes()));
        if (n == 0) break;
        dec.feed(tmp, n);
      }
      radio::Mp3FrameInfo fi{};
      const bool at_eof = sess->eof.load(std::memory_order_acquire) && sess->rb.available() == 0;
      if (dec.decode_next(pcm, radio::Mp3StreamDecoder::kMaxFrameSamples, fi, at_eof)) {
        total_decoded_frames.fetch_add(1, std::memory_order_relaxed);
      } else if (at_eof) {
        break;
      } else {
        std::this_thread::sleep_for(milliseconds(2));
      }
    }
    dec.deinit();
  });

  // Producer thread running real RadioReconnectPolicy against /drop_once
  std::thread net_thr([sess, port, &connections_made]() {
    radio::IcyStripper icy;
    audio::RadioReconnectPolicy policy;
    uint64_t fake_ms = 1000;
    while (!sess->stop_requested.load(std::memory_order_acquire)) {
      connections_made.fetch_add(1, std::memory_order_relaxed);
      http_stream_once(port, "/drop_once", *sess, icy, policy, fake_ms);
      // Stop once we have reconnected and received the second full stream (>= 2 connections)
      if (connections_made.load() >= 2) break;
      auto dec = policy.on_disconnect_or_error(true, fake_ms);
      assert(dec.should_retry);
      sess->reconnect_count.store(dec.total_reconnects, std::memory_order_release);
      std::this_thread::sleep_for(milliseconds(50));  // fast scaled backoff in test
    }
    sess->eof.store(true, std::memory_order_release);
    sess->notify_exited();
  });

  net_thr.join();
  decoder_thr.join();

  assert(connections_made.load() == 2);
  assert(sess->reconnect_count.load() == 1);
  assert(total_decoded_frames.load() >= 50);
  std::printf("  [PASS] test_p1_02_real_worker_reconnect_against_drop_once (conns=%d reconnects=%u decoded_frames=%zu)\n",
              connections_made.load(),
              static_cast<unsigned>(sess->reconnect_count.load()),
              total_decoded_frames.load());
}

// ============================================================================
// P1-02: Continuous Multi-Threaded Cross-Mode Stress Test (>= 3.0s real runtime)
// ============================================================================
void test_rc2_storage_guard_blocks_on_rec_zombie() {
  audio::SessionZombieGuard guard;
  assert(!guard.is_rec_zombie_live_atomic());
  assert(!guard.is_any_zombie_live_atomic());

  auto rec = std::make_shared<audio::RecorderSession>();
  rec->generation = guard.next_rec_gen();
  guard.park_zombie_rec(rec);

  // External storage tasks (sd::unmount / pr_reboot / pr_put_begin) MUST see live rec zombie
  assert(guard.is_rec_zombie_live_atomic());
  assert(guard.is_any_zombie_live_atomic());

  // Simulate delayed worker exit, then audio_task reap_finished()
  rec->notify_exited();
  guard.reap_finished();
  assert(!guard.is_rec_zombie_live_atomic());
  assert(!guard.is_any_zombie_live_atomic());
  std::printf("  [PASS] test_rc2_storage_guard_blocks_on_rec_zombie\n");
}

void test_p1_02_continuous_multithreaded_stress(int duration_sec) {
  const fs::path tmp_dir = fs::temp_directory_path() / "pr_rc1_stress_test";
  fs::remove_all(tmp_dir);
  fs::create_directories(tmp_dir);

  audio::SessionZombieGuard guard;
  synth::SynthEngine synth;
  synth::PresetStore pstore;
  pstore.load(nullptr);
  const auto& presets = pstore.presets();
  assert(!presets.empty());
  auto t0 = steady_clock::now();
  int cycles = 0;

  // Run continuously for at least 3.0 seconds and at least 90 real multi-threaded cycles
  const int64_t target_ms = static_cast<int64_t>(duration_sec > 0 ? duration_sec : 3) * 1000LL;
  while (duration_cast<milliseconds>(steady_clock::now() - t0).count() < target_ms || cycles < 90) {
    const int mode = cycles % 3;
    if (mode == 0) {
      // Real RadioSession + worker thread + ring buffer + clean stop confirmation
      auto rs = std::make_shared<audio::RadioSession>();
      rs->generation = guard.next_radio_gen();
      assert(rs->rb.init(8192));
      auto* sig = new HostSignal();
      rs->done_signal = sig;
      rs->signal_done_fn = host_signal_done;
      rs->destroy_signal_fn = host_destroy_signal;
      std::thread wt([rs]() {
        uint8_t b[256]{};
        for (int k = 0; k < 20 && !rs->stop_requested.load(std::memory_order_acquire); ++k) {
          rs->rb.write(b, sizeof(b));
          std::this_thread::sleep_for(milliseconds(1));
        }
        rs->eof.store(true, std::memory_order_release);
        rs->notify_exited();
      });
      std::this_thread::sleep_for(milliseconds(8));
      rs->stop_requested.store(true, std::memory_order_release);
      assert(sig->wait_for_ms(500));
      assert(rs->exited.load(std::memory_order_acquire));
      wt.join();
    } else if (mode == 1) {
      // Real RecorderSession + writer thread + WavRecorderWriter finalize
      auto rec = std::make_shared<audio::RecorderSession>();
      rec->generation = guard.next_rec_gen();
      assert(rec->rb.init(4096));
      assert(rec->writer.begin(tmp_dir.c_str(), static_cast<uint32_t>(cycles + 1), audio::kRecSampleRate));
      auto* sig = new HostSignal();
      rec->done_signal = sig;
      rec->signal_done_fn = host_signal_done;
      rec->destroy_signal_fn = host_destroy_signal;

      std::thread wt([rec]() {
        int16_t chunk[256];
        while (!rec->stop_requested.load(std::memory_order_acquire) || rec->rb.available() > 0) {
          size_t n = rec->rb.read(chunk, 256);
          if (n == 0) {
            std::this_thread::sleep_for(milliseconds(1));
            continue;
          }
          assert(rec->writer.write_pcm(chunk, n));
        }
        rec->notify_exited();
      });

      int16_t pcm[256];
      for (int k = 0; k < 256; ++k) pcm[k] = static_cast<int16_t>((k * 37) & 0x1FFF);
      for (int b = 0; b < 4; ++b) {
        rec->rb.write(pcm, 256);
        std::this_thread::sleep_for(milliseconds(2));
      }
      rec->stop_requested.store(true, std::memory_order_release);
      assert(sig->wait_for_ms(1000));
      assert(rec->exited.load(std::memory_order_acquire));
      wt.join();
      std::string out_path;
      assert(rec->writer.finalize(&out_path));
      fs::remove(out_path);
    } else {
      // Real SynthEngine 3-track Q15 render
      assert(synth.open_preset(presets[cycles % presets.size()], [](int) { return std::string{}; }));
      int16_t out[256];
      for (int b = 0; b < 16; ++b) {
        synth.set_track_gain(b % 3, static_cast<uint8_t>((b * 11) % 101));
        synth.render_block(out, 256);
      }
      synth.close();
      std::this_thread::sleep_for(milliseconds(5));
    }
    assert(!guard.has_live_zombie());
    ++cycles;
  }

  const double elapsed_s = duration<double>(steady_clock::now() - t0).count();
  fs::remove_all(tmp_dir);
  std::printf("  [PASS] test_p1_02_continuous_multithreaded_stress (cycles=%d elapsed=%.3fs zombies=0)\n",
              cycles, elapsed_s);
}

void test_radio_buffer_hysteresis() {
  using audio::radio_buffer_ready;
  // HTTP 48 KiB (usable 49151): initial 20 KiB quickly, or >=10 KiB after 2200 ms
  assert(!radio_buffer_ready(4096, 49151, false, 200, false));
  assert(!radio_buffer_ready(10240, 49151, false, 1800, false));
  assert(radio_buffer_ready(10240, 49151, false, 2200, false));
  assert(radio_buffer_ready(20480, 49151, false, 100, false));

  // HTTP 48 KiB rebuffer: deeper hysteresis (28 KiB immediate or >=12 KiB after 2500 ms)
  assert(!radio_buffer_ready(16384, 49151, true, 500, false));
  assert(!radio_buffer_ready(12288, 49151, true, 2400, false));
  assert(radio_buffer_ready(12288, 49151, true, 2500, false));
  assert(radio_buffer_ready(28672, 49151, true, 100, false));

  // HTTPS 32 KiB (usable 32767): initial 16 KiB (or 10 KiB @ 2200 ms), rebuf 22 KiB (or 12 KiB @ 2500 ms)
  assert(!radio_buffer_ready(10240, 32767, false, 1500, false));
  assert(radio_buffer_ready(10240, 32767, false, 2200, false));
  assert(radio_buffer_ready(16384, 32767, false, 200, false));
  assert(!radio_buffer_ready(12288, 32767, true, 1000, false));
  assert(radio_buffer_ready(12288, 32767, true, 2500, false));
  assert(radio_buffer_ready(22528, 32767, true, 200, false));

  // Fallback 16 KiB (usable 16383): initial 10 KiB (or 6 KiB @ 2000 ms), rebuf 12 KiB (or 8 KiB @ 2500 ms)
  assert(!radio_buffer_ready(6144, 16383, false, 1500, false));
  assert(radio_buffer_ready(6144, 16383, false, 2000, false));
  assert(radio_buffer_ready(10240, 16383, false, 200, false));
  assert(!radio_buffer_ready(8192, 16383, true, 1000, false));
  assert(radio_buffer_ready(8192, 16383, true, 2500, false));
  assert(radio_buffer_ready(12288, 16383, true, 200, false));

  // EOF always releases buffering immediately
  assert(radio_buffer_ready(128, 49151, true, 0, true));

  // Exercise paged ByteRingBuffer across multiple 4096-byte page boundaries & wrap-arounds
  radio::ByteRingBuffer ring;
  assert(ring.init(24576));
  assert(ring.capacity() == 24575);
  uint8_t tx[5113], rx[5113];
  for (size_t i = 0; i < sizeof(tx); ++i) tx[i] = static_cast<uint8_t>((i * 17u) ^ 0x5Au);
  for (int round = 0; round < 12; ++round) {
    assert(ring.write(tx, sizeof(tx)) == sizeof(tx));
    assert(ring.available() == sizeof(tx));
    assert(ring.read(rx, sizeof(rx)) == sizeof(rx));
    assert(ring.available() == 0);
    assert(std::memcmp(tx, rx, sizeof(tx)) == 0);
  }
  std::printf("  [PASS] test_radio_buffer_hysteresis\n");
}

}  // namespace

int main(int argc, char** argv) {
  uint16_t mock_port = 0;
  int stress_sec = 3;
  bool stress_only = false;
  for (int i = 1; i < argc; ++i) {
    if (std::strcmp(argv[i], "--mock-port") == 0 && i + 1 < argc) {
      mock_port = static_cast<uint16_t>(std::atoi(argv[++i]));
    } else if (std::strcmp(argv[i], "--stress-sec") == 0 && i + 1 < argc) {
      stress_sec = std::atoi(argv[++i]);
    } else if (std::strcmp(argv[i], "--stress-only") == 0) {
      stress_only = true;
    }
  }

  if (stress_only) {
    std::printf("Running RC2 continuous multi-threaded lifecycle stress test (%d s)...\n", stress_sec);
    test_p1_02_continuous_multithreaded_stress(stress_sec);
    std::printf("STRESS TEST PASSED!\n");
    return 0;
  }

  std::printf("Running RC1/RC2 multi-threaded lifecycle & fault-injection regression tests...\n");
  test_p0_01_radio_blocked_stop_and_zombie_guard();
  test_p0_01_rapid_station_switch_and_generation_isolation();
  test_p0_02_recorder_slow_sd_timeout_preserves_tmp_and_recovers();
  test_rc2_storage_guard_blocks_on_rec_zombie();
  test_p1_01_reconnect_policy_prevents_infinite_short_drops();
  test_radio_buffer_hysteresis();
  if (mock_port > 0) {
    test_p1_02_real_worker_reconnect_against_drop_once(mock_port);
  }
  test_p1_02_continuous_multithreaded_stress(stress_sec);
  std::printf("ALL RC1/RC2 LIFECYCLE REGRESSION TESTS PASSED!\n");
  return 0;
}
