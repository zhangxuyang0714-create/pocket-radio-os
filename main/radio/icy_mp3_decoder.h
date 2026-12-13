#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>

namespace radio {

// Bounded paged SPSC byte ring buffer for compressed MP3 stream between net task and audio task.
// Allocates fixed 4 KiB pages via malloc so 0-PSRAM ESP32-S3 never needs one huge contiguous block.
class ByteRingBuffer {
 public:
  static constexpr size_t kPageSize = 4096;
  static constexpr size_t kMaxPages = 16;  // Up to 64 KiB

  ByteRingBuffer() = default;
  ~ByteRingBuffer();

  ByteRingBuffer(const ByteRingBuffer&) = delete;
  ByteRingBuffer& operator=(const ByteRingBuffer&) = delete;

  bool init(size_t capacity_bytes);
  void release();
  void clear();

  size_t capacity() const { return (cap_ > 0) ? (cap_ - 1) : 0; }
  size_t available() const;
  size_t free_space() const;

  // Producer (network task): writes up to len bytes, returns bytes actually written.
  size_t write(const uint8_t* data, size_t len);

  // Consumer (audio task): reads up to max_len bytes, returns bytes actually read.
  size_t read(uint8_t* dst, size_t max_len);

  uint8_t fill_pct() const;

 private:
  uint8_t* pages_[kMaxPages]{};
  size_t num_pages_ = 0;
  size_t cap_ = 0;
  std::atomic<size_t> head_{0};
  std::atomic<size_t> tail_{0};
};

// Shoutcast/Icecast ICY metadata stripper.
// Splits incoming HTTP bytes into pure audio bytes and optional StreamTitle strings.
class IcyStripper {
 public:
  void reset(uint32_t metaint);

  // Processes input bytes; writes pure audio bytes into audio_out (must be >= in_len).
  // Returns number of audio bytes written. Sets out_title_updated=true if a new StreamTitle arrived.
  size_t process(const uint8_t* in_data,
                 size_t in_len,
                 uint8_t* audio_out,
                 bool& out_title_updated);

  const std::string& last_title() const { return last_title_; }
  uint32_t metaint() const { return metaint_; }

 private:
  void parse_meta_block();

  uint32_t metaint_ = 0;
  uint32_t audio_rem_ = 0;
  uint16_t meta_rem_ = 0;
  bool reading_meta_len_ = false;
  std::string meta_buf_;
  std::string last_title_;
};

struct Mp3FrameInfo {
  int sample_rate = 0;
  int channels = 0;
  int bitrate_kbps = 0;
  int samples_mono = 0;  // Number of mono PCM samples written to output
};

// Streaming MP3 decoder wrapping minimp3 (CC0).
// Dynamically allocates mp3dec_t on init() and frees it on deinit() so idle RAM is 0.
class Mp3StreamDecoder {
 public:
  static constexpr size_t kInBufBytes = 4096;
  static constexpr size_t kMaxFrameSamples = 1152;

  Mp3StreamDecoder() = default;
  ~Mp3StreamDecoder();

  Mp3StreamDecoder(const Mp3StreamDecoder&) = delete;
  Mp3StreamDecoder& operator=(const Mp3StreamDecoder&) = delete;

  bool init();
  void deinit();
  void reset_stream();

  size_t buffered_bytes() const { return in_len_; }
  size_t writable_bytes() const { return kInBufBytes - in_len_; }

  // Feeds compressed MP3 bytes into internal buffer. Returns bytes accepted.
  size_t feed(const uint8_t* data, size_t len);

  // Attempts to decode one MP3 frame into mono_out (size >= kMaxFrameSamples).
  // Returns true if a valid PCM frame was decoded; false if more input bytes are needed.
  bool decode_next(int16_t* mono_out, size_t max_mono_samples, Mp3FrameInfo& out_info, bool flush = false);

  uint32_t frames_decoded() const { return frames_decoded_; }
  uint32_t corrupt_skips() const { return corrupt_skips_; }

 private:
  void* dec_ = nullptr;  // Opaque mp3dec_t*
  void* scratch_ = nullptr;  // Opaque mp3dec_scratch_t* (~16.7 KiB, heap-only while radio is active)
  uint8_t* in_buf_ = nullptr;
  size_t in_len_ = 0;
  int16_t* scratch_pcm_ = nullptr;  // kMaxFrameSamples * 2
  uint32_t frames_decoded_ = 0;
  uint32_t corrupt_skips_ = 0;
};

// Checks HTTP Content-Type header for MP3 stream compatibility.
// Returns true for audio/mpeg, audio/mp3, application/octet-stream, or empty.
// Returns false for explicitly unsupported codecs (aac, ogg, flac, text/html, etc.).
bool is_supported_radio_content_type(const char* content_type);

}  // namespace radio
