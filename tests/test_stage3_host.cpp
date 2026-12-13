#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include "ambient/wav_source.h"
#include "audio/wav_recorder.h"

namespace fs = std::filesystem;

static void test_wav_header_build_and_parse() {
  uint8_t hdr[audio::kWavHeaderBytes];
  const uint32_t data_bytes = 16000u * 2u * 3u;  // 3 seconds mono 16kHz 16-bit
  audio::build_wav_header(hdr, 16000, 1, 16, data_bytes);

  assert(std::memcmp(hdr, "RIFF", 4) == 0);
  assert(std::memcmp(hdr + 8, "WAVE", 4) == 0);
  assert(std::memcmp(hdr + 12, "fmt ", 4) == 0);
  assert(std::memcmp(hdr + 36, "data", 4) == 0);

  audio::WavHeaderInfo info{};
  assert(audio::parse_wav_header(hdr, info));
  assert(info.sample_rate == 16000);
  assert(info.channels == 1);
  assert(info.bits_per_sample == 16);
  assert(info.data_bytes == data_bytes);
  assert(info.riff_size == 36u + data_bytes);

  // Reject corrupt magic
  hdr[0] = 'X';
  assert(!audio::parse_wav_header(hdr, info));

  // Reject invalid sample rate
  audio::build_wav_header(hdr, 4000, 1, 16, 100);
  assert(!audio::parse_wav_header(hdr, info));

  // Reject 8-bit PCM
  audio::build_wav_header(hdr, 16000, 1, 8, 100);
  assert(!audio::parse_wav_header(hdr, info));
}

static void test_ring_buffer_bounds_and_wrap() {
  audio::PcmRingBuffer rb;
  assert(rb.init(1024));
  assert(rb.capacity() == 1024);
  assert(rb.available() == 0);
  assert(rb.free_space() == 1024);

  int16_t in[600];
  int16_t out[600];
  for (int i = 0; i < 600; ++i) in[i] = static_cast<int16_t>(i - 300);

  // Write 600, read 400 -> 200 remaining
  assert(rb.write(in, 600) == 600);
  assert(rb.available() == 600);
  assert(rb.read(out, 400) == 400);
  for (int i = 0; i < 400; ++i) assert(out[i] == in[i]);
  assert(rb.available() == 200);

  // Write 900 -> only 824 fit, overflow increments
  assert(rb.write(in, 600) == 600);
  assert(rb.overflow_count() == 0);
  assert(rb.write(in, 600) == 224);
  assert(rb.overflow_count() == 1);
  assert(rb.available() == 1024);
  assert(rb.free_space() == 0);

  // Drain all 1024 across wrap-around boundary
  int16_t drain[1024];
  assert(rb.read(drain, 1024) == 1024);
  assert(rb.available() == 0);
  // First 200 are in[400..599], next 600 are in[0..599], last 224 are in[0..223]
  for (int i = 0; i < 200; ++i) assert(drain[i] == in[400 + i]);
  for (int i = 0; i < 600; ++i) assert(drain[200 + i] == in[i]);
  for (int i = 0; i < 224; ++i) assert(drain[800 + i] == in[i]);
  rb.release();
}

static void test_writer_chunked_sync_finalize_and_playback() {
  const std::string dir = "tests/build/stage3_rec_basic";
  fs::remove_all(dir);
  fs::create_directories(dir);

  audio::WavRecorderWriter writer;
  assert(writer.begin(dir.c_str(), 1, 16000));
  assert(writer.is_open());
  assert(fs::exists(dir + "/REC_000001.tmp"));
  assert(!fs::exists(dir + "/REC_000001.wav"));

  // Write 1.5 seconds (24000 samples) in 256-sample blocks with mid-stream sync_header()
  constexpr size_t kTotalSamples = 24000;
  std::vector<int16_t> expected(kTotalSamples);
  for (size_t i = 0; i < kTotalSamples; ++i) {
    expected[i] = static_cast<int16_t>(std::lround(10000.0 * std::sin(2.0 * 3.14159265358979 * i / 32.0)));
  }

  size_t pos = 0;
  int blocks = 0;
  while (pos < kTotalSamples) {
    const size_t n = std::min<size_t>(256, kTotalSamples - pos);
    assert(writer.write_pcm(expected.data() + pos, n));
    pos += n;
    ++blocks;
    if (blocks == 30 || blocks == 60) {
      assert(writer.sync_header());
    }
  }
  assert(writer.data_bytes() == kTotalSamples * 2u);
  assert(writer.duration_ms() == 1500u);

  std::string final_path;
  assert(writer.finalize(&final_path));
  assert(!writer.is_open());
  assert(final_path == dir + "/REC_000001.wav");
  assert(fs::exists(final_path));
  assert(!fs::exists(dir + "/REC_000001.tmp"));
  assert(fs::file_size(final_path) == 44u + kTotalSamples * 2u);

  // Read back with non-looping ambient::WavSource and verify exact samples + EOF
  ambient::WavSource ws;
  ambient::WavInfo winfo{};
  assert(ws.open(final_path.c_str(), winfo, false) == ambient::WavOpenResult::Ok);
  assert(winfo.sample_rate == 16000);
  assert(winfo.channels == 1);
  assert(winfo.bits_per_sample == 16);
  assert(winfo.total_frames == kTotalSamples);
  assert(ws.duration_ms() == 1500u);

  std::vector<int16_t> readback;
  int16_t blk[256];
  while (!ws.reached_eof()) {
    bool io_err = false;
    size_t got = ws.read_frames(blk, 256, io_err);
    assert(!io_err);
    readback.insert(readback.end(), blk, blk + got);
  }
  assert(readback.size() == kTotalSamples);
  assert(std::memcmp(readback.data(), expected.data(), kTotalSamples * sizeof(int16_t)) == 0);
  ws.close();

  // Empty recording finalize must clean up and not leave a 0-byte .wav
  assert(writer.begin(dir.c_str(), 2, 16000));
  assert(!writer.finalize(nullptr));
  assert(!fs::exists(dir + "/REC_000002.tmp"));
  assert(!fs::exists(dir + "/REC_000002.wav"));
}

static void test_power_loss_tmp_recovery_edges() {
  const std::string dir = "tests/build/stage3_rec_recover";
  fs::remove_all(dir);
  fs::create_directories(dir);

  // 1. Existing valid REC_000001.wav that must NOT be overwritten
  {
    audio::WavRecorderWriter w;
    assert(w.begin(dir.c_str(), 1, 16000));
    int16_t samples[160]{};
    for (int i = 0; i < 160; ++i) samples[i] = 1234;
    assert(w.write_pcm(samples, 160));
    assert(w.finalize());
  }

  // 2. Odd-byte truncated .tmp (44B placeholder header with data_bytes=0 + 513 bytes of PCM -> 512 aligned)
  {
    std::string p = dir + "/REC_000002.tmp";
    FILE* fp = std::fopen(p.c_str(), "wb");
    assert(fp != nullptr);
    uint8_t hdr[44];
    audio::build_wav_header(hdr, 16000, 1, 16, 0);
    assert(std::fwrite(hdr, 1, 44, fp) == 44);
    std::vector<uint8_t> pcm(513, 0x2A);
    assert(std::fwrite(pcm.data(), 1, pcm.size(), fp) == pcm.size());
    std::fclose(fp);
  }

  // 3. Conflicting REC_000001.tmp when REC_000001.wav already exists -> must allocate new index, keep old #1 intact
  {
    std::string p = dir + "/REC_000001.tmp";
    FILE* fp = std::fopen(p.c_str(), "wb");
    assert(fp != nullptr);
    uint8_t hdr[44];
    audio::build_wav_header(hdr, 16000, 1, 16, 0);
    assert(std::fwrite(hdr, 1, 44, fp) == 44);
    int16_t pcm[320];
    for (int i = 0; i < 320; ++i) pcm[i] = -777;
    assert(std::fwrite(pcm, sizeof(int16_t), 320, fp) == 320);
    std::fclose(fp);
  }

  // 4. Truncated header-only .tmp (44 bytes, 0 PCM) -> skipped_invalid
  {
    std::string p = dir + "/REC_000003.tmp";
    FILE* fp = std::fopen(p.c_str(), "wb");
    uint8_t hdr[44];
    audio::build_wav_header(hdr, 16000, 1, 16, 0);
    assert(std::fwrite(hdr, 1, 44, fp) == 44);
    std::fclose(fp);
  }

  // 5. Corrupt non-WAV .tmp -> skipped_invalid
  {
    std::string p = dir + "/REC_000004.tmp";
    FILE* fp = std::fopen(p.c_str(), "wb");
    const char* junk = "NOT_A_WAV_FILE_AT_ALL_0123456789012345678901234567890123456789";
    assert(std::fwrite(junk, 1, std::strlen(junk), fp) == std::strlen(junk));
    std::fclose(fp);
  }

  const auto rep = audio::recover_temp_recordings(dir.c_str());
  printf("Recovery report: scanned=%d recovered=%d skipped=%d failed=%d\n",
         rep.scanned, rep.recovered, rep.skipped_invalid, rep.failed);
  assert(rep.scanned == 4);
  assert(rep.recovered == 2);
  assert(rep.skipped_invalid == 2);
  assert(rep.failed == 0);

  // Verify REC_000002.wav has exact aligned size 44 + 512 and REC_000002.tmp was removed
  assert(fs::exists(dir + "/REC_000002.wav"));
  assert(!fs::exists(dir + "/REC_000002.tmp"));
  assert(fs::file_size(dir + "/REC_000002.wav") == 44u + 512u);

  // Verify original REC_000001.wav was NOT overwritten (still 160 samples = 320 bytes PCM)
  assert(fs::file_size(dir + "/REC_000001.wav") == 44u + 320u);
  assert(!fs::exists(dir + "/REC_000001.tmp"));

  // Verify conflicting REC_000001.tmp recovered to REC_000005.wav (next after REC_000004.tmp)
  assert(fs::exists(dir + "/REC_000005.wav"));
  assert(fs::file_size(dir + "/REC_000005.wav") == 44u + 640u);

  // List recordings & safety checks
  const auto list = audio::list_recordings(dir.c_str());
  assert(list.size() == 3);
  assert(list[0].filename == "REC_000005.wav");
  assert(list[1].filename == "REC_000002.wav");
  assert(list[2].filename == "REC_000001.wav");
  assert(audio::next_recording_index(dir.c_str()) == 6u);

  // Path traversal security checks
  assert(!audio::is_safe_recording_name("../REC_000001.wav"));
  assert(!audio::is_safe_recording_name("sub/REC_000001.wav"));
  assert(!audio::is_safe_recording_name("REC_000001.tmp"));
  assert(audio::is_safe_recording_name("REC_000001.wav"));
  assert(!audio::delete_recording(dir.c_str(), "../REC_000001.wav"));
  assert(audio::delete_recording(dir.c_str(), "REC_000002.wav"));
  assert(!fs::exists(dir + "/REC_000002.wav"));
}

int main() {
  test_wav_header_build_and_parse();
  test_ring_buffer_bounds_and_wrap();
  test_writer_chunked_sync_finalize_and_playback();
  test_power_loss_tmp_recovery_edges();
  printf("ALL STAGE 3 HOST UNIT TESTS PASSED!\n");
  return 0;
}
