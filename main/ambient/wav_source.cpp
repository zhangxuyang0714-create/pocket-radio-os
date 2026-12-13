#include "ambient/wav_source.h"

#include <algorithm>
#include <cstring>

namespace ambient {

static uint16_t read_le16(const uint8_t* p) {
  return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

static uint32_t read_le32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) |
         (static_cast<uint32_t>(p[1]) << 8) |
         (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}

WavSource::~WavSource() {
  close();
}

void WavSource::close() {
  if (fp_) {
    fclose(fp_);
    fp_ = nullptr;
  }
  info_ = WavInfo{};
  bytes_per_frame_ = 0;
  cur_frame_ = 0;
  fade_frames_ = 0;
  loop_ = true;
  eof_ = false;
}

bool WavSource::read_raw_chunk(int16_t* mono_dst, uint32_t frames) {
  if (!fp_ || frames == 0) return false;

  constexpr uint32_t kBlock = 256;
  uint8_t raw[kBlock * 4];  // Up to 256 stereo 16-bit frames = 1024 bytes

  uint32_t done = 0;
  while (done < frames) {
    const uint32_t n = std::min(frames - done, kBlock);
    const size_t want_bytes = static_cast<size_t>(n) * bytes_per_frame_;
    if (fread(raw, 1, want_bytes, fp_) != want_bytes) {
      return false;
    }

    if (info_.channels == 1) {
      for (uint32_t i = 0; i < n; ++i) {
        mono_dst[done + i] = static_cast<int16_t>(read_le16(&raw[i * 2]));
      }
    } else {
      for (uint32_t i = 0; i < n; ++i) {
        const int32_t l = static_cast<int16_t>(read_le16(&raw[i * 4]));
        const int32_t r = static_cast<int16_t>(read_le16(&raw[i * 4 + 2]));
        mono_dst[done + i] = static_cast<int16_t>((l + r) / 2);
      }
    }
    done += n;
  }
  return true;
}

WavOpenResult WavSource::open(const char* path, WavInfo& out_info, bool loop) {
  close();
  out_info = WavInfo{};
  loop_ = loop;
  eof_ = false;
  if (!path || !path[0]) return WavOpenResult::FileMissing;

  fp_ = fopen(path, "rb");
  if (!fp_) return WavOpenResult::FileMissing;

  uint8_t riff[12];
  if (fread(riff, 1, sizeof(riff), fp_) != sizeof(riff)) {
    close();
    return WavOpenResult::FormatUnsupported;
  }
  if (memcmp(riff, "RIFF", 4) != 0 || memcmp(riff + 8, "WAVE", 4) != 0) {
    close();
    return WavOpenResult::FormatUnsupported;
  }

  bool has_fmt = false;
  bool has_data = false;
  uint16_t audio_fmt = 0;

  while (true) {
    uint8_t chdr[8];
    const size_t nr = fread(chdr, 1, sizeof(chdr), fp_);
    if (nr == 0) break;
    if (nr != sizeof(chdr)) {
      close();
      return WavOpenResult::FormatUnsupported;
    }

    const uint32_t csize = read_le32(chdr + 4);
    const long payload_pos = ftell(fp_);
    if (payload_pos < 0) {
      close();
      return WavOpenResult::IoError;
    }

    if (memcmp(chdr, "fmt ", 4) == 0) {
      if (csize < 16) {
        close();
        return WavOpenResult::FormatUnsupported;
      }
      uint8_t fbuf[40]{};
      const size_t to_read = std::min<size_t>(csize, sizeof(fbuf));
      if (fread(fbuf, 1, to_read, fp_) != to_read) {
        close();
        return WavOpenResult::IoError;
      }
      audio_fmt = read_le16(fbuf + 0);
      info_.channels = read_le16(fbuf + 2);
      info_.sample_rate = read_le32(fbuf + 4);
      info_.bits_per_sample = read_le16(fbuf + 14);
      if (audio_fmt == 0xFFFE && to_read >= 26) {
        // WAVE_FORMAT_EXTENSIBLE: check SubFormat first 2 bytes == 1 (PCM)
        audio_fmt = read_le16(fbuf + 24);
      }
      has_fmt = true;
    } else if (memcmp(chdr, "data", 4) == 0) {
      info_.data_offset = static_cast<uint32_t>(payload_pos);
      info_.data_bytes = csize;
      has_data = true;
      // If fmt already seen we can stop scanning chunks
      if (has_fmt) break;
    }

    // Advance to next chunk respecting 2-byte word alignment
    const uint32_t padded = csize + (csize & 1u);
    if (fseek(fp_, payload_pos + static_cast<long>(padded), SEEK_SET) != 0) {
      close();
      return WavOpenResult::IoError;
    }
  }

  if (!has_fmt || !has_data || audio_fmt != 1 || info_.bits_per_sample != 16 ||
      (info_.channels != 1 && info_.channels != 2) ||
      info_.sample_rate < 8000 || info_.sample_rate > 48000) {
    close();
    return WavOpenResult::FormatUnsupported;
  }

  bytes_per_frame_ = static_cast<uint32_t>(info_.channels) * 2u;
  info_.total_frames = info_.data_bytes / bytes_per_frame_;
  if (info_.total_frames == 0) {
    close();
    return WavOpenResult::FormatUnsupported;
  }

  if (fseek(fp_, static_cast<long>(info_.data_offset), SEEK_SET) != 0) {
    close();
    return WavOpenResult::IoError;
  }

  // Cache head samples for seamless tail-to-head loop crossfade only when looping
  if (loop_) {
    if (info_.total_frames >= kMaxFadeFrames * 2u) {
      fade_frames_ = kMaxFadeFrames;
    } else if (info_.total_frames >= 8u) {
      fade_frames_ = info_.total_frames / 4u;
    } else {
      fade_frames_ = 0;
    }

    if (fade_frames_ > 0) {
      if (!read_raw_chunk(head_fade_, fade_frames_)) {
        close();
        return WavOpenResult::IoError;
      }
      if (fseek(fp_, static_cast<long>(info_.data_offset), SEEK_SET) != 0) {
        close();
        return WavOpenResult::IoError;
      }
    }
  } else {
    fade_frames_ = 0;
  }

  cur_frame_ = 0;
  out_info = info_;
  return WavOpenResult::Ok;
}

size_t WavSource::read_frames(int16_t* mono_out, size_t max_frames, bool& out_io_error) {
  out_io_error = false;
  if (!fp_ || !mono_out || max_frames == 0 || info_.total_frames == 0) {
    return 0;
  }

  size_t total_out = 0;
  while (total_out < max_frames) {
    const uint32_t rem = info_.total_frames - cur_frame_;
    if (rem == 0) {
      if (!loop_) {
        eof_ = true;
        break;
      }
      // Wrap back to fade_frames_ (already crossfaded with head_fade_ at tail)
      const uint32_t loop_start = fade_frames_;
      const long target = static_cast<long>(info_.data_offset) +
                          static_cast<long>(loop_start) * static_cast<long>(bytes_per_frame_);
      if (fseek(fp_, target, SEEK_SET) != 0) {
        out_io_error = true;
        return total_out;
      }
      cur_frame_ = loop_start;
      continue;
    }

    const uint32_t want = static_cast<uint32_t>(
        std::min<size_t>({max_frames - total_out, static_cast<size_t>(rem), 256u}));
    if (!read_raw_chunk(mono_out + total_out, want)) {
      out_io_error = true;
      return total_out;
    }

    // Apply linear crossfade over the final fade_frames_ samples (loop mode only)
    if (loop_ && fade_frames_ > 0) {
      const uint32_t fade_start = info_.total_frames - fade_frames_;
      if (cur_frame_ + want > fade_start) {
        const uint32_t local_begin = (cur_frame_ < fade_start) ? (fade_start - cur_frame_) : 0u;
        for (uint32_t i = local_begin; i < want; ++i) {
          const uint32_t f_idx = (cur_frame_ + i) - fade_start;
          const int32_t tail_s = mono_out[total_out + i];
          const int32_t head_s = head_fade_[f_idx];
          const int32_t num = static_cast<int32_t>(f_idx + 1u);
          const int32_t den = static_cast<int32_t>(fade_frames_ + 1u);
          mono_out[total_out + i] = static_cast<int16_t>(
              (tail_s * (den - num) + head_s * num) / den);
        }
      }
    }

    cur_frame_ += want;
    total_out += want;
  }

  return total_out;
}

}  // namespace ambient
