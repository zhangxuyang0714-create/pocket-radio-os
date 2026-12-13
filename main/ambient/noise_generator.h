#pragma once

#include <cstddef>
#include <cstdint>

namespace ambient {

enum class NoiseType : uint8_t {
  White = 0,
  Pink,
  Brown,
};

// Real-time 16 kHz algorithmic noise generator (white / Paul Kellet pink / leaky brown).
// Keeps PRNG and filter states across blocks, includes 1st-order DC-blocking HPF and soft limiting.
class NoiseGenerator {
 public:
  void reset(NoiseType type, uint32_t seed = 0x12345678u);
  void generate(int16_t* mono_out, size_t frames);

  NoiseType type() const { return type_; }

 private:
  float next_uniform();
  int16_t process_sample(float x);

  NoiseType type_ = NoiseType::White;
  uint32_t prng_ = 0x12345678u;

  // Paul Kellet pink-noise filter state
  float b0_ = 0.0f;
  float b1_ = 0.0f;
  float b2_ = 0.0f;
  float b3_ = 0.0f;
  float b4_ = 0.0f;
  float b5_ = 0.0f;
  float b6_ = 0.0f;

  // Leaky brown-noise integrator state
  float brown_ = 0.0f;

  // 1st-order DC-blocking high-pass filter state
  float hp_x1_ = 0.0f;
  float hp_y1_ = 0.0f;
};

}  // namespace ambient
