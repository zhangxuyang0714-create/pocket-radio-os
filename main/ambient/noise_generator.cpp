#include "ambient/noise_generator.h"

#include <algorithm>
#include <cmath>

namespace ambient {

void NoiseGenerator::reset(NoiseType type, uint32_t seed) {
  type_ = type;
  prng_ = (seed == 0u) ? 0x6D2B79F5u : seed;
  b0_ = b1_ = b2_ = b3_ = b4_ = b5_ = b6_ = 0.0f;
  brown_ = 0.0f;
  hp_x1_ = 0.0f;
  hp_y1_ = 0.0f;
}

float NoiseGenerator::next_uniform() {
  // Deterministic xorshift32
  uint32_t x = prng_;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  prng_ = (x == 0u) ? 0x9E3779B9u : x;
  // Convert upper 24 bits to [-1.0, 1.0)
  const float norm = static_cast<float>(prng_ >> 8) * (1.0f / 8388608.0f) - 1.0f;
  return norm;
}

int16_t NoiseGenerator::process_sample(float raw) {
  // 1st-order DC-blocking high-pass filter: fc ~ 10 Hz @ 16 kHz (R = 0.996)
  const float hp = raw - hp_x1_ + 0.996f * hp_y1_;
  hp_x1_ = raw;
  hp_y1_ = hp;

  // Smooth soft limiter (tanh) keeping output strictly inside [-1, 1]
  const float limited = std::tanh(hp);
  const float scaled = std::clamp(limited * 32000.0f, -32767.0f, 32767.0f);
  return static_cast<int16_t>(scaled);
}

void NoiseGenerator::generate(int16_t* mono_out, size_t frames) {
  if (!mono_out || frames == 0) return;

  for (size_t i = 0; i < frames; ++i) {
    const float w = next_uniform();
    float sample = 0.0f;

    switch (type_) {
      case NoiseType::White: {
        sample = w * 0.40f;
        break;
      }
      case NoiseType::Pink: {
        // Paul Kellet's refined 7-stage 1/f approximation
        b0_ = 0.99886f * b0_ + w * 0.0555179f;
        b1_ = 0.99332f * b1_ + w * 0.0750759f;
        b2_ = 0.96900f * b2_ + w * 0.1538520f;
        b3_ = 0.86650f * b3_ + w * 0.3104856f;
        b4_ = 0.55000f * b4_ + w * 0.5329522f;
        b5_ = -0.7616f * b5_ - w * 0.0168980f;
        const float pink = b0_ + b1_ + b2_ + b3_ + b4_ + b5_ + b6_ + w * 0.5362f;
        b6_ = w * 0.115926f;
        sample = pink * 0.11f;
        break;
      }
      case NoiseType::Brown: {
        // Leaky integrator (-6 dB/oct)
        brown_ = 0.992f * brown_ + w * 0.045f;
        brown_ = std::clamp(brown_, -1.5f, 1.5f);
        sample = brown_ * 0.65f;
        break;
      }
    }

    mono_out[i] = process_sample(sample);
  }
}

}  // namespace ambient
