#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace ambient {

struct WavInfo {
  uint32_t sample_rate = 0;
  uint16_t channels = 0;
  uint16_t bits_per_sample = 0;
  uint32_t data_offset = 0;
  uint32_t data_bytes = 0;
  uint32_t total_frames = 0;
};

enum class WavOpenResult : uint8_t {
  Ok = 0,
  FileMissing,
  FormatUnsupported,
  IoError,
};

// Streaming 16-bit PCM WAV reader (256-frame blocks, never loads entire file into RAM).
// Skips non-fmt/data RIFF chunks (JUNK, LIST, etc.) and applies 192-frame loop crossfade when looping.
class WavSource {
 public:
  static constexpr uint32_t kMaxFadeFrames = 192;

  WavSource() = default;
  ~WavSource();

  WavSource(const WavSource&) = delete;
  WavSource& operator=(const WavSource&) = delete;

  WavOpenResult open(const char* path, WavInfo& out_info, bool loop = true);
  void close();

  bool is_open() const { return fp_ != nullptr; }
  bool is_looping() const { return loop_; }
  bool reached_eof() const { return eof_; }
  const WavInfo& info() const { return info_; }
  uint32_t current_frame() const { return cur_frame_; }
  uint32_t fade_frames() const { return fade_frames_; }
  uint64_t duration_ms() const {
    return (info_.sample_rate > 0)
               ? (static_cast<uint64_t>(info_.total_frames) * 1000ULL) / info_.sample_rate
               : 0ULL;
  }

  // Reads up to max_frames mono 16-bit samples.
  // When loop=true, seamlessly loops with boundary crossfade.
  // When loop=false, stops at end of file (reached_eof() becomes true, returns < max_frames).
  // Sets out_io_error = true on unexpected EOF / read failure.
  size_t read_frames(int16_t* mono_out, size_t max_frames, bool& out_io_error);

 private:
  bool read_raw_chunk(int16_t* mono_dst, uint32_t frames);

  FILE* fp_ = nullptr;
  WavInfo info_{};
  uint32_t bytes_per_frame_ = 0;
  uint32_t cur_frame_ = 0;
  uint32_t fade_frames_ = 0;
  bool loop_ = true;
  bool eof_ = false;
  int16_t head_fade_[kMaxFadeFrames]{};
};

}  // namespace ambient
