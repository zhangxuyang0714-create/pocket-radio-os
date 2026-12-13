#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include "ambient/noise_generator.h"
#include "ambient/wav_source.h"

namespace fs = std::filesystem;

static void write_le16(std::vector<uint8_t>& out, uint16_t v) {
  out.push_back(static_cast<uint8_t>(v & 0xFF));
  out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
}

static void write_le32(std::vector<uint8_t>& out, uint32_t v) {
  out.push_back(static_cast<uint8_t>(v & 0xFF));
  out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
  out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
  out.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
}

static std::string make_synthetic_wav(const std::string& path,
                                      uint32_t sample_rate,
                                      uint16_t channels,
                                      uint32_t frames,
                                      bool add_junk_and_list) {
  std::vector<uint8_t> buf;
  buf.insert(buf.end(), {'R', 'I', 'F', 'F'});
  write_le32(buf, 0);  // patched later
  buf.insert(buf.end(), {'W', 'A', 'V', 'E'});

  if (add_junk_and_list) {
    // Odd-sized JUNK chunk (7 bytes + 1 pad byte) to test chunk alignment
    buf.insert(buf.end(), {'J', 'U', 'N', 'K'});
    write_le32(buf, 7);
    for (int i = 0; i < 8; ++i) buf.push_back(0xAA);

    // LIST chunk
    buf.insert(buf.end(), {'L', 'I', 'S', 'T'});
    write_le32(buf, 12);
    buf.insert(buf.end(), {'I', 'N', 'F', 'O', 'I', 'S', 'F', 'T', 0, 0, 0, 0});
  }

  // fmt chunk
  buf.insert(buf.end(), {'f', 'm', 't', ' '});
  write_le32(buf, 16);
  write_le16(buf, 1);  // PCM
  write_le16(buf, channels);
  write_le32(buf, sample_rate);
  write_le32(buf, sample_rate * channels * 2u);
  write_le16(buf, static_cast<uint16_t>(channels * 2u));
  write_le16(buf, 16);

  // data chunk
  buf.insert(buf.end(), {'d', 'a', 't', 'a'});
  const uint32_t data_bytes = frames * channels * 2u;
  write_le32(buf, data_bytes);
  for (uint32_t i = 0; i < frames; ++i) {
    // Smooth periodic sine (period = 32 frames)
    const double ang = 2.0 * 3.14159265358979323846 * static_cast<double>(i % 32u) / 32.0;
    const int16_t s = static_cast<int16_t>(std::lround(12000.0 * std::sin(ang)));
    if (channels == 1) {
      write_le16(buf, static_cast<uint16_t>(s));
    } else {
      write_le16(buf, static_cast<uint16_t>(s));
      write_le16(buf, static_cast<uint16_t>(s));
    }
  }

  const uint32_t riff_sz = static_cast<uint32_t>(buf.size() - 8u);
  buf[4] = static_cast<uint8_t>(riff_sz & 0xFF);
  buf[5] = static_cast<uint8_t>((riff_sz >> 8) & 0xFF);
  buf[6] = static_cast<uint8_t>((riff_sz >> 16) & 0xFF);
  buf[7] = static_cast<uint8_t>((riff_sz >> 24) & 0xFF);

  FILE* f = fopen(path.c_str(), "wb");
  assert(f != nullptr);
  assert(fwrite(buf.data(), 1, buf.size(), f) == buf.size());
  fclose(f);
  return path;
}

static void test_wav_parser_and_loop() {
  fs::create_directories("tests/build");

  // 1. Missing file
  {
    ambient::WavSource ws;
    ambient::WavInfo info{};
    assert(ws.open("tests/build/does_not_exist.wav", info) == ambient::WavOpenResult::FileMissing);
  }

  // 2. Stereo 22050 Hz WAV with odd JUNK + LIST chunks and loop boundary crossfade
  {
    const std::string p = make_synthetic_wav("tests/build/test_stereo.wav", 22050, 2, 1024, true);
    ambient::WavSource ws;
    ambient::WavInfo info{};
    assert(ws.open(p.c_str(), info) == ambient::WavOpenResult::Ok);
    assert(info.sample_rate == 22050);
    assert(info.channels == 2);
    assert(info.bits_per_sample == 16);
    assert(info.total_frames == 1024);
    assert(ws.fade_frames() == ambient::WavSource::kMaxFadeFrames);

    // Stream > 3x total frames in 256-frame blocks to exercise multiple loop wraps
    int16_t block[256];
    int16_t prev = 0;
    bool have_prev = false;
    int max_step = 0;
    for (int b = 0; b < 14; ++b) {
      bool io_err = false;
      size_t n = ws.read_frames(block, 256, io_err);
      assert(!io_err);
      assert(n == 256);
      for (size_t i = 0; i < n; ++i) {
        if (have_prev) {
          int diff = std::abs(static_cast<int>(block[i]) - static_cast<int>(prev));
          if (diff > max_step) max_step = diff;
        }
        prev = block[i];
        have_prev = true;
      }
    }
    // 12000 * 2*pi/32 ~= 2356 max step per sample; no glitch jump at loop wrap
    assert(max_step < 3000);
    ws.close();
  }

  // 3. Validate real CC0 WAV files in sd_payload/pocketradio/ambient/*.wav if present
  const fs::path amb_dir("sd_payload/pocketradio/ambient");
  if (fs::exists(amb_dir)) {
    int real_count = 0;
    for (const auto& ent : fs::directory_iterator(amb_dir)) {
      if (ent.path().extension() == ".wav") {
        ambient::WavSource ws;
        ambient::WavInfo info{};
        auto r = ws.open(ent.path().c_str(), info);
        assert(r == ambient::WavOpenResult::Ok);
        assert(info.sample_rate == 16000);
        assert(info.channels == 1);
        assert(info.bits_per_sample == 16);
        assert(info.total_frames > 16000);

        int16_t block[256];
        bool io_err = false;
        assert(ws.read_frames(block, 256, io_err) == 256 && !io_err);
        ws.close();
        ++real_count;
      }
    }
    if (real_count == 0) {
      printf("NOT_VERIFIED: 0 real ambient WAV files present in %s (synthetic WAV decode tested separately; real ambient WAV assets pending)\n", amb_dir.c_str());
    } else {
      printf("Verified %d real WAV files in %s\n", real_count, amb_dir.c_str());
    }
  }
}

static void test_noise_generators() {
  constexpr size_t kTotalSamples = 16000u * 60u;
  constexpr size_t kBlock = 256u;
  const ambient::NoiseType types[3] = {
      ambient::NoiseType::White,
      ambient::NoiseType::Pink,
      ambient::NoiseType::Brown,
  };
  const char* names[3] = {"white", "pink", "brown"};

  for (int t = 0; t < 3; ++t) {
    ambient::NoiseGenerator gen;
    gen.reset(types[t], 0x13579BDFu + static_cast<uint32_t>(t));

    int16_t buf[kBlock];
    double sum = 0.0;
    double sum_sq = 0.0;
    int16_t min_v = 32767;
    int16_t max_v = -32768;

    size_t done = 0;
    while (done < kTotalSamples) {
      size_t n = std::min(kBlock, kTotalSamples - done);
      gen.generate(buf, n);
      for (size_t i = 0; i < n; ++i) {
        const double v = static_cast<double>(buf[i]);
        assert(std::isfinite(v));
        sum += v;
        sum_sq += v * v;
        if (buf[i] < min_v) min_v = buf[i];
        if (buf[i] > max_v) max_v = buf[i];
      }
      done += n;
    }

    const double mean = sum / static_cast<double>(kTotalSamples);
    const double rms = std::sqrt(sum_sq / static_cast<double>(kTotalSamples));
    printf("Noise %-5s: mean=%.2f rms=%.2f min=%d max=%d\n", names[t], mean, rms, min_v, max_v);

    assert(std::fabs(mean) < 80.0);  // DC offset near 0
    assert(rms > 500.0);             // Non-zero energy
    assert(min_v > -32768 && max_v < 32767);
  }
}

int main() {
  test_wav_parser_and_loop();
  test_noise_generators();
  printf("ALL STAGE 2 HOST UNIT TESTS PASSED!\n");
  return 0;
}
