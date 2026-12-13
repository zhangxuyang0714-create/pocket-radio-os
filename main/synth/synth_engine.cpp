#include "synth/synth_engine.h"

#include <algorithm>
#include <cstring>

namespace synth {

namespace {

int32_t pct_to_q15(uint8_t pct) {
  if (pct == 0) return 0;
  if (pct >= 100) return 32768;
  return (static_cast<int32_t>(pct) * 32768 + 50) / 100;
}

// Smooth fixed-point triangle LFO in range [0.35 .. 1.00] in Q15 (~11469 .. 32768)
int32_t wind_lfo_q15(uint32_t phase) {
  // Top 16 bits represent [0..65535]; fold into [0..32767] triangle wave
  uint32_t p = (phase >> 16) & 0xFFFFu;
  uint32_t tri = (p < 32768u) ? p : (65535u - p);
  // Map [0..32767] -> [11469..32768]
  return 11469 + static_cast<int32_t>((tri * 21299u) >> 15);
}

}  // namespace

SynthEngine::~SynthEngine() {
  close();
}

int16_t SynthEngine::soft_limit(int32_t x) {
  // Linear below +-24576 (~ -2.5 dBFS); smooth hyperbolic soft knee above, asymptote < 32767
  constexpr int32_t kKnee = 24576;
  constexpr int32_t kHeadroom = 8191;  // 32767 - 24576
  if (x > kKnee) {
    const int32_t over = x - kKnee;
    // y = kKnee + kHeadroom * over / (over + kHeadroom)
    const int32_t compressed = static_cast<int32_t>(
        (static_cast<int64_t>(kHeadroom) * over) / (over + kHeadroom));
    return static_cast<int16_t>(std::min<int32_t>(32767, kKnee + compressed));
  }
  if (x < -kKnee) {
    const int32_t over = (-x) - kKnee;
    const int32_t compressed = static_cast<int32_t>(
        (static_cast<int64_t>(kHeadroom) * over) / (over + kHeadroom));
    return static_cast<int16_t>(std::max<int32_t>(-32768, -(kKnee + compressed)));
  }
  return static_cast<int16_t>(x);
}

bool SynthEngine::open_preset(const SynthPreset& preset, const WavPathResolver& wav_resolver) {
  close();
  preset_ = preset;
  master_gain_q15_ = pct_to_q15(preset.master_gain_pct);
  limiter_hits_ = 0;

  for (int i = 0; i < kMaxTracks; ++i) {
    auto& tr = tracks_[i];
    const auto& l = preset.layers[i];
    tr.kind = l.kind;
    tr.using_wav = false;
    tr.gain_pct = std::min<uint8_t>(l.gain_pct, 100);
    tr.target_gain_q15 = pct_to_q15(tr.gain_pct);
    tr.cur_gain_q15 = tr.target_gain_q15;
    tr.lfo_phase = static_cast<uint32_t>(i * 0x40000000u);

    const uint32_t seed = preset.seed ^ (0x9E3779B9u * static_cast<uint32_t>(i + 1));

    if (l.kind == LayerKind::WavSourceId) {
      std::string wav_path = wav_resolver ? wav_resolver(l.source_id) : std::string{};
      if (!wav_path.empty()) {
        ambient::WavInfo wi{};
        if (tr.wav.open(wav_path.c_str(), wi, true) == ambient::WavOpenResult::Ok &&
            wi.sample_rate == kSynthSampleRate) {
          tr.using_wav = true;
        } else {
          tr.wav.close();
        }
      }
      // Graceful fallback if WAV missing on SD: deterministic noise so synth still plays
      if (!tr.using_wav) {
        const auto fallback_noise = (l.source_id == 4 || l.source_id == 6)
                                        ? ambient::NoiseType::Brown
                                        : ambient::NoiseType::Pink;
        tr.noise.reset(fallback_noise, seed);
      }
    } else if (l.kind == LayerKind::WhiteNoise) {
      tr.noise.reset(ambient::NoiseType::White, seed);
    } else if (l.kind == LayerKind::PinkNoise) {
      tr.noise.reset(ambient::NoiseType::Pink, seed);
    } else if (l.kind == LayerKind::BrownNoise || l.kind == LayerKind::WindMod) {
      tr.noise.reset(ambient::NoiseType::Brown, seed);
    }
  }

  open_ = true;
  return true;
}

void SynthEngine::close() {
  for (int i = 0; i < kMaxTracks; ++i) {
    tracks_[i].wav.close();
    tracks_[i].using_wav = false;
    tracks_[i].kind = LayerKind::None;
  }
  open_ = false;
}

void SynthEngine::set_track_gain(int track_idx, uint8_t pct) {
  if (track_idx < 0 || track_idx >= kMaxTracks) return;
  pct = std::min<uint8_t>(pct, 100);
  tracks_[track_idx].gain_pct = pct;
  tracks_[track_idx].target_gain_q15 = pct_to_q15(pct);
}

uint8_t SynthEngine::track_gain_pct(int track_idx) const {
  if (track_idx < 0 || track_idx >= kMaxTracks) return 0;
  return tracks_[track_idx].gain_pct;
}

void SynthEngine::render_block(int16_t* mono_out, size_t frames) {
  if (!mono_out || frames == 0) return;
  if (!open_) {
    std::memset(mono_out, 0, frames * sizeof(int16_t));
    return;
  }

  const size_t n = std::min(frames, kSynthBlockFrames);
  int32_t acc[kSynthBlockFrames]{};

  for (int t = 0; t < kMaxTracks; ++t) {
    auto& tr = tracks_[t];
    if (tr.kind == LayerKind::None) continue;
    if (tr.cur_gain_q15 == 0 && tr.target_gain_q15 == 0) continue;

    if (tr.using_wav) {
      bool io_err = false;
      const size_t got = tr.wav.read_frames(track_buf_, n, io_err);
      if (io_err || got == 0) {
        // Fallback to noise mid-playback if SD card is removed or read fails
        tr.wav.close();
        tr.using_wav = false;
        tr.noise.reset(ambient::NoiseType::Pink, preset_.seed ^ static_cast<uint32_t>(t + 77));
        tr.noise.generate(track_buf_, n);
      } else if (got < n) {
        std::memset(track_buf_ + got, 0, (n - got) * sizeof(int16_t));
      }
    } else {
      tr.noise.generate(track_buf_, n);
    }

    // ~0.18 Hz slow wind LFO step per sample @ 16 kHz: 2^32 * 0.18 / 16000 ~= 48318
    constexpr uint32_t kWindLfoStep = 48318u;
    // Click-free gain ramp: ~16ms full-scale slew (128 Q15 units per sample)
    constexpr int32_t kGainSlew = 128;

    for (size_t i = 0; i < n; ++i) {
      if (tr.cur_gain_q15 < tr.target_gain_q15) {
        tr.cur_gain_q15 = std::min(tr.target_gain_q15, tr.cur_gain_q15 + kGainSlew);
      } else if (tr.cur_gain_q15 > tr.target_gain_q15) {
        tr.cur_gain_q15 = std::max(tr.target_gain_q15, tr.cur_gain_q15 - kGainSlew);
      }

      int32_t s = (static_cast<int32_t>(track_buf_[i]) * tr.cur_gain_q15) >> 15;
      if (tr.kind == LayerKind::WindMod) {
        const int32_t lfo = wind_lfo_q15(tr.lfo_phase);
        tr.lfo_phase += kWindLfoStep;
        s = (s * lfo) >> 15;
      }
      acc[i] += s;
    }
  }

  for (size_t i = 0; i < n; ++i) {
    int32_t mixed = (acc[i] * master_gain_q15_) >> 15;
    if (preset_.limiter) {
      if (mixed > 24576 || mixed < -24576) {
        ++limiter_hits_;
      }
      mono_out[i] = soft_limit(mixed);
    } else {
      mono_out[i] = static_cast<int16_t>(std::clamp<int32_t>(mixed, -32768, 32767));
    }
  }

  if (frames > n) {
    std::memset(mono_out + n, 0, (frames - n) * sizeof(int16_t));
  }
}

}  // namespace synth
