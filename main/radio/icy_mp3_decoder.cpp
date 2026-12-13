#include "radio/icy_mp3_decoder.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <new>

#define MINIMP3_ONLY_MP3
#define MINIMP3_NO_SIMD
#define MINIMP3_IMPLEMENTATION
#include "third_party/minimp3/minimp3.h"

namespace radio {

// ================= ByteRingBuffer =================

ByteRingBuffer::~ByteRingBuffer() {
  release();
}

bool ByteRingBuffer::init(size_t capacity_bytes) {
  release();
  if (capacity_bytes < 512) return false;
  const size_t want_pages = std::min(kMaxPages, (capacity_bytes + kPageSize - 1) / kPageSize);
  for (size_t i = 0; i < want_pages; ++i) {
    pages_[i] = static_cast<uint8_t*>(std::malloc(kPageSize));
    if (!pages_[i]) {
      release();
      return false;
    }
    num_pages_ = i + 1;
  }
  cap_ = num_pages_ * kPageSize;
  head_.store(0, std::memory_order_relaxed);
  tail_.store(0, std::memory_order_relaxed);
  return true;
}

void ByteRingBuffer::release() {
  for (size_t i = 0; i < kMaxPages; ++i) {
    if (pages_[i]) {
      std::free(pages_[i]);
      pages_[i] = nullptr;
    }
  }
  num_pages_ = 0;
  cap_ = 0;
  head_.store(0, std::memory_order_relaxed);
  tail_.store(0, std::memory_order_relaxed);
}

void ByteRingBuffer::clear() {
  head_.store(0, std::memory_order_release);
  tail_.store(0, std::memory_order_release);
}

size_t ByteRingBuffer::available() const {
  if (num_pages_ == 0 || cap_ == 0) return 0;
  const size_t h = head_.load(std::memory_order_acquire);
  const size_t t = tail_.load(std::memory_order_acquire);
  return (h >= t) ? (h - t) : (cap_ - t + h);
}

size_t ByteRingBuffer::free_space() const {
  if (num_pages_ == 0 || cap_ <= 1) return 0;
  return (cap_ - 1) - available();
}

size_t ByteRingBuffer::write(const uint8_t* data, size_t len) {
  if (num_pages_ == 0 || !data || len == 0 || cap_ <= 1) return 0;
  const size_t space = free_space();
  const size_t to_write = std::min(len, space);
  if (to_write == 0) return 0;

  size_t h = head_.load(std::memory_order_relaxed);
  size_t done = 0;
  while (done < to_write) {
    const size_t page_idx = h / kPageSize;
    const size_t page_off = h % kPageSize;
    const size_t chunk = std::min(to_write - done, kPageSize - page_off);
    std::memcpy(pages_[page_idx] + page_off, data + done, chunk);
    done += chunk;
    h = (h + chunk) % cap_;
  }
  head_.store(h, std::memory_order_release);
  return to_write;
}

size_t ByteRingBuffer::read(uint8_t* dst, size_t max_len) {
  if (num_pages_ == 0 || !dst || max_len == 0 || cap_ <= 1) return 0;
  const size_t avail = available();
  const size_t to_read = std::min(max_len, avail);
  if (to_read == 0) return 0;

  size_t t = tail_.load(std::memory_order_relaxed);
  size_t done = 0;
  while (done < to_read) {
    const size_t page_idx = t / kPageSize;
    const size_t page_off = t % kPageSize;
    const size_t chunk = std::min(to_read - done, kPageSize - page_off);
    std::memcpy(dst + done, pages_[page_idx] + page_off, chunk);
    done += chunk;
    t = (t + chunk) % cap_;
  }
  tail_.store(t, std::memory_order_release);
  return to_read;
}

uint8_t ByteRingBuffer::fill_pct() const {
  if (num_pages_ == 0 || cap_ <= 1) return 0;
  return static_cast<uint8_t>((available() * 100u) / (cap_ - 1));
}

// ================= IcyStripper =================

void IcyStripper::reset(uint32_t metaint) {
  metaint_ = metaint;
  audio_rem_ = metaint;
  meta_rem_ = 0;
  reading_meta_len_ = false;
  meta_buf_.clear();
  last_title_.clear();
}

void IcyStripper::parse_meta_block() {
  // Format: StreamTitle='Artist - Song';StreamUrl='...';
  const char* key = "StreamTitle='";
  const size_t pos = meta_buf_.find(key);
  if (pos == std::string::npos) return;
  const size_t start = pos + std::strlen(key);
  size_t end = meta_buf_.find("';", start);
  if (end == std::string::npos) {
    end = meta_buf_.find('\'', start);
  }
  if (end == std::string::npos || end <= start) return;
  std::string title = meta_buf_.substr(start, end - start);
  if (title.size() > 63) title.resize(63);
  last_title_ = std::move(title);
}

size_t IcyStripper::process(const uint8_t* in_data,
                            size_t in_len,
                            uint8_t* audio_out,
                            bool& out_title_updated) {
  out_title_updated = false;
  if (!in_data || in_len == 0 || !audio_out) return 0;

  if (metaint_ == 0) {
    std::memcpy(audio_out, in_data, in_len);
    return in_len;
  }

  size_t out_n = 0;
  size_t i = 0;
  while (i < in_len) {
    if (reading_meta_len_) {
      meta_rem_ = static_cast<uint16_t>(in_data[i++]) * 16u;
      reading_meta_len_ = false;
      meta_buf_.clear();
      if (meta_rem_ == 0) {
        audio_rem_ = metaint_;
      }
      continue;
    }

    if (meta_rem_ > 0) {
      const size_t take = std::min<size_t>(meta_rem_, in_len - i);
      if (meta_buf_.size() < 512u) {
        const size_t keep = std::min<size_t>(take, 512u - meta_buf_.size());
        meta_buf_.append(reinterpret_cast<const char*>(in_data + i), keep);
      }
      i += take;
      meta_rem_ = static_cast<uint16_t>(meta_rem_ - take);
      if (meta_rem_ == 0) {
        const std::string prev = last_title_;
        parse_meta_block();
        if (last_title_ != prev && !last_title_.empty()) {
          out_title_updated = true;
        }
        audio_rem_ = metaint_;
      }
      continue;
    }

    const size_t take = std::min<size_t>(audio_rem_, in_len - i);
    std::memcpy(audio_out + out_n, in_data + i, take);
    out_n += take;
    i += take;
    audio_rem_ -= static_cast<uint32_t>(take);
    if (audio_rem_ == 0) {
      reading_meta_len_ = true;
    }
  }
  return out_n;
}

// ================= Mp3StreamDecoder =================

Mp3StreamDecoder::~Mp3StreamDecoder() {
  deinit();
}

bool Mp3StreamDecoder::init() {
  deinit();
  auto* d = static_cast<mp3dec_t*>(std::calloc(1, sizeof(mp3dec_t)));
  void* scr = std::calloc(1, mp3dec_scratch_size());
  auto* ib = static_cast<uint8_t*>(std::malloc(kInBufBytes));
  auto* pcm = static_cast<int16_t*>(std::malloc(kMaxFrameSamples * 2 * sizeof(int16_t)));
  if (!d || !scr || !ib || !pcm) {
    std::free(d);
    std::free(scr);
    std::free(ib);
    std::free(pcm);
    return false;
  }
  mp3dec_init(d);
  dec_ = d;
  scratch_ = scr;
  in_buf_ = ib;
  scratch_pcm_ = pcm;
  in_len_ = 0;
  frames_decoded_ = 0;
  corrupt_skips_ = 0;
  return true;
}

void Mp3StreamDecoder::deinit() {
  std::free(dec_);
  std::free(scratch_);
  std::free(in_buf_);
  std::free(scratch_pcm_);
  dec_ = nullptr;
  scratch_ = nullptr;
  in_buf_ = nullptr;
  scratch_pcm_ = nullptr;
  in_len_ = 0;
}

void Mp3StreamDecoder::reset_stream() {
  if (dec_) {
    mp3dec_init(static_cast<mp3dec_t*>(dec_));
  }
  in_len_ = 0;
  frames_decoded_ = 0;
  corrupt_skips_ = 0;
}

size_t Mp3StreamDecoder::feed(const uint8_t* data, size_t len) {
  if (!in_buf_ || !data || len == 0) return 0;
  const size_t space = kInBufBytes - in_len_;
  const size_t take = std::min(len, space);
  if (take > 0) {
    std::memcpy(in_buf_ + in_len_, data, take);
    in_len_ += take;
  }
  return take;
}

bool Mp3StreamDecoder::decode_next(int16_t* mono_out,
                                   size_t max_mono_samples,
                                   Mp3FrameInfo& out_info,
                                   bool flush) {
  out_info = Mp3FrameInfo{};
  if (!dec_ || !scratch_ || !in_buf_ || !scratch_pcm_ || !mono_out || max_mono_samples == 0) {
    return false;
  }

  // Keep trying until we decode a valid PCM frame or need more data
  const size_t min_bytes = flush ? 128u : 2048u;
  while (in_len_ >= min_bytes) {
    mp3dec_frame_info_t info{};
    const int samples = mp3dec_decode_frame_ex(static_cast<mp3dec_t*>(dec_),
                                               in_buf_,
                                               static_cast<int>(in_len_),
                                               scratch_pcm_,
                                               &info,
                                               scratch_);
    if (info.frame_bytes > 0) {
      const size_t consumed = std::min<size_t>(static_cast<size_t>(info.frame_bytes), in_len_);
      if (consumed < in_len_) {
        std::memmove(in_buf_, in_buf_ + consumed, in_len_ - consumed);
      }
      in_len_ -= consumed;
    } else {
      // No sync found yet: if buffer is nearly full, discard half to prevent stall on garbage
      if (in_len_ >= kInBufBytes - 256) {
        const size_t drop = in_len_ / 2;
        std::memmove(in_buf_, in_buf_ + drop, in_len_ - drop);
        in_len_ -= drop;
        ++corrupt_skips_;
      }
      return false;
    }

    if (samples > 0 && info.hz > 0 && (info.channels == 1 || info.channels == 2)) {
      const size_t n = std::min<size_t>(static_cast<size_t>(samples), max_mono_samples);
      if (info.channels == 2) {
        for (size_t i = 0; i < n; ++i) {
          const int32_t l = scratch_pcm_[i * 2];
          const int32_t r = scratch_pcm_[i * 2 + 1];
          mono_out[i] = static_cast<int16_t>((l + r) / 2);
        }
      } else {
        std::memcpy(mono_out, scratch_pcm_, n * sizeof(int16_t));
      }
      out_info.sample_rate = info.hz;
      out_info.channels = info.channels;
      out_info.bitrate_kbps = info.bitrate_kbps;
      out_info.samples_mono = static_cast<int>(n);
      ++frames_decoded_;
      return true;
    }

    // Skipped ID3 tag or corrupt bytes
    ++corrupt_skips_;
  }
  return false;
}

bool is_supported_radio_content_type(const char* content_type) {
  if (!content_type || !content_type[0]) return true;
  std::string lower;
  for (const char* p = content_type; *p && *p != ';'; ++p) {
    if (!std::isspace(static_cast<unsigned char>(*p))) {
      lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(*p))));
    }
  }
  if (lower.empty()) return true;
  if (lower == "audio/mpeg" || lower == "audio/mp3" || lower == "audio/x-mpeg" ||
      lower == "audio/x-mp3" || lower == "application/octet-stream") {
    return true;
  }
  return false;
}

}  // namespace radio
