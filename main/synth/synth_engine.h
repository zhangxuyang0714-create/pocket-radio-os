#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

#include "ambient/noise_generator.h"
#include "ambient/wav_source.h"
#include "synth/preset_store.h"

namespace synth {

static constexpr uint32_t kSynthSampleRate = 16000;
static constexpr size_t kSynthBlockFrames = 256;

// Fixed 16 kHz, Q15 fixed-point 3-track sound synthesizer mixer.
// Combines looped local WAV layers + deterministic PRNG noise + slow-modulated wind,
// with per-sample smoothed gain ramps and soft-clipping limiter (zero digital clipping).
class SynthEngine {
 public:
  using WavPathResolver = std::function<std::string(int source_id)>;

  SynthEngine() = default;
  ~SynthEngine();

  SynthEngine(const SynthEngine&) = delete;
  SynthEngine& operator=(const SynthEngine&) = delete;

  // Opens a preset; wav_resolver maps ambient source_id -> full WAV file path.
  // If a WAV file is missing or unreadable, that track gracefully falls back to deterministic pink/brown noise
  // so offline synthesis always works without crashing.
  bool open_preset(const SynthPreset& preset, const WavPathResolver& wav_resolver);
  void close();

  bool is_open() const { return open_; }
  int active_preset_id() const { return preset_.id; }

  // Updates target track gain (0..100%) with click-free per-sample Q15 ramping.
  void set_track_gain(int track_idx, uint8_t pct);
  uint8_t track_gain_pct(int track_idx) const;

  // Renders up to frames (<= kSynthBlockFrames) of 16 kHz mono 16-bit PCM.
  void render_block(int16_t* mono_out, size_t frames);

  // Soft-clipping limiter exposed for host unit verification.
  static int16_t soft_limit(int32_t x);

  uint32_t limiter_hits() const { return limiter_hits_; }

 private:
  struct TrackRuntime {
    LayerKind kind = LayerKind::None;
    bool using_wav = false;
    ambient::WavSource wav;
    ambient::NoiseGenerator noise;
    uint8_t gain_pct = 0;
    int32_t cur_gain_q15 = 0;
    int32_t target_gain_q15 = 0;
    uint32_t lfo_phase = 0;  // 32-bit phase accumulator for slow wind modulation
  };

  bool open_ = false;
  SynthPreset preset_{};
  int32_t master_gain_q15_ = 26214;  // ~0.80
  TrackRuntime tracks_[kMaxTracks]{};
  int16_t track_buf_[kSynthBlockFrames]{};
  uint32_t limiter_hits_ = 0;
};

}  // namespace synth
