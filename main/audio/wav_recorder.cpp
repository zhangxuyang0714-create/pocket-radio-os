#include "audio/wav_recorder.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

namespace audio {

static void put_le16(uint8_t* p, uint16_t v) {
  p[0] = static_cast<uint8_t>(v & 0xFFu);
  p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
}

static void put_le32(uint8_t* p, uint32_t v) {
  p[0] = static_cast<uint8_t>(v & 0xFFu);
  p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
  p[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
  p[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

static uint16_t get_le16(const uint8_t* p) {
  return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

static uint32_t get_le32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) |
         (static_cast<uint32_t>(p[1]) << 8) |
         (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}

static bool ends_with_ci(const char* str, const char* suffix) {
  if (!str || !suffix) return false;
  const size_t slen = strlen(str);
  const size_t suflen = strlen(suffix);
  if (slen < suflen) return false;
  const char* tail = str + (slen - suflen);
  for (size_t i = 0; i < suflen; ++i) {
    if (std::tolower(static_cast<unsigned char>(tail[i])) !=
        std::tolower(static_cast<unsigned char>(suffix[i]))) {
      return false;
    }
  }
  return true;
}

static bool parse_rec_index_from_name(const char* name, uint32_t& out_idx) {
  if (!name) return false;
  if (std::strncmp(name, "REC_", 4) != 0 && std::strncmp(name, "rec_", 4) != 0) {
    return false;
  }
  const char* p = name + 4;
  if (!std::isdigit(static_cast<unsigned char>(*p))) return false;
  uint32_t val = 0;
  int digits = 0;
  while (std::isdigit(static_cast<unsigned char>(*p)) && digits < 9) {
    val = val * 10u + static_cast<uint32_t>(*p - '0');
    ++p;
    ++digits;
  }
  if (*p != '.') return false;
  out_idx = val;
  return true;
}

void build_wav_header(uint8_t out[kWavHeaderBytes],
                      uint32_t sample_rate,
                      uint16_t channels,
                      uint16_t bits_per_sample,
                      uint32_t data_bytes) {
  const uint16_t block_align = static_cast<uint16_t>(channels * (bits_per_sample / 8u));
  const uint32_t byte_rate = sample_rate * static_cast<uint32_t>(block_align);
  const uint32_t riff_size = 36u + data_bytes;

  std::memcpy(out + 0, "RIFF", 4);
  put_le32(out + 4, riff_size);
  std::memcpy(out + 8, "WAVE", 4);
  std::memcpy(out + 12, "fmt ", 4);
  put_le32(out + 16, 16u);
  put_le16(out + 20, 1u);  // PCM
  put_le16(out + 22, channels);
  put_le32(out + 24, sample_rate);
  put_le32(out + 28, byte_rate);
  put_le16(out + 32, block_align);
  put_le16(out + 34, bits_per_sample);
  std::memcpy(out + 36, "data", 4);
  put_le32(out + 40, data_bytes);
}

bool parse_wav_header(const uint8_t hdr[kWavHeaderBytes], WavHeaderInfo& out) {
  out = WavHeaderInfo{};
  if (std::memcmp(hdr + 0, "RIFF", 4) != 0 ||
      std::memcmp(hdr + 8, "WAVE", 4) != 0 ||
      std::memcmp(hdr + 12, "fmt ", 4) != 0 ||
      std::memcmp(hdr + 36, "data", 4) != 0) {
    return false;
  }
  const uint32_t fmt_size = get_le32(hdr + 16);
  const uint16_t audio_fmt = get_le16(hdr + 20);
  const uint16_t channels = get_le16(hdr + 22);
  const uint32_t sample_rate = get_le32(hdr + 24);
  const uint16_t bits = get_le16(hdr + 34);
  if (fmt_size != 16u || audio_fmt != 1u ||
      (channels != 1u && channels != 2u) ||
      sample_rate < 8000u || sample_rate > 48000u ||
      bits != 16u) {
    return false;
  }
  out.riff_size = get_le32(hdr + 4);
  out.sample_rate = sample_rate;
  out.channels = channels;
  out.bits_per_sample = bits;
  out.data_bytes = get_le32(hdr + 40);
  return true;
}

// --- PcmRingBuffer ---

PcmRingBuffer::~PcmRingBuffer() {
  release();
}

bool PcmRingBuffer::init(size_t capacity_samples) {
  release();
  if (capacity_samples == 0) return false;
  alloc_size_ = capacity_samples + 1;
  buf_ = static_cast<int16_t*>(std::malloc(alloc_size_ * sizeof(int16_t)));
  if (!buf_) {
    alloc_size_ = 0;
    cap_ = 0;
    return false;
  }
  cap_ = capacity_samples;
  reset();
  return true;
}

void PcmRingBuffer::release() {
  if (buf_) {
    std::free(buf_);
    buf_ = nullptr;
  }
  cap_ = 0;
  alloc_size_ = 0;
  head_.store(0, std::memory_order_relaxed);
  tail_.store(0, std::memory_order_relaxed);
  overflow_count_.store(0, std::memory_order_relaxed);
}

void PcmRingBuffer::reset() {
  head_.store(0, std::memory_order_relaxed);
  tail_.store(0, std::memory_order_relaxed);
  overflow_count_.store(0, std::memory_order_relaxed);
}

size_t PcmRingBuffer::available() const {
  if (!buf_ || alloc_size_ == 0) return 0;
  const size_t h = head_.load(std::memory_order_acquire);
  const size_t t = tail_.load(std::memory_order_acquire);
  return (h >= t) ? (h - t) : (alloc_size_ - t + h);
}

size_t PcmRingBuffer::free_space() const {
  if (!buf_ || cap_ == 0) return 0;
  return cap_ - available();
}

size_t PcmRingBuffer::write(const int16_t* samples, size_t count) {
  if (!buf_ || !samples || count == 0 || alloc_size_ == 0) return 0;
  const size_t h = head_.load(std::memory_order_relaxed);
  const size_t t = tail_.load(std::memory_order_acquire);
  const size_t used = (h >= t) ? (h - t) : (alloc_size_ - t + h);
  const size_t avail_space = cap_ - used;
  size_t to_write = std::min(count, avail_space);
  if (to_write < count) {
    overflow_count_.fetch_add(1, std::memory_order_relaxed);
  }
  if (to_write == 0) return 0;

  const size_t first = std::min(to_write, alloc_size_ - h);
  std::memcpy(buf_ + h, samples, first * sizeof(int16_t));
  const size_t second = to_write - first;
  if (second > 0) {
    std::memcpy(buf_, samples + first, second * sizeof(int16_t));
  }
  const size_t next_h = (h + to_write) % alloc_size_;
  head_.store(next_h, std::memory_order_release);
  return to_write;
}

size_t PcmRingBuffer::read(int16_t* out, size_t max_count) {
  if (!buf_ || !out || max_count == 0 || alloc_size_ == 0) return 0;
  const size_t t = tail_.load(std::memory_order_relaxed);
  const size_t h = head_.load(std::memory_order_acquire);
  const size_t avail = (h >= t) ? (h - t) : (alloc_size_ - t + h);
  const size_t to_read = std::min(max_count, avail);
  if (to_read == 0) return 0;

  const size_t first = std::min(to_read, alloc_size_ - t);
  std::memcpy(out, buf_ + t, first * sizeof(int16_t));
  const size_t second = to_read - first;
  if (second > 0) {
    std::memcpy(out + first, buf_, second * sizeof(int16_t));
  }
  const size_t next_t = (t + to_read) % alloc_size_;
  tail_.store(next_t, std::memory_order_release);
  return to_read;
}

// --- WavRecorderWriter ---

WavRecorderWriter::~WavRecorderWriter() {
  abort();
}

bool WavRecorderWriter::begin(const char* dir_path, uint32_t rec_index, uint32_t sample_rate) {
  abort();
  if (!dir_path || !dir_path[0] || rec_index == 0 || sample_rate < 8000u || sample_rate > 48000u) {
    return false;
  }
  struct stat st{};
  if (stat(dir_path, &st) != 0) {
    mkdir(dir_path, 0775);
  }

  char base[32];
  std::snprintf(base, sizeof(base), "REC_%06lu", static_cast<unsigned long>(rec_index));
  filename_ = std::string(base) + ".wav";
  tmp_path_ = std::string(dir_path) + "/" + base + ".tmp";
  final_path_ = std::string(dir_path) + "/" + filename_;

  fp_ = std::fopen(tmp_path_.c_str(), "wb");
  if (!fp_) {
    filename_.clear();
    tmp_path_.clear();
    final_path_.clear();
    return false;
  }

  uint8_t hdr[kWavHeaderBytes];
  build_wav_header(hdr, sample_rate, kRecChannels, kRecBitsPerSample, 0u);
  if (std::fwrite(hdr, 1, sizeof(hdr), fp_) != sizeof(hdr)) {
    abort();
    return false;
  }
  std::fflush(fp_);
  fsync(fileno(fp_));

  sample_rate_ = sample_rate;
  rec_index_ = rec_index;
  data_bytes_ = 0;
  return true;
}

bool WavRecorderWriter::write_pcm(const int16_t* samples, size_t sample_count) {
  if (!fp_ || !samples || sample_count == 0) return false;
  const size_t bytes = sample_count * sizeof(int16_t);
  // Guard against 32-bit RIFF overflow (~2 GiB limit)
  if (static_cast<uint64_t>(data_bytes_) + bytes > 0x7FFF0000ULL) {
    return false;
  }
  if (std::fwrite(samples, 1, bytes, fp_) != bytes) {
    return false;
  }
  data_bytes_ += static_cast<uint32_t>(bytes);
  return true;
}

bool WavRecorderWriter::sync_header() {
  if (!fp_) return false;
  const long cur_pos = std::ftell(fp_);
  if (cur_pos < static_cast<long>(kWavHeaderBytes)) return false;

  uint8_t hdr[kWavHeaderBytes];
  build_wav_header(hdr, sample_rate_, kRecChannels, kRecBitsPerSample, data_bytes_);
  if (std::fseek(fp_, 0, SEEK_SET) != 0) return false;
  const bool ok = (std::fwrite(hdr, 1, sizeof(hdr), fp_) == sizeof(hdr));
  if (std::fseek(fp_, cur_pos, SEEK_SET) != 0) return false;
  std::fflush(fp_);
  fsync(fileno(fp_));
  return ok;
}

bool WavRecorderWriter::finalize(std::string* out_final_path) {
  if (!fp_) return false;
  if (data_bytes_ == 0) {
    abort();
    return false;
  }

  uint8_t hdr[kWavHeaderBytes];
  build_wav_header(hdr, sample_rate_, kRecChannels, kRecBitsPerSample, data_bytes_);
  bool ok = (std::fseek(fp_, 0, SEEK_SET) == 0) &&
            (std::fwrite(hdr, 1, sizeof(hdr), fp_) == sizeof(hdr));
  std::fflush(fp_);
  fsync(fileno(fp_));
  std::fclose(fp_);
  fp_ = nullptr;

  if (!ok) {
    unlink(tmp_path_.c_str());
    return false;
  }

  if (std::rename(tmp_path_.c_str(), final_path_.c_str()) != 0) {
    return false;
  }
  if (out_final_path) {
    *out_final_path = final_path_;
  }
  return true;
}

void WavRecorderWriter::abort() {
  if (fp_) {
    std::fclose(fp_);
    fp_ = nullptr;
  }
  if (!tmp_path_.empty()) {
    unlink(tmp_path_.c_str());
    tmp_path_.clear();
  }
  data_bytes_ = 0;
}

void WavRecorderWriter::close_preserve_tmp() {
  if (fp_) {
    if (data_bytes_ > 0) {
      uint8_t hdr[kWavHeaderBytes];
      build_wav_header(hdr, sample_rate_, kRecChannels, kRecBitsPerSample, data_bytes_);
      if (std::fseek(fp_, 0, SEEK_SET) == 0) {
        (void)std::fwrite(hdr, 1, sizeof(hdr), fp_);
      }
    }
    std::fflush(fp_);
    fsync(fileno(fp_));
    std::fclose(fp_);
    fp_ = nullptr;
  }
  // Clear tmp_path_ without unlinking so ~WavRecorderWriter() will not delete
  // the recoverable .tmp file on disk.
  tmp_path_.clear();
}

uint64_t WavRecorderWriter::duration_ms() const {
  if (sample_rate_ == 0) return 0;
  const uint64_t frames = data_bytes_ / kRecFrameBytes;
  return (frames * 1000ULL) / sample_rate_;
}

// --- Recording Store & Power-Loss .tmp Recovery ---

bool is_safe_recording_name(const char* name) {
  if (!name || !name[0]) return false;
  const size_t len = std::strlen(name);
  if (len < 5 || len > 64) return false;
  if (std::strchr(name, '/') != nullptr ||
      std::strchr(name, '\\') != nullptr ||
      std::strchr(name, ':') != nullptr ||
      std::strstr(name, "..") != nullptr) {
    return false;
  }
  return ends_with_ci(name, ".wav");
}

static bool is_safe_tmp_name(const char* name) {
  if (!name || !name[0]) return false;
  const size_t len = std::strlen(name);
  if (len < 5 || len > 64) return false;
  if (std::strchr(name, '/') != nullptr ||
      std::strchr(name, '\\') != nullptr ||
      std::strchr(name, ':') != nullptr ||
      std::strstr(name, "..") != nullptr) {
    return false;
  }
  return ends_with_ci(name, ".tmp");
}

uint32_t next_recording_index(const char* dir_path) {
  uint32_t max_idx = 0;
  if (!dir_path || !dir_path[0]) return 1;
  DIR* d = opendir(dir_path);
  if (!d) return 1;
  struct dirent* ent = nullptr;
  while ((ent = readdir(d)) != nullptr) {
    uint32_t idx = 0;
    if (parse_rec_index_from_name(ent->d_name, idx)) {
      if (idx > max_idx) max_idx = idx;
    }
  }
  closedir(d);
  return max_idx + 1u;
}

static bool verify_recovered_wav(const char* path, uint32_t expected_data_bytes) {
  struct stat st{};
  if (stat(path, &st) != 0) return false;
  if (static_cast<uint64_t>(st.st_size) != static_cast<uint64_t>(kWavHeaderBytes) + expected_data_bytes) {
    return false;
  }
  FILE* fp = std::fopen(path, "rb");
  if (!fp) return false;
  uint8_t hdr[kWavHeaderBytes];
  const size_t nr = std::fread(hdr, 1, sizeof(hdr), fp);
  std::fclose(fp);
  if (nr != sizeof(hdr)) return false;
  WavHeaderInfo info{};
  if (!parse_wav_header(hdr, info)) return false;
  return info.data_bytes == expected_data_bytes && info.riff_size == 36u + expected_data_bytes;
}

RecoveryReport recover_temp_recordings(const char* dir_path) {
  RecoveryReport rep{};
  if (!dir_path || !dir_path[0]) return rep;

  DIR* d = opendir(dir_path);
  if (!d) return rep;

  std::vector<std::string> tmp_names;
  struct dirent* ent = nullptr;
  while ((ent = readdir(d)) != nullptr) {
    if (is_safe_tmp_name(ent->d_name)) {
      tmp_names.emplace_back(ent->d_name);
    }
  }
  closedir(d);
  std::sort(tmp_names.begin(), tmp_names.end());

  uint8_t copy_buf[2048];
  for (const auto& name : tmp_names) {
    ++rep.scanned;
    const std::string src_path = std::string(dir_path) + "/" + name;
    struct stat st{};
    if (stat(src_path.c_str(), &st) != 0 || !S_ISREG(st.st_mode) ||
        st.st_size <= static_cast<off_t>(kWavHeaderBytes)) {
      ++rep.skipped_invalid;
      continue;
    }

    FILE* in = std::fopen(src_path.c_str(), "rb");
    if (!in) {
      ++rep.failed;
      continue;
    }
    uint8_t hdr[kWavHeaderBytes];
    if (std::fread(hdr, 1, sizeof(hdr), in) != sizeof(hdr)) {
      std::fclose(in);
      ++rep.skipped_invalid;
      continue;
    }
    WavHeaderInfo info{};
    if (!parse_wav_header(hdr, info)) {
      std::fclose(in);
      ++rep.skipped_invalid;
      continue;
    }

    const uint64_t frame_bytes = static_cast<uint64_t>(info.channels) * (info.bits_per_sample / 8u);
    const uint64_t raw_pcm = static_cast<uint64_t>(st.st_size) - kWavHeaderBytes;
    const uint64_t aligned_pcm = (raw_pcm / frame_bytes) * frame_bytes;
    if (aligned_pcm == 0 || aligned_pcm > 0x7FFF0000ULL) {
      std::fclose(in);
      ++rep.skipped_invalid;
      continue;
    }
    const uint32_t final_data_bytes = static_cast<uint32_t>(aligned_pcm);

    // Choose destination filename without overwriting any existing valid .wav
    std::string dest_name = name.substr(0, name.size() - 4) + ".wav";
    std::string dest_path = std::string(dir_path) + "/" + dest_name;
    struct stat dst_st{};
    if (stat(dest_path.c_str(), &dst_st) == 0) {
      const uint32_t idx = next_recording_index(dir_path);
      char alt[32];
      std::snprintf(alt, sizeof(alt), "REC_%06lu.wav", static_cast<unsigned long>(idx));
      dest_name = alt;
      dest_path = std::string(dir_path) + "/" + dest_name;
    }
    const std::string stage_path = dest_path + ".rec";

    FILE* out = std::fopen(stage_path.c_str(), "wb");
    if (!out) {
      std::fclose(in);
      ++rep.failed;
      continue;
    }

    uint8_t fixed_hdr[kWavHeaderBytes];
    build_wav_header(fixed_hdr, info.sample_rate, info.channels, info.bits_per_sample, final_data_bytes);
    bool copy_ok = (std::fwrite(fixed_hdr, 1, sizeof(fixed_hdr), out) == sizeof(fixed_hdr));

    uint32_t rem = final_data_bytes;
    while (copy_ok && rem > 0) {
      const size_t chunk = std::min<size_t>(rem, sizeof(copy_buf));
      if (std::fread(copy_buf, 1, chunk, in) != chunk ||
          std::fwrite(copy_buf, 1, chunk, out) != chunk) {
        copy_ok = false;
        break;
      }
      rem -= static_cast<uint32_t>(chunk);
    }

    std::fflush(out);
    fsync(fileno(out));
    std::fclose(out);
    std::fclose(in);

    if (!copy_ok || !verify_recovered_wav(stage_path.c_str(), final_data_bytes)) {
      unlink(stage_path.c_str());
      ++rep.failed;
      continue;
    }

    if (std::rename(stage_path.c_str(), dest_path.c_str()) != 0) {
      unlink(stage_path.c_str());
      ++rep.failed;
      continue;
    }

    // Only remove original .tmp AFTER recovered .wav is verified and in place
    unlink(src_path.c_str());
    ++rep.recovered;
    rep.recovered_files.push_back(dest_name);
  }

  return rep;
}

std::vector<RecordingEntry> list_recordings(const char* dir_path) {
  std::vector<RecordingEntry> items;
  if (!dir_path || !dir_path[0]) return items;

  DIR* d = opendir(dir_path);
  if (!d) return items;

  struct dirent* ent = nullptr;
  while ((ent = readdir(d)) != nullptr) {
    if (!is_safe_recording_name(ent->d_name)) continue;
    const std::string full = std::string(dir_path) + "/" + ent->d_name;
    struct stat st{};
    if (stat(full.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) continue;

    RecordingEntry e{};
    e.filename = ent->d_name;
    e.full_path = full;
    e.size_bytes = static_cast<uint32_t>(std::max<off_t>(0, st.st_size));
    uint32_t parsed_idx = 0;
    if (parse_rec_index_from_name(ent->d_name, parsed_idx)) {
      e.index = parsed_idx;
    }

    FILE* fp = std::fopen(full.c_str(), "rb");
    if (fp) {
      uint8_t hdr[kWavHeaderBytes];
      if (std::fread(hdr, 1, sizeof(hdr), fp) == sizeof(hdr)) {
        WavHeaderInfo info{};
        if (parse_wav_header(hdr, info) && info.sample_rate > 0) {
          e.sample_rate = info.sample_rate;
          const uint64_t frame_bytes = static_cast<uint64_t>(info.channels) * (info.bits_per_sample / 8u);
          const uint64_t frames = info.data_bytes / frame_bytes;
          e.duration_ms = static_cast<uint32_t>((frames * 1000ULL) / info.sample_rate);
        }
      }
      std::fclose(fp);
    }
    items.push_back(std::move(e));
    if (items.size() >= 128) break;
  }
  closedir(d);

  // Sort newest (highest REC_XXXXXX index) first, then reverse filename
  std::sort(items.begin(), items.end(), [](const RecordingEntry& a, const RecordingEntry& b) {
    if (a.index != b.index) return a.index > b.index;
    return a.filename > b.filename;
  });
  return items;
}

bool delete_recording(const char* dir_path, const char* filename) {
  if (!dir_path || !dir_path[0] || !is_safe_recording_name(filename)) return false;
  const std::string full = std::string(dir_path) + "/" + filename;
  return unlink(full.c_str()) == 0;
}

}  // namespace audio
