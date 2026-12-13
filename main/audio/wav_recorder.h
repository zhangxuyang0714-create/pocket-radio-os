#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace audio {

static constexpr size_t kWavHeaderBytes = 44;
static constexpr uint32_t kRecSampleRate = 16000;
static constexpr uint16_t kRecChannels = 1;
static constexpr uint16_t kRecBitsPerSample = 16;
static constexpr uint32_t kRecFrameBytes = kRecChannels * (kRecBitsPerSample / 8);
static constexpr uint64_t kMinFreeSpaceBytes = 10ULL * 1024ULL * 1024ULL;  // 10 MiB
static constexpr const char* kRecordingsDir = "/sd/pocketradio/recordings";

struct WavHeaderInfo {
  uint32_t sample_rate = 0;
  uint16_t channels = 0;
  uint16_t bits_per_sample = 0;
  uint32_t riff_size = 0;
  uint32_t data_bytes = 0;
};

// Build standard 44-byte RIFF/WAVE PCM header (little-endian).
void build_wav_header(uint8_t out[kWavHeaderBytes],
                      uint32_t sample_rate,
                      uint16_t channels,
                      uint16_t bits_per_sample,
                      uint32_t data_bytes);

// Validate and parse standard 44-byte RIFF/WAVE PCM header.
bool parse_wav_header(const uint8_t hdr[kWavHeaderBytes], WavHeaderInfo& out);

// Lock-free single-producer / single-consumer bounded ring buffer for int16_t PCM samples.
class PcmRingBuffer {
 public:
  PcmRingBuffer() = default;
  ~PcmRingBuffer();

  PcmRingBuffer(const PcmRingBuffer&) = delete;
  PcmRingBuffer& operator=(const PcmRingBuffer&) = delete;

  bool init(size_t capacity_samples);
  void release();
  void reset();

  size_t write(const int16_t* samples, size_t count);
  size_t read(int16_t* out, size_t max_count);

  size_t available() const;
  size_t free_space() const;
  size_t capacity() const { return cap_; }
  uint32_t overflow_count() const { return overflow_count_.load(std::memory_order_relaxed); }

 private:
  int16_t* buf_ = nullptr;
  size_t cap_ = 0;
  size_t alloc_size_ = 0;  // cap_ + 1 to distinguish full vs empty
  std::atomic<size_t> head_{0};
  std::atomic<size_t> tail_{0};
  std::atomic<uint32_t> overflow_count_{0};
};

// Streaming WAV recorder writer: writes REC_XXXXXX.tmp -> periodic header sync -> rename to .wav.
class WavRecorderWriter {
 public:
  WavRecorderWriter() = default;
  ~WavRecorderWriter();

  WavRecorderWriter(const WavRecorderWriter&) = delete;
  WavRecorderWriter& operator=(const WavRecorderWriter&) = delete;

  bool begin(const char* dir_path, uint32_t rec_index, uint32_t sample_rate = kRecSampleRate);
  bool write_pcm(const int16_t* samples, size_t sample_count);
  bool sync_header();
  bool finalize(std::string* out_final_path = nullptr);
  void abort();
  void close_preserve_tmp();

  bool is_open() const { return fp_ != nullptr; }
  uint32_t data_bytes() const { return data_bytes_; }
  uint32_t sample_rate() const { return sample_rate_; }
  uint32_t rec_index() const { return rec_index_; }
  uint64_t duration_ms() const;
  const std::string& filename() const { return filename_; }
  const std::string& tmp_path() const { return tmp_path_; }
  const std::string& final_path() const { return final_path_; }

 private:
  FILE* fp_ = nullptr;
  uint32_t sample_rate_ = kRecSampleRate;
  uint32_t rec_index_ = 0;
  uint32_t data_bytes_ = 0;
  std::string filename_;
  std::string tmp_path_;
  std::string final_path_;
};

struct RecoveryReport {
  int scanned = 0;
  int recovered = 0;
  int skipped_invalid = 0;
  int failed = 0;
  std::vector<std::string> recovered_files;
};

struct RecordingEntry {
  std::string filename;
  std::string full_path;
  uint32_t index = 0;
  uint32_t size_bytes = 0;
  uint32_t duration_ms = 0;
  uint32_t sample_rate = kRecSampleRate;
};

// Security check: only plain filenames inside recordings dir (no path traversal).
bool is_safe_recording_name(const char* name);

// Find next sequential recording index (max existing REC_XXXXXX.{wav,tmp} + 1, minimum 1).
uint32_t next_recording_index(const char* dir_path);

// Recover any interrupted *.tmp recordings on boot (sample-aligned copy, verify, then remove .tmp).
RecoveryReport recover_temp_recordings(const char* dir_path);

// List valid *.wav recordings in dir_path (newest/highest index first).
std::vector<RecordingEntry> list_recordings(const char* dir_path);

// Delete a verified local recording file inside dir_path.
bool delete_recording(const char* dir_path, const char* filename);

}  // namespace audio
