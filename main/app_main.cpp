#include <M5Unified.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include "ambient/ambient_library.h"
#include "audio/audio_engine.h"
#include "audio/wav_recorder.h"
#include "driver/usb_serial_jtag.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board/board.h"
#include "board/tca8418_keys.h"
#include "input/key_router.h"
#include "net/wifi_manager.h"
#include "power/power_manager.h"
#include "radio/station_store.h"
#include "synth/preset_store.h"
#include "state/app_state.h"
#include "storage/sd_manager.h"
#include "ui/ui_manager.h"

static const char* TAG = "app_main";

static int64_t now_ms() {
  return esp_timer_get_time() / 1000;
}

static void serial_ls_recursive(const char* dir_path, int depth, int& count) {
  if (depth > 3 || count >= 64) return;
  DIR* dir = opendir(dir_path);
  if (!dir) return;

  struct dirent* ent = nullptr;
  char child[300];
  while ((ent = readdir(dir)) != nullptr && count < 64) {
    if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
      continue;
    }
    snprintf(child, sizeof(child), "%s/%s", dir_path, ent->d_name);
    struct stat st{};
    unsigned long long sz = 0;
    bool is_dir = false;
    if (stat(child, &st) == 0) {
      is_dir = S_ISDIR(st.st_mode);
      if (!is_dir && st.st_size > 0) {
        sz = static_cast<unsigned long long>(st.st_size);
      }
    }
    printf("@SD_LS %s %llu\n", child, sz);
    ++count;
    if (is_dir && depth < 3 && count < 64) {
      serial_ls_recursive(child, depth + 1, count);
    }
  }
  closedir(dir);
}

struct PutSession {
  bool active = false;
  FILE* fp = nullptr;
  std::string tmp_path;
  std::string final_path;
  size_t expected_size = 0;
  size_t written = 0;
  uint32_t crc32 = 0;
};
static PutSession s_put{};

static uint32_t crc32_update(uint32_t crc, const uint8_t* data, size_t len) {
  crc = ~crc;
  for (size_t i = 0; i < len; ++i) {
    crc ^= data[i];
    for (int b = 0; b < 8; ++b) {
      crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
    }
  }
  return ~crc;
}

static bool is_safe_put_rel(const char* p) {
  if (!p || !p[0] || strlen(p) > 180) return false;
  if (p[0] == '/' || p[0] == '\\') return false;
  if (strchr(p, ':') != nullptr || strchr(p, '\\') != nullptr) return false;
  if (strstr(p, "..") != nullptr) return false;
  return true;
}

static void ensure_parent_dirs(const std::string& full_path) {
  for (size_t i = 1; i < full_path.size(); ++i) {
    if (full_path[i] == '/') {
      std::string sub = full_path.substr(0, i);
      struct stat st{};
      if (stat(sub.c_str(), &st) != 0) {
        mkdir(sub.c_str(), 0775);
      }
    }
  }
}

static void abort_put_session() {
  if (s_put.fp) {
    fclose(s_put.fp);
    s_put.fp = nullptr;
  }
  if (!s_put.tmp_path.empty()) {
    unlink(s_put.tmp_path.c_str());
  }
  s_put = PutSession{};
}

static int b64_val(char c) {
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  if (c == '+') return 62;
  if (c == '/') return 63;
  return -1;
}

static bool decode_b64(const char* src, uint8_t* dst, size_t max_dst, size_t& out_len) {
  out_len = 0;
  size_t len = strlen(src);
  if (len == 0 || (len % 4) != 0) return false;
  for (size_t i = 0; i < len; i += 4) {
    int v0 = b64_val(src[i]);
    int v1 = b64_val(src[i + 1]);
    int v2 = (src[i + 2] == '=') ? -2 : b64_val(src[i + 2]);
    int v3 = (src[i + 3] == '=') ? -2 : b64_val(src[i + 3]);
    if (v0 < 0 || v1 < 0 || v2 == -1 || v3 == -1) return false;
    if (v2 == -2 && v3 != -2) return false;
    if ((v2 == -2 || v3 == -2) && (i + 4 != len)) return false;

    if (out_len >= max_dst) return false;
    dst[out_len++] = static_cast<uint8_t>((v0 << 2) | (v1 >> 4));
    if (v2 >= 0) {
      if (out_len >= max_dst) return false;
      dst[out_len++] = static_cast<uint8_t>(((v1 & 0x0F) << 4) | (v2 >> 2));
      if (v3 >= 0) {
        if (out_len >= max_dst) return false;
        dst[out_len++] = static_cast<uint8_t>(((v2 & 0x03) << 6) | v3);
      }
    }
  }
  return true;
}

static void on_raw_key(const keys::RawKeyEvent& ev);

static void handle_serial_cmd(const char* cmd) {
  if (!cmd || !cmd[0]) return;

  if (strcmp(cmd, "pr_status") == 0) {
    const auto bat = board::read_battery();
    const auto wsnap = net::snapshot();
    const auto& sdi = sd::info();
    const esp_app_desc_t* desc = esp_app_get_description();
    char sha_short[17]{};
    if (desc) {
      for (int i = 0; i < 8; ++i) {
        snprintf(sha_short + i * 2, 3, "%02x", desc->app_elf_sha256[i]);
      }
    } else {
      snprintf(sha_short, sizeof(sha_short), "-");
    }
    printf("@STATUS display=%dx%d rot=%d usb=%d bat_valid=%d bat_mv=%ld bat_pct=%ld bat_chg=%d wifi=%d sd=%d heap_free=%u heap_largest=%u heap_min=%u fw_ver=%s app_sha=%s\n",
           static_cast<int>(M5.Display.width()),
           static_cast<int>(M5.Display.height()),
           static_cast<int>(M5.Display.getRotation()),
           bat.usb_connected ? 1 : 0,
           bat.valid ? 1 : 0,
           static_cast<long>(bat.voltage_mv),
           static_cast<long>(bat.level_pct),
           board::is_effective_charging(bat) ? 1 : 0,
           static_cast<int>(wsnap.status),
           static_cast<int>(sdi.status),
           static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
           static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)),
           static_cast<unsigned>(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL)),
           (desc && desc->version[0]) ? desc->version : "-",
           sha_short);
    fflush(stdout);
  } else if (strcmp(cmd, "pr_sd_info") == 0) {
    const auto& sdi = sd::info();
    printf("@SD_INFO status=%d detected=%d sdhc=%d cid=%s phys_bytes=%llu fs_type=%d total=%llu used=%llu free=%llu\n",
           static_cast<int>(sdi.status),
           sdi.card_detected ? 1 : 0,
           sdi.is_sdhc ? 1 : 0,
           sdi.cid_name[0] ? sdi.cid_name : "-",
           static_cast<unsigned long long>(sdi.phys_bytes),
           static_cast<int>(sdi.fs_type),
           static_cast<unsigned long long>(sdi.fs_total_bytes),
           static_cast<unsigned long long>(sdi.fs_used_bytes),
           static_cast<unsigned long long>(sdi.fs_free_bytes));
    fflush(stdout);
  } else if (strcmp(cmd, "pr_sd_ls") == 0) {
    int count = 0;
    if (sd::is_mounted()) {
      serial_ls_recursive("/sd", 1, count);
    }
    printf("@SD_LS_END\n");
    fflush(stdout);
  } else if (strcmp(cmd, "pr_sd_check") == 0) {
    const auto rep = sd::run_storage_check();
    printf("@SD_CHECK ok=%d rw_ok=%d dirs=%d files=%d wavs=%d jsons=%d\n",
           rep.ok ? 1 : 0,
           rep.rw_ok ? 1 : 0,
           rep.dir_count,
           rep.file_count,
           rep.wav_count,
           rep.json_count);
    fflush(stdout);
  } else if (strcmp(cmd, "pr_sd_format_dedicated_2gb") == 0) {
    if (audio::AudioEngine::has_live_rec_zombie()) {
      printf("@SD_FORMAT_REFUSED rec_writer_busy\n");
      fflush(stdout);
      return;
    }
    const auto& sdi = sd::info();
    if (!sdi.card_detected ||
        sdi.phys_bytes < 1500000000ULL ||
        sdi.phys_bytes > 2300000000ULL) {
      printf("@SD_FORMAT_REFUSED\n");
      fflush(stdout);
      return;
    }
    std::string detail;
    const bool ok = sd::initialize_dedicated_card(detail);
    ui::mark_dirty(true);
    const auto& nsdi = sd::info();
    const auto& st = state::get();
    printf("@SD_FORMAT_DONE ok=%d fs_type=%d phys=%llu total=%llu used=%llu free=%llu stations=%d ambient=%d presets=%d\n",
           ok ? 1 : 0,
           static_cast<int>(nsdi.fs_type),
           static_cast<unsigned long long>(nsdi.phys_bytes),
           static_cast<unsigned long long>(nsdi.fs_total_bytes),
           static_cast<unsigned long long>(nsdi.fs_used_bytes),
           static_cast<unsigned long long>(nsdi.fs_free_bytes),
           st.sd_stations_count,
           st.sd_ambient_count,
           st.sd_presets_count);
    fflush(stdout);
  } else if (strcmp(cmd, "pr_reboot") == 0) {
    abort_put_session();
    if (!audio::AudioEngine::stop_and_wait_idle(3500) ||
        audio::AudioEngine::has_live_rec_zombie()) {
      printf("@REBOOT_ERR rec_writer_busy\n");
      fflush(stdout);
      return;
    }
    power::flush_settings_if_due(now_ms(), true);
    if (!sd::unmount()) {
      printf("@REBOOT_ERR sd_unmount_blocked\n");
      fflush(stdout);
      return;
    }
    vTaskDelay(pdMS_TO_TICKS(50));
    esp_restart();
  } else if (strncmp(cmd, "pr_audio_play ", 14) == 0) {
    int id = atoi(cmd + 14);
    if (id >= 1 && id <= 9) {
      audio::AudioEngine::start_ambient(id);
      power::on_playback_started();
      ui::mark_dirty(true);
      printf("@AUDIO_PLAY id=%d\n", id);
    } else {
      printf("@AUDIO_ERR invalid_id\n");
    }
    fflush(stdout);
  } else if (strcmp(cmd, "pr_audio_pause") == 0) {
    audio::AudioEngine::toggle_pause();
    ui::mark_dirty(true);
    printf("@AUDIO_PAUSE\n");
    fflush(stdout);
  } else if (strcmp(cmd, "pr_audio_stop") == 0) {
    audio::AudioEngine::stop();
    power::on_playback_stopped();
    ui::mark_dirty(true);
    printf("@AUDIO_STOP\n");
    fflush(stdout);
  } else if (strcmp(cmd, "pr_audio_status") == 0) {
    const auto ast = audio::AudioEngine::status();
    printf("@AUDIO_STATUS state=%d id=%d req_id=%d rate=%lu vol=%u underrun=%lu elapsed_ms=%llu stack_hwm=%lu heap_free=%u heap_largest=%u\n",
           static_cast<int>(ast.state),
           ast.active_ambient_id,
           ast.requested_ambient_id,
           static_cast<unsigned long>(ast.sample_rate),
           static_cast<unsigned>(state::get().volume_pct),
           static_cast<unsigned long>(ast.underrun_count),
           static_cast<unsigned long long>(ast.elapsed_ms),
           static_cast<unsigned long>(ast.stack_hwm),
           static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
           static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
    fflush(stdout);
  } else if (strcmp(cmd, "pr_codec_regs") == 0) {
    static constexpr uint8_t kEs8311Addr = 0x18;
    static constexpr uint32_t kFreq = 100000;
    board::i2c_lock();
    const uint8_t r00 = M5.In_I2C.readRegister8(kEs8311Addr, 0x00, kFreq);
    const uint8_t r01 = M5.In_I2C.readRegister8(kEs8311Addr, 0x01, kFreq);
    const uint8_t r02 = M5.In_I2C.readRegister8(kEs8311Addr, 0x02, kFreq);
    const uint8_t r09 = M5.In_I2C.readRegister8(kEs8311Addr, 0x09, kFreq);
    const uint8_t r0d = M5.In_I2C.readRegister8(kEs8311Addr, 0x0D, kFreq);
    const uint8_t r0e = M5.In_I2C.readRegister8(kEs8311Addr, 0x0E, kFreq);
    const uint8_t r12 = M5.In_I2C.readRegister8(kEs8311Addr, 0x12, kFreq);
    const uint8_t r13 = M5.In_I2C.readRegister8(kEs8311Addr, 0x13, kFreq);
    const uint8_t r31 = M5.In_I2C.readRegister8(kEs8311Addr, 0x31, kFreq);
    const uint8_t r32 = M5.In_I2C.readRegister8(kEs8311Addr, 0x32, kFreq);
    const uint8_t r37 = M5.In_I2C.readRegister8(kEs8311Addr, 0x37, kFreq);
    const uint8_t r0a = M5.In_I2C.readRegister8(kEs8311Addr, 0x0A, kFreq);
    const uint8_t r14 = M5.In_I2C.readRegister8(kEs8311Addr, 0x14, kFreq);
    const uint8_t r17 = M5.In_I2C.readRegister8(kEs8311Addr, 0x17, kFreq);
    const uint8_t r1c = M5.In_I2C.readRegister8(kEs8311Addr, 0x1C, kFreq);
    board::i2c_unlock();
    printf("@CODEC_REGS 00=%02X 01=%02X 02=%02X 09=%02X 0D=%02X 0E=%02X 12=%02X 13=%02X 31=%02X 32=%02X 37=%02X 0A=%02X 14=%02X 17=%02X 1C=%02X\n",
           r00, r01, r02, r09, r0d, r0e, r12, r13, r31, r32, r37, r0a, r14, r17, r1c);
    fflush(stdout);
  } else if (strcmp(cmd, "pr_rec_start") == 0) {
    const bool ok = audio::AudioEngine::start_record();
    ui::mark_dirty(true);
    printf("@REC_START ok=%d\n", ok ? 1 : 0);
    fflush(stdout);
  } else if (strcmp(cmd, "pr_rec_pause") == 0) {
    audio::AudioEngine::toggle_pause();
    ui::mark_dirty(true);
    printf("@REC_PAUSE\n");
    fflush(stdout);
  } else if (strcmp(cmd, "pr_rec_stop") == 0) {
    audio::AudioEngine::stop_record();
    ui::mark_dirty(true);
    printf("@REC_STOP\n");
    fflush(stdout);
  } else if (strcmp(cmd, "pr_rec_ls") == 0) {
    const auto list = sd::is_mounted() ? audio::list_recordings(audio::kRecordingsDir)
                                       : std::vector<audio::RecordingEntry>{};
    for (const auto& e : list) {
      printf("@REC_LS %s %lu %lu\n",
             e.filename.c_str(),
             static_cast<unsigned long>(e.size_bytes),
             static_cast<unsigned long>(e.duration_ms));
    }
    printf("@REC_LS_END count=%u\n", static_cast<unsigned>(list.size()));
    fflush(stdout);
  } else if (strncmp(cmd, "pr_rec_play ", 12) == 0) {
    const char* fname = cmd + 12;
    if (audio::AudioEngine::start_record_file_play(fname)) {
      power::on_playback_started();
      ui::mark_dirty(true);
      printf("@REC_PLAY file=%s\n", fname);
    } else {
      printf("@REC_ERR invalid_file\n");
    }
    fflush(stdout);
  } else if (strcmp(cmd, "pr_rec_status") == 0) {
    const auto ast = audio::AudioEngine::status();
    const unsigned free_mb = static_cast<unsigned>(sd::info().fs_free_bytes / (1024ULL * 1024ULL));
    printf("@REC_STATUS state=%d src=%d paused=%d file=%s last=%s elapsed_ms=%llu bytes=%lu peak=%u ovf=%lu free_mb=%u heap_free=%u heap_largest=%u\n",
           static_cast<int>(ast.state),
           static_cast<int>(ast.source_kind),
           ast.record_paused ? 1 : 0,
           ast.active_filename[0] ? ast.active_filename : "-",
           ast.last_saved_filename[0] ? ast.last_saved_filename : "-",
           static_cast<unsigned long long>(ast.elapsed_ms),
           static_cast<unsigned long>(ast.rec_bytes_written),
           static_cast<unsigned>(ast.rec_peak_level),
           static_cast<unsigned long>(ast.rec_overflow_count),
           free_mb,
           static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
           static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
    fflush(stdout);
  } else if (strcmp(cmd, "pr_radio_ls") == 0) {
    for (const auto& s : radio::store().stations()) {
      printf("@RADIO_LS %d %d %.1f %s %s\n", s.id, s.enabled ? 1 : 0,
             static_cast<double>(s.freq_mhz), s.name, s.url[0] ? s.url : "-");
    }
    printf("@RADIO_LS_END count=%u\n", static_cast<unsigned>(radio::store().stations().size()));
    fflush(stdout);
  } else if (strncmp(cmd, "pr_radio_play ", 14) == 0) {
    int id = atoi(cmd + 14);
    const bool ok = audio::AudioEngine::start_radio(id);
    if (ok) power::on_playback_started();
    ui::mark_dirty(true);
    printf("@RADIO_PLAY id=%d ok=%d\n", id, ok ? 1 : 0);
    fflush(stdout);
  } else if (strncmp(cmd, "pr_radio_url ", 13) == 0) {
    const char* url = cmd + 13;
    const bool ok = audio::AudioEngine::start_radio_url(url, "自定义流");
    if (ok) power::on_playback_started();
    ui::mark_dirty(true);
    printf("@RADIO_URL ok=%d url=%s\n", ok ? 1 : 0, url);
    fflush(stdout);
  } else if (strcmp(cmd, "pr_radio_stop") == 0) {
    audio::AudioEngine::stop();
    power::on_playback_stopped();
    ui::mark_dirty(true);
    printf("@RADIO_STOP\n");
    fflush(stdout);
  } else if (strcmp(cmd, "pr_radio_status") == 0) {
    const auto ast = audio::AudioEngine::status();
    printf("@RADIO_STATUS state=%d id=%d req=%d rate=%lu kbps=%u buf=%u reconn=%u title=%s err=%s heap_free=%u heap_largest=%u\n",
           static_cast<int>(ast.state), ast.active_radio_id, ast.requested_radio_id,
           static_cast<unsigned long>(ast.sample_rate),
           static_cast<unsigned>(ast.radio_bitrate_kbps),
           static_cast<unsigned>(ast.radio_buf_pct),
           static_cast<unsigned>(ast.radio_reconnect_count),
           ast.radio_stream_title[0] ? ast.radio_stream_title : "-",
           ast.error_i18n_key ? ast.error_i18n_key : "-",
           static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
           static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
    fflush(stdout);
  } else if (strcmp(cmd, "pr_synth_ls") == 0) {
    for (const auto& pr : synth::store().presets()) {
      printf("@SYNTH_LS %d %s %u %u %u\n", pr.id, pr.name,
             static_cast<unsigned>(pr.layers[0].gain_pct),
             static_cast<unsigned>(pr.layers[1].gain_pct),
             static_cast<unsigned>(pr.layers[2].gain_pct));
    }
    printf("@SYNTH_LS_END count=%u\n", static_cast<unsigned>(synth::store().presets().size()));
    fflush(stdout);
  } else if (strncmp(cmd, "pr_synth_play ", 14) == 0) {
    int id = atoi(cmd + 14);
    const bool ok = audio::AudioEngine::start_synth(id);
    if (ok) power::on_playback_started();
    ui::mark_dirty(true);
    printf("@SYNTH_PLAY id=%d ok=%d\n", id, ok ? 1 : 0);
    fflush(stdout);
  } else if (strncmp(cmd, "pr_synth_gain ", 14) == 0) {
    int tr = 0, pct = 0;
    if (sscanf(cmd + 14, "%d %d", &tr, &pct) == 2) {
      audio::AudioEngine::set_synth_track_gain(tr, static_cast<uint8_t>(pct));
      ui::mark_dirty(true);
      printf("@SYNTH_GAIN track=%d pct=%d\n", tr, pct);
    } else {
      printf("@SYNTH_ERR bad_args\n");
    }
    fflush(stdout);
  } else if (strcmp(cmd, "pr_synth_stop") == 0) {
    audio::AudioEngine::stop();
    power::on_playback_stopped();
    ui::mark_dirty(true);
    printf("@SYNTH_STOP\n");
    fflush(stdout);
  } else if (strcmp(cmd, "pr_synth_status") == 0) {
    const auto ast = audio::AudioEngine::status();
    printf("@SYNTH_STATUS state=%d preset=%d g0=%u g1=%u g2=%u rate=%lu elapsed_ms=%llu heap_free=%u heap_largest=%u\n",
           static_cast<int>(ast.state), ast.active_synth_preset_id,
           static_cast<unsigned>(ast.synth_gains[0]),
           static_cast<unsigned>(ast.synth_gains[1]),
           static_cast<unsigned>(ast.synth_gains[2]),
           static_cast<unsigned long>(ast.sample_rate),
           static_cast<unsigned long long>(ast.elapsed_ms),
           static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
           static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
    fflush(stdout);
  } else if (strncmp(cmd, "pr_put_begin ", 13) == 0) {
    const char* arg = cmd + 13;
    const char* sp = strchr(arg, ' ');
    if (!sp) {
      printf("@PUT_ERR bad_args\n");
      fflush(stdout);
      return;
    }
    std::string rel(arg, static_cast<size_t>(sp - arg));
    unsigned long long total_sz = strtoull(sp + 1, nullptr, 10);
    if (!sd::is_mounted()) {
      printf("@PUT_ERR sd_unmounted\n");
      fflush(stdout);
      return;
    }
    if (!is_safe_put_rel(rel.c_str()) || total_sz == 0 || total_sz > 16777216ULL) {
      printf("@PUT_ERR unsafe_or_size\n");
      fflush(stdout);
      return;
    }
    abort_put_session();
    if (!audio::AudioEngine::stop_and_wait_idle(3500) ||
        audio::AudioEngine::has_live_rec_zombie()) {
      printf("@PUT_ERR audio_busy\n");
      fflush(stdout);
      return;
    }
    s_put.final_path = std::string("/sd/pocketradio/") + rel;
    s_put.tmp_path = s_put.final_path + ".tmp";
    ensure_parent_dirs(s_put.tmp_path);
    s_put.fp = fopen(s_put.tmp_path.c_str(), "wb");
    if (!s_put.fp) {
      s_put = PutSession{};
      printf("@PUT_ERR open_fail\n");
      fflush(stdout);
      return;
    }
    s_put.active = true;
    s_put.expected_size = static_cast<size_t>(total_sz);
    s_put.written = 0;
    s_put.crc32 = 0;
    printf("@PUT_ACK 0\n");
    fflush(stdout);
  } else if (strncmp(cmd, "pr_put_b64 ", 11) == 0) {
    if (!s_put.active || !s_put.fp) {
      printf("@PUT_ERR no_session\n");
      fflush(stdout);
      return;
    }
    static uint8_t dec[768];
    size_t dec_len = 0;
    if (!decode_b64(cmd + 11, dec, sizeof(dec), dec_len) ||
        s_put.written + dec_len > s_put.expected_size) {
      abort_put_session();
      printf("@PUT_ERR b64_or_overflow\n");
      fflush(stdout);
      return;
    }
    if (fwrite(dec, 1, dec_len, s_put.fp) != dec_len) {
      abort_put_session();
      printf("@PUT_ERR write_fail\n");
      fflush(stdout);
      return;
    }
    s_put.crc32 = crc32_update(s_put.crc32, dec, dec_len);
    s_put.written += dec_len;
    printf("@PUT_ACK %u\n", static_cast<unsigned>(s_put.written));
    fflush(stdout);
  } else if (strncmp(cmd, "pr_put_end ", 11) == 0) {
    if (!s_put.active || !s_put.fp) {
      printf("@PUT_ERR no_session\n");
      fflush(stdout);
      return;
    }
    char* endp = nullptr;
    unsigned long exp_crc = strtoul(cmd + 11, &endp, 16);
    fflush(s_put.fp);
    fsync(fileno(s_put.fp));
    fclose(s_put.fp);
    s_put.fp = nullptr;
    if (!endp || *endp != '\0' || s_put.written != s_put.expected_size ||
        static_cast<uint32_t>(exp_crc) != s_put.crc32) {
      abort_put_session();
      printf("@PUT_ERR crc_or_size\n");
      fflush(stdout);
      return;
    }
    unlink(s_put.final_path.c_str());
    if (rename(s_put.tmp_path.c_str(), s_put.final_path.c_str()) != 0) {
      abort_put_session();
      printf("@PUT_ERR rename_fail\n");
      fflush(stdout);
      return;
    }
    const size_t done_sz = s_put.written;
    const uint32_t done_crc = s_put.crc32;
    s_put = PutSession{};
    ambient::reload_library();
    sd::refresh_space();
    ui::mark_dirty(true);
    printf("@PUT_DONE size=%u crc32=%08lx\n",
           static_cast<unsigned>(done_sz),
           static_cast<unsigned long>(done_crc));
    fflush(stdout);
  } else if (strcmp(cmd, "pr_ui_status") == 0) {
    char ubuf[192]{};
    ui::format_debug_status(ubuf, sizeof(ubuf));
    printf("@UI_STATUS %s\n", ubuf);
    fflush(stdout);
  } else if (strcmp(cmd, "pr_screen_off") == 0) {
    auto& st = state::get();
    st.screen_on = false;
    st.screen_dimmed = false;
    board::set_screen_power(false, st.brightness_pct);
    printf("@SCREEN_OFF\n");
    fflush(stdout);
  } else if (strcmp(cmd, "pr_imu") == 0) {
    const auto imu = board::read_imu();
    const auto& st = state::get();
    printf("@IMU valid=%d ax=%.3f ay=%.3f az=%.3f gx=%.2f gy=%.2f gz=%.2f temp=%.1f motion=%d screen_on=%d\n",
           imu.valid ? 1 : 0,
           static_cast<double>(imu.ax), static_cast<double>(imu.ay), static_cast<double>(imu.az),
           static_cast<double>(imu.gx), static_cast<double>(imu.gy), static_cast<double>(imu.gz),
           static_cast<double>(imu.temp_c),
           st.motion_wake ? 1 : 0, st.screen_on ? 1 : 0);
    fflush(stdout);
  } else if (strcmp(cmd, "pr_sleep_rem") == 0) {
    const auto& st = state::get();
    printf("@SLEEP_REM rem=%ld sleep_cfg=%u fade_cfg=%u\n",
           static_cast<long>(power::sleep_remaining_sec()),
           static_cast<unsigned>(st.sleep_minutes),
           static_cast<unsigned>(st.fade_out_sec));
    fflush(stdout);
  } else if (strncmp(cmd, "pr_sleep_test ", 14) == 0) {
    int sec = atoi(cmd + 14);
    power::force_sleep_remaining_for_test(sec);
    ui::mark_dirty(true);
    printf("@SLEEP_TEST sec=%d rem=%ld\n", sec, static_cast<long>(power::sleep_remaining_sec()));
    fflush(stdout);
  } else if (strncmp(cmd, "pr_key ", 7) == 0) {
    int r = -1, c = -1, pressed = 1, fn = 0, aa = 0, caps = 0, rep = 0;
    if (sscanf(cmd + 7, "%d %d %d %d %d %d %d", &r, &c, &pressed, &fn, &aa, &caps, &rep) >= 2 &&
        r >= 0 && r < keys::kRows && c >= 0 && c < keys::kCols) {
      keys::RawKeyEvent ev{};
      ev.raw_byte = static_cast<uint8_t>(pressed ? 0x80 : 0x00);
      ev.code = static_cast<uint8_t>((r * keys::kCols) + c + 1);
      ev.row = static_cast<uint8_t>(r);
      ev.col = static_cast<uint8_t>(c);
      ev.pressed = (pressed != 0);
      ev.is_repeat = (rep != 0);
      ev.fn = (fn != 0);
      ev.aa = (aa != 0);
      ev.caps_lock = (caps != 0);
      ev.timestamp_ms = now_ms();
      on_raw_key(ev);
      ui::render_if_needed();
      char ubuf[192]{};
      ui::format_debug_status(ubuf, sizeof(ubuf));
      printf("@KEY_OK %s\n", ubuf);
    } else {
      printf("@KEY_ERR bad_args\n");
    }
    fflush(stdout);
  }
}

static void poll_serial_cmds() {
  static char line_buf[1024];
  static size_t line_len = 0;

  uint8_t ch = 0;
  for (int i = 0; i < 1024; ++i) {
    int n = usb_serial_jtag_read_bytes(&ch, 1, 0);
    if (n <= 0) break;
    if (ch == '\r' || ch == '\n') {
      if (line_len > 0) {
        line_buf[line_len] = '\0';
        handle_serial_cmd(line_buf);
        line_len = 0;
      }
    } else if (ch >= 0x20 && ch < 0x7F) {
      if (line_len + 1 < sizeof(line_buf)) {
        line_buf[line_len++] = static_cast<char>(ch);
      }
    }
  }
}

static void on_raw_key(const keys::RawKeyEvent& ev) {
  ui::on_raw_key_diag(ev);

  auto& st = state::get();
  const bool was_screen_on = st.screen_on;
  const auto routed = input::KeyRouter::route(
      ev, was_screen_on, ui::is_in_help(), ui::is_in_text_input());

  if (ev.pressed) {
    power::on_activity(ev.timestamp_ms);
  }
  ui::dispatch(routed);
  if (ui::is_in_text_input() &&
      ((ev.row == keys::R_FN && ev.col == keys::C_FN) ||
       (ev.row == keys::R_AA && ev.col == keys::C_AA))) {
    ui::mark_dirty(true);
  }
}

extern "C" void app_main(void) {
  board::init();
  state::init();
  power::init();
  keys::begin();

  sd::detect_and_mount();
  int recovered_tmp = 0;
  if (sd::is_mounted()) {
    const auto rrep = audio::recover_temp_recordings(audio::kRecordingsDir);
    recovered_tmp = rrep.recovered;
    if (rrep.scanned > 0) {
      ESP_LOGI(TAG, "Boot .tmp recovery: scanned=%d recovered=%d skipped=%d failed=%d",
               rrep.scanned, rrep.recovered, rrep.skipped_invalid, rrep.failed);
      sd::refresh_space();
    }
    sd::reload_content();
  } else {
    ambient::reload_library();
  }
  radio::reload_from_sd();
  synth::reload_from_sd();

  audio::AudioEngine::init(state::get().volume_pct);
  if (recovered_tmp > 0) {
    audio::AudioEngine::set_boot_recovered_count(recovered_tmp);
  }
  net::init();
  power::sync_wifi_power_policy();
  ui::init();
  ui::render_if_needed();

  board::log_heap_stats("boot");
  ESP_LOGI(TAG, "Stage 6 Pocket Radio OS ready");

  int64_t last_status_ms = 0;
  int64_t last_rssi_ms = 0;
  int64_t last_heap_ms = 0;
  int64_t last_rec_ui_ms = 0;
  net::WifiStatus last_wifi_st = net::snapshot().status;
  bool last_wifi_scan = false;

  while (true) {
    const int64_t t_now = now_ms();

    keys::poll(on_raw_key);
    poll_serial_cmds();

    if (t_now - last_rssi_ms >= 5000) {
      last_rssi_ms = t_now;
      net::refresh_rssi();
    }

    const auto wsnap = net::snapshot();
    if (wsnap.status != last_wifi_st || wsnap.scanning != last_wifi_scan) {
      last_wifi_st = wsnap.status;
      last_wifi_scan = wsnap.scanning;
      if (ui::current_screen() == ui::ScreenId::Wifi ||
          ui::current_screen() == ui::ScreenId::Settings) {
        ui::mark_dirty(true);
      } else {
        ui::mark_status_dirty();
      }
    }

    if (t_now - last_status_ms >= 1000) {
      last_status_ms = t_now;
      ui::mark_status_dirty();
    }

    if (t_now - last_heap_ms >= 10000) {
      last_heap_ms = t_now;
      board::log_heap_stats("10s");
    }

    power::tick(t_now);
    ui::render_if_needed();

    if (t_now - last_rec_ui_ms >= 100) {
      last_rec_ui_ms = t_now;
      if (ui::current_screen() == ui::ScreenId::Recorder) {
        ui::recorder_refresh_live_region();
      } else if (ui::current_screen() == ui::ScreenId::Battery) {
        ui::battery_refresh_live_region(t_now);
      }
    }

    vTaskDelay(pdMS_TO_TICKS(5));
  }
}
