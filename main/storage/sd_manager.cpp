#include "storage/sd_manager.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include "ambient/ambient_library.h"
#include "radio/station_store.h"
#include "synth/preset_store.h"
#include "audio/audio_engine.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "audio/audio_engine.h"
#include "cJSON.h"
#include "diskio_impl.h"
#include "diskio_sdmmc.h"
#include "driver/sdspi_host.h"
#include "driver/spi_common.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "ff.h"
#include "power/power_manager.h"
#include "sdmmc_cmd.h"
#include "state/app_state.h"
#include "ui/i18n_zh.h"

namespace sd {

static const char* TAG = "sd_mgr";

static constexpr gpio_num_t kPinMosi = GPIO_NUM_14;
static constexpr gpio_num_t kPinMiso = GPIO_NUM_39;
static constexpr gpio_num_t kPinSck = GPIO_NUM_40;
static constexpr gpio_num_t kPinCs = GPIO_NUM_12;
static constexpr spi_host_device_t kSpiHost = SPI2_HOST;
static constexpr int kInitialFreqKhz = 10000;  // Conservative 10 MHz initial speed
static constexpr const char* kMountPoint = "/sd";
static constexpr const char* kRootDir = "/sd/pocketradio";
static constexpr size_t kMaxJsonBytes = 32768;

static bool s_bus_ready = false;
static SemaphoreHandle_t s_sd_mtx = nullptr;

static void sd_lock() {
  if (!s_sd_mtx) s_sd_mtx = xSemaphoreCreateMutex();
  if (s_sd_mtx) xSemaphoreTake(s_sd_mtx, portMAX_DELAY);
}
static void sd_unlock() {
  if (s_sd_mtx) xSemaphoreGive(s_sd_mtx);
}
static sdmmc_card_t* s_card = nullptr;
static SdInfo s_info{};

// Default templates from SPEC_V2 Section 6
static const char* kDefaultStationsJson =
    "{\"version\":1,\"stations\":[\n"
    " {\"id\":1,\"name_zh\":\"动感101\",\"region\":\"上海\",\"frequency_mhz\":101.7,\"band\":\"FM\",\"url\":\"\",\"enabled\":false},\n"
    " {\"id\":2,\"name_zh\":\"经典947\",\"region\":\"上海\",\"frequency_mhz\":94.7,\"band\":\"FM\",\"url\":\"\",\"enabled\":false},\n"
    " {\"id\":3,\"name_zh\":\"爱音乐广播\",\"region\":\"上海\",\"frequency_mhz\":103.7,\"band\":\"FM\",\"url\":\"\",\"enabled\":false},\n"
    " {\"id\":4,\"name_zh\":\"第一财经\",\"region\":\"上海\",\"frequency_mhz\":90.9,\"band\":\"FM\",\"url\":\"\",\"enabled\":false},\n"
    " {\"id\":5,\"name_zh\":\"大阪802\",\"region\":\"大阪\",\"frequency_mhz\":80.2,\"band\":\"FM\",\"url\":\"\",\"enabled\":false},\n"
    " {\"id\":6,\"name_zh\":\"大阪COCOLO\",\"region\":\"大阪\",\"frequency_mhz\":76.5,\"band\":\"FM\",\"url\":\"\",\"enabled\":false},\n"
    " {\"id\":7,\"name_zh\":\"大阪广播\",\"region\":\"大阪\",\"frequency_mhz\":85.1,\"band\":\"FM\",\"url\":\"\",\"enabled\":false}\n"
    "]}\n";

static const char* kDefaultFavoritesJson =
    "{\"version\":1,\"slots\":[1,2,3,4,5,6,7,null,null,null]}\n";

static const char* kDefaultLibraryJson =
    "{\"version\":1,\"sounds\":[\n"
    " {\"id\":1,\"name_zh\":\"夜晚雨声\",\"file\":\"01_rain.wav\",\"icon\":\"rain\",\"loop\":true,\"gain\":0.95},\n"
    " {\"id\":2,\"name_zh\":\"柴火燃烧\",\"file\":\"02_fire.wav\",\"icon\":\"fire\",\"loop\":true,\"gain\":0.85},\n"
    " {\"id\":3,\"name_zh\":\"海浪\",\"file\":\"03_ocean.wav\",\"icon\":\"ocean\",\"loop\":true,\"gain\":0.95},\n"
    " {\"id\":4,\"name_zh\":\"夜间列车\",\"file\":\"04_train.wav\",\"icon\":\"train\",\"loop\":true,\"gain\":0.85},\n"
    " {\"id\":5,\"name_zh\":\"森林\",\"file\":\"05_forest.wav\",\"icon\":\"forest\",\"loop\":true,\"gain\":0.85},\n"
    " {\"id\":6,\"name_zh\":\"风扇\",\"file\":\"06_fan.wav\",\"icon\":\"fan\",\"loop\":true,\"gain\":0.85},\n"
    " {\"id\":7,\"name_zh\":\"白噪音\",\"generator\":\"white_noise\",\"gain\":0.55},\n"
    " {\"id\":8,\"name_zh\":\"粉红噪音\",\"generator\":\"pink_noise\",\"gain\":0.55},\n"
    " {\"id\":9,\"name_zh\":\"棕噪音\",\"generator\":\"brown_noise\",\"gain\":0.55}\n"
    "]}\n";

static const char* kDefaultPresetsJson =
    "{\"version\":1,\"presets\":[\n"
    " {\"id\":1,\"name_zh\":\"雨夜小屋\",\"seed\":2201,\"layers\":[{\"source_id\":1,\"gain\":0.65},{\"generator\":\"brown_noise\",\"gain\":0.20}],\"master_gain\":0.85,\"limiter\":true},\n"
    " {\"id\":2,\"name_zh\":\"深夜列车\",\"seed\":2202,\"layers\":[{\"source_id\":4,\"gain\":0.45},{\"generator\":\"pink_noise\",\"gain\":0.12}],\"master_gain\":0.85,\"limiter\":true}\n"
    "]}\n";

static const char* kDefaultSettingsJson =
    "{\"version\":1,\"brightness_pct\":60,\"dim_after_sec\":60,\"screen_off_after_sec\":120,"
    "\"motion_wake\":true,\"key_wake\":true,\"sleep_minutes\":0,\"fade_out_sec\":10,"
    "\"startup_autoplay\":false,\"volume_pct\":50,\"offline_wifi\":false,\"bluetooth\":false,"
    "\"key_sound\":false,\"rgb_led\":false}\n";

static const char* kDefaultCreditsTxt =
    R"CREDITS(Pocket Radio OS - 第三方资源与许可证声明 (Credits & Licenses)
================================================================

1. 中文字体 (Chinese Bitmap Font Subset)
- 字体名称: Noto Sans CJK SC (NotoSansSC-Regular.otf)
- 来源仓库: https://github.com/notofonts/noto-cjk
- 许可证: SIL Open Font License 1.1 (OFL-1.1)
- 说明: 固件内嵌的 12px / 16px / 20px 简体中文位图子集由 NotoSansSC-Regular.otf 离线栅格化生成。完整许可证文本见仓库 `assets/fonts/LICENSE-OFL.txt`。

2. 环境声音素材 (Ambient Audio Assets, 16000 Hz / 16-bit / Mono PCM WAV)
- 所有外部环境音均遵循 CC0-1.0 (Creative Commons Zero 1.0 Universal Public Domain Dedication)，经 `tools/fetch_ambient_assets.py` 下载校验并转为 `pcm_s16le` 16kHz 单声道循环 WAV（高通去 DC 25Hz、峰值 <= -3 dBFS、50ms 首尾等功率交叉淡化，保留自然动态范围与自然时长）。

[ID 1] 夜晚雨声 (ambient/01_rain.wav)
- 源 ID: rain-soft (Soft rain.WAV by barkenov)
- 类别: 真实录音
- 作者: barkenov
- 源 URL: https://freesound.org/people/barkenov/sounds/640655/
- 下载 URL: https://github.com/DNAABR/ambient-sounds-library/releases/download/v0.1.0-preview/rain-soft.wav
- 许可证: CC0-1.0 (https://creativecommons.org/publicdomain/zero/1.0/)
- 原 SHA256: bfd2eceddd04eeac960c5cdbada2da3b2c880d0382d2165f4fa35796bc173f7d
- 转换后 SHA256: ce04f399dccf228c47077241fb28e64897c1287be5814be335c24e6a61be6daa
- 时长 / 大小: 38.950s / 1,246,444 B

[ID 2] 柴火燃烧 (ambient/02_fire.wav)
- 源 ID: fire-camp
- 类别: 程序合成 (Leminno original procedural sound design)
- 作者: Leminno original procedural sound design
- 源 URL: https://github.com/Leminno-org/ambient-sounds-library/releases/download/v0.4.0-preview/fire-camp.wav
- 下载 URL: https://github.com/Leminno-org/ambient-sounds-library/releases/download/v0.4.0-preview/fire-camp.wav
- 许可证: CC0-1.0 (https://creativecommons.org/publicdomain/zero/1.0/)
- 原 SHA256: 85d9b68b2d4cd981202c781a23d12f1654efa7ddef9a09c4dcfb002735fce58a
- 转换后 SHA256: 2d9c531f2d4d9a35b0875d355854c71e308bba4e877ef43032e777aa09d58b29
- 时长 / 大小: 23.950s / 766,444 B

[ID 3] 海浪 (ambient/03_ocean.wav)
- 源 ID: water-surf
- 类别: 程序合成 (Leminno original procedural sound design)
- 作者: Leminno original procedural sound design
- 源 URL: https://github.com/Leminno-org/ambient-sounds-library/releases/download/v0.4.0-preview/water-surf.wav
- 下载 URL: https://github.com/Leminno-org/ambient-sounds-library/releases/download/v0.4.0-preview/water-surf.wav
- 许可证: CC0-1.0 (https://creativecommons.org/publicdomain/zero/1.0/)
- 原 SHA256: 618d58c9795ba1c443299b9b1adf3e0dd068c8f6c13e7a0bb2ceb5fb262c157a
- 转换后 SHA256: c0c61b2c5b39ef165e0937abc060e68ba8b0953882a784497248768e1d836f1c
- 时长 / 大小: 23.950s / 766,444 B

[ID 4] 夜间列车 (ambient/04_train.wav)
- 源 ID: File:Taiwan_railways_EP727_train_cars_sounds.ogg
- 类别: 真实录音 (截取 30.0s-65.05s 闭门稳定行驶段)
- 作者: Jidanni
- 源 URL: https://commons.wikimedia.org/wiki/File:Taiwan_railways_EP727_train_cars_sounds.ogg
- 下载 URL: https://upload.wikimedia.org/wikipedia/commons/8/83/Taiwan_railways_EP727_train_cars_sounds.ogg
- 许可证: CC0-1.0 (http://creativecommons.org/publicdomain/zero/1.0/deed.en)
- 原 SHA256: 014f05f4424fcaa0c72899e40414d87d39c6fbe85bb79142f6df61548826c172 (Wikimedia SHA1: 56eef1ed1c21721811bfb1494ad58b5f720608cd)
- 转换后 SHA256: 8241e915776c49782e7d9a19467a9faffc59d32f729a9ec16aaf7a3be6064174
- 时长 / 大小: 35.001s / 1,120,090 B

[ID 5] 森林 (ambient/05_forest.wav)
- 源 ID: nature-forest-day (250418_10h28 Gergueil West ORTF by Sadiquecat)
- 类别: 真实录音 (取前 60s 自然循环段)
- 作者: Sadiquecat
- 源 URL: https://freesound.org/people/Sadiquecat/sounds/799439/
- 下载 URL: https://github.com/DNAABR/ambient-sounds-library/releases/download/v0.3.0-preview/nature-forest-day.wav
- 许可证: CC0-1.0 (https://creativecommons.org/publicdomain/zero/1.0/)
- 原 SHA256: 919d755e9a8665c49ea5d2aac479513e49b9562dff35a7c8eb69a4d6d389166f
- 转换后 SHA256: 1e51a4fd5364048d4f80f73e771c37c6827e8814f220fed3042dd645af744cac
- 时长 / 大小: 60.000s / 1,920,044 B

[ID 6] 风扇 (ambient/06_fan.wav)
- 源 ID: home-air-conditioner (ambient low hum (aircon) by TimBahrij)
- 类别: 真实录音
- 作者: TimBahrij
- 源 URL: https://freesound.org/people/TimBahrij/sounds/234918/
- 下载 URL: https://github.com/DNAABR/ambient-sounds-library/releases/download/v0.3.0-preview/home-air-conditioner.wav
- 许可证: CC0-1.0 (https://creativecommons.org/publicdomain/zero/1.0/)
- 原 SHA256: dbdf5a668ae6fff670af45f0e0eda20f55c2b98c95fba5e894fc74743a5f3f2d
- 转换后 SHA256: 2d41f4f5441b1ba99baf46f516325cc1a2a0a642cae778d82d30f6965dca9bb4
- 时长 / 大小: 57.318s / 1,834,220 B

3. 内置算法噪音 (Built-in Procedural Noise)
- white_noise / pink_noise / brown_noise（ID 7–9）由固件端基于有界 PRNG 与实时滤波器生成，不依赖外部音频文件。
)CREDITS";

static FsType map_fs_type(BYTE t) {
  switch (t) {
    case FS_FAT12: return FsType::Fat12;
    case FS_FAT16: return FsType::Fat16;
    case FS_FAT32: return FsType::Fat32;
    case FS_EXFAT: return FsType::ExFat;
    default: return FsType::Unknown;
  }
}

static bool probe_raw_card(SdInfo& out, sdmmc_card_t* out_card, int* out_slot_handle) {
  sdmmc_host_t host = SDSPI_HOST_DEFAULT();
  host.slot = kSpiHost;
  host.max_freq_khz = kInitialFreqKhz;

  sdspi_device_config_t dev = SDSPI_DEVICE_CONFIG_DEFAULT();
  dev.gpio_cs = kPinCs;
  dev.host_id = kSpiHost;

  int handle = -1;
  esp_err_t err = sdspi_host_init_device(&dev, &handle);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "sdspi_host_init_device failed: %s", esp_err_to_name(err));
    out.status = MountStatus::CommFailed;
    return false;
  }

  host.slot = handle;
  memset(out_card, 0, sizeof(*out_card));
  err = sdmmc_card_init(&host, out_card);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "sdmmc_card_init failed: %s", esp_err_to_name(err));
    sdspi_host_remove_device(handle);
    out.card_detected = false;
    out.status = (err == ESP_ERR_TIMEOUT) ? MountStatus::NoCard : MountStatus::CommFailed;
    return false;
  }

  out.card_detected = true;
  out.is_sdhc = (out_card->ocr & (1 << 30)) != 0;
  memcpy(out.cid_name, out_card->cid.name, sizeof(out_card->cid.name));
  out.cid_name[sizeof(out.cid_name) - 1] = '\0';
  out.phys_bytes = static_cast<uint64_t>(out_card->csd.capacity) *
                   static_cast<uint64_t>(out_card->csd.sector_size);
  out.max_freq_khz = out_card->max_freq_khz;

  if (out_slot_handle) {
    *out_slot_handle = handle;
  } else {
    sdspi_host_remove_device(handle);
  }
  return true;
}

bool init_bus() {
  if (s_bus_ready) return true;
  spi_bus_config_t bus{};
  bus.mosi_io_num = kPinMosi;
  bus.miso_io_num = kPinMiso;
  bus.sclk_io_num = kPinSck;
  bus.quadwp_io_num = -1;
  bus.quadhd_io_num = -1;
  bus.max_transfer_sz = 4096;

  esp_err_t ret = spi_bus_initialize(kSpiHost, &bus, SDSPI_DEFAULT_DMA);
  if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
    ESP_LOGE(TAG, "spi_bus_initialize failed: %s", esp_err_to_name(ret));
    return false;
  }
  s_bus_ready = true;
  return true;
}

bool unmount() {
  if (!audio::AudioEngine::stop_and_wait_idle(3500) ||
      audio::AudioEngine::has_live_rec_zombie()) {
    ESP_LOGE(TAG, "Refusing SD unmount: recorder writer task still active or timed out");
    return false;
  }
  sd_lock();
  if (s_card) {
    esp_vfs_fat_sdcard_unmount(kMountPoint, s_card);
    s_card = nullptr;
  }
  s_info.status = MountStatus::Unmounted;
  s_info.fs_type = FsType::None;
  s_info.fs_total_bytes = 0;
  s_info.fs_used_bytes = 0;
  s_info.fs_free_bytes = 0;
  sd_unlock();
  return true;
}

void refresh_space() {
  sd_lock();
  if (s_info.status != MountStatus::Mounted || !s_card) {
    sd_unlock();
    return;
  }
  FATFS* fs = nullptr;
  DWORD fre_clust = 0;
  FRESULT res = f_getfree("0:", &fre_clust, &fs);
  if (res != FR_OK || !fs) {
    ESP_LOGW(TAG, "f_getfree failed (%d)", static_cast<int>(res));
    s_info.status = MountStatus::ReadOnlyOrIoError;
    sd_unlock();
    return;
  }
  s_info.fs_type = map_fs_type(fs->fs_type);
  const uint64_t cluster_bytes = static_cast<uint64_t>(fs->csize) *
                                 static_cast<uint64_t>(s_card->csd.sector_size);
  const uint64_t total_clusters = (fs->n_fatent >= 2) ? static_cast<uint64_t>(fs->n_fatent - 2) : 0;
  s_info.fs_total_bytes = total_clusters * cluster_bytes;
  s_info.fs_free_bytes = static_cast<uint64_t>(fre_clust) * cluster_bytes;
  s_info.fs_used_bytes = (s_info.fs_total_bytes >= s_info.fs_free_bytes)
                             ? (s_info.fs_total_bytes - s_info.fs_free_bytes)
                             : 0;
  sd_unlock();
}

bool detect_and_mount() {
  if (!unmount()) {
    return false;
  }
  s_info = SdInfo{};

  if (!init_bus()) {
    s_info.status = MountStatus::CommFailed;
    return false;
  }

  sdmmc_host_t host = SDSPI_HOST_DEFAULT();
  host.slot = kSpiHost;
  host.max_freq_khz = kInitialFreqKhz;

  sdspi_device_config_t dev = SDSPI_DEVICE_CONFIG_DEFAULT();
  dev.gpio_cs = kPinCs;
  dev.host_id = kSpiHost;

  esp_vfs_fat_mount_config_t mc{};
  mc.format_if_mount_failed = false;  // SPEC_V2: NEVER auto-format on mount
  mc.max_files = 5;
  mc.allocation_unit_size = 0;

  esp_err_t ret = esp_vfs_fat_sdspi_mount(kMountPoint, &host, &dev, &mc, &s_card);
  if (ret == ESP_OK && s_card) {
    s_info.status = MountStatus::Mounted;
    s_info.card_detected = true;
    s_info.is_sdhc = (s_card->ocr & (1 << 30)) != 0;
    memcpy(s_info.cid_name, s_card->cid.name, sizeof(s_card->cid.name));
    s_info.cid_name[sizeof(s_info.cid_name) - 1] = '\0';
    s_info.phys_bytes = static_cast<uint64_t>(s_card->csd.capacity) *
                        static_cast<uint64_t>(s_card->csd.sector_size);
    s_info.max_freq_khz = s_card->max_freq_khz;
    refresh_space();
    ESP_LOGI(TAG, "Mounted %s (%s), phys=%llu B, fs=%d",
             s_info.cid_name, s_info.is_sdhc ? "SDHC" : "SDSC",
             static_cast<unsigned long long>(s_info.phys_bytes),
             static_cast<int>(s_info.fs_type));
    return true;
  }

  s_card = nullptr;
  ESP_LOGW(TAG, "Mount failed (%s), probing raw card", esp_err_to_name(ret));

  // Probe card directly to distinguish NoCard vs CommFailed vs FsUnsupported
  sdmmc_card_t temp_card{};
  if (probe_raw_card(s_info, &temp_card, nullptr)) {
    s_info.status = MountStatus::FsUnsupported;
    ESP_LOGW(TAG, "Raw card detected (%s, %llu B), filesystem unsupported or unformatted",
             s_info.cid_name, static_cast<unsigned long long>(s_info.phys_bytes));
  }
  return false;
}

const SdInfo& info() {
  return s_info;
}

bool is_mounted() {
  return s_info.status == MountStatus::Mounted && s_card != nullptr;
}

static bool ends_with_ci(const char* name, const char* suffix) {
  size_t nl = strlen(name);
  size_t sl = strlen(suffix);
  if (nl < sl) return false;
  return strcasecmp(name + nl - sl, suffix) == 0;
}

static void count_dir_recursive(const char* path, int depth, CheckReport& rep) {
  if (depth > 3) return;
  DIR* dir = opendir(path);
  if (!dir) return;
  struct dirent* ent = nullptr;
  while ((ent = readdir(dir)) != nullptr) {
    if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
    char child[280];
    snprintf(child, sizeof(child), "%s/%s", path, ent->d_name);
    struct stat st{};
    if (stat(child, &st) == 0 && S_ISDIR(st.st_mode)) {
      ++rep.dir_count;
      count_dir_recursive(child, depth + 1, rep);
    } else {
      ++rep.file_count;
      if (ends_with_ci(ent->d_name, ".wav")) ++rep.wav_count;
      if (ends_with_ci(ent->d_name, ".json")) ++rep.json_count;
    }
  }
  closedir(dir);
}

static bool test_rw_temp_file(const char* dir_path) {
  char tmp_path[128];
  snprintf(tmp_path, sizeof(tmp_path), "%s/.rw_check.tmp", dir_path);

  static const char kPattern[] = "POCKETRADIO_SD_RW_VERIFY_V1_0123456789\n";
  constexpr size_t kLen = sizeof(kPattern) - 1;

  FILE* wf = fopen(tmp_path, "wb");
  if (!wf) {
    ESP_LOGW(TAG, "RW check fopen write failed (%s): errno=%d", tmp_path, errno);
    return false;
  }
  size_t nw = fwrite(kPattern, 1, kLen, wf);
  fflush(wf);
  fsync(fileno(wf));
  fclose(wf);

  if (nw != kLen) {
    unlink(tmp_path);
    return false;
  }

  char rbuf[64]{};
  FILE* rf = fopen(tmp_path, "rb");
  if (!rf) {
    unlink(tmp_path);
    return false;
  }
  size_t nr = fread(rbuf, 1, kLen, rf);
  fclose(rf);
  unlink(tmp_path);

  return (nr == kLen && memcmp(rbuf, kPattern, kLen) == 0);
}

CheckReport run_storage_check() {
  CheckReport rep{};
  if (audio::AudioEngine::has_live_rec_zombie()) {
    rep.ok = false;
    rep.rw_ok = false;
    rep.summary = "rec_writer_busy";
    return rep;
  }
  if (!is_mounted()) {
    return rep;
  }

  refresh_space();
  struct stat st{};
  const char* enum_root = (stat(kRootDir, &st) == 0 && S_ISDIR(st.st_mode)) ? kRootDir : kMountPoint;
  count_dir_recursive(enum_root, 0, rep);

  // Test write/readback/verify/delete under /sd/pocketradio if present, else /sd
  rep.rw_ok = test_rw_temp_file(enum_root);
  if (!rep.rw_ok) {
    s_info.status = MountStatus::ReadOnlyOrIoError;
  }
  rep.ok = rep.rw_ok;

  char buf[96];
  snprintf(buf, sizeof(buf), "%s:%d %s:%d %s:%d %s:%d",
           i18n::sd_stat_dir, rep.dir_count,
           i18n::sd_stat_file, rep.file_count,
           i18n::sd_stat_wav, rep.wav_count,
           i18n::sd_stat_json, rep.json_count);
  rep.summary = buf;
  return rep;
}

static bool is_safe_rel_path(const char* p) {
  if (!p || !p[0]) return false;
  if (p[0] == '/' || p[0] == '\\') return false;
  if (strstr(p, "..") != nullptr) return false;
  return true;
}

static cJSON* read_json_checked(const char* path) {
  struct stat st{};
  if (stat(path, &st) != 0 || st.st_size <= 0 || static_cast<size_t>(st.st_size) > kMaxJsonBytes) {
    return nullptr;
  }
  FILE* f = fopen(path, "rb");
  if (!f) return nullptr;
  char* buf = static_cast<char*>(malloc(static_cast<size_t>(st.st_size) + 1));
  if (!buf) {
    fclose(f);
    return nullptr;
  }
  size_t n = fread(buf, 1, static_cast<size_t>(st.st_size), f);
  fclose(f);
  buf[n] = '\0';

  const char* parse_ptr = buf;
  // Tolerate UTF-8 BOM
  if (n >= 3 && static_cast<uint8_t>(buf[0]) == 0xEF &&
      static_cast<uint8_t>(buf[1]) == 0xBB && static_cast<uint8_t>(buf[2]) == 0xBF) {
    parse_ptr += 3;
  }
  cJSON* root = cJSON_Parse(parse_ptr);
  free(buf);
  if (!root) return nullptr;

  cJSON* ver = cJSON_GetObjectItem(root, "version");
  if (!cJSON_IsNumber(ver) || ver->valueint != 1) {
    cJSON_Delete(root);
    return nullptr;
  }
  return root;
}

ReloadResult reload_content() {
  ReloadResult res{};
  if (!is_mounted()) return res;

  if (cJSON* root = read_json_checked("/sd/pocketradio/radio/stations.json")) {
    cJSON* arr = cJSON_GetObjectItem(root, "stations");
    if (cJSON_IsArray(arr)) {
      int n = cJSON_GetArraySize(arr);
      if (n > 128) n = 128;
      res.stations_count = n;
    }
    cJSON_Delete(root);
  }

  if (cJSON* root = read_json_checked("/sd/pocketradio/ambient/library.json")) {
    cJSON* arr = cJSON_GetObjectItem(root, "sounds");
    if (cJSON_IsArray(arr)) {
      int valid = 0;
      int n = cJSON_GetArraySize(arr);
      for (int i = 0; i < n && i < 128; ++i) {
        cJSON* item = cJSON_GetArrayItem(arr, i);
        cJSON* file = cJSON_GetObjectItem(item, "file");
        if (file && cJSON_IsString(file) && !is_safe_rel_path(file->valuestring)) {
          continue;
        }
        ++valid;
      }
      res.ambient_count = valid;
    }
    cJSON_Delete(root);
  }

  if (cJSON* root = read_json_checked("/sd/pocketradio/synth/presets.json")) {
    cJSON* arr = cJSON_GetObjectItem(root, "presets");
    if (cJSON_IsArray(arr)) {
      int n = cJSON_GetArraySize(arr);
      if (n > 128) n = 128;
      res.presets_count = n;
    }
    cJSON_Delete(root);
  }

  cJSON* settings_root = read_json_checked("/sd/pocketradio/config/settings.json");
  if (!settings_root) {
    // Recover from .bak if main settings.json was corrupted
    settings_root = read_json_checked("/sd/pocketradio/config/settings.json.bak");
    if (settings_root) {
      ESP_LOGW(TAG, "Recovered settings.json from .bak");
      unlink("/sd/pocketradio/config/settings.json");
      rename("/sd/pocketradio/config/settings.json.bak", "/sd/pocketradio/config/settings.json");
    }
  }
  if (settings_root) {
    auto& st = state::get();
    if (cJSON* v = cJSON_GetObjectItem(settings_root, "brightness_pct"); cJSON_IsNumber(v)) {
      if (v->valueint >= 10 && v->valueint <= 100) {
        st.brightness_pct = static_cast<uint8_t>(v->valueint);
        board::set_backlight_pct(st.brightness_pct);
      }
    }
    if (cJSON* v = cJSON_GetObjectItem(settings_root, "screen_off_after_sec"); cJSON_IsNumber(v)) {
      if (v->valueint >= 0 && v->valueint <= 3600) {
        st.screen_off_sec = static_cast<uint16_t>(v->valueint);
        st.dim_after_sec = st.screen_off_sec / 2;
      }
    }
    if (cJSON* v = cJSON_GetObjectItem(settings_root, "motion_wake"); cJSON_IsBool(v)) {
      st.motion_wake = cJSON_IsTrue(v);
    }
    if (cJSON* v = cJSON_GetObjectItem(settings_root, "offline_wifi"); cJSON_IsBool(v)) {
      st.offline_wifi = cJSON_IsTrue(v);
    }
    if (cJSON* v = cJSON_GetObjectItem(settings_root, "sleep_minutes"); cJSON_IsNumber(v)) {
      if (v->valueint >= 0 && v->valueint <= 240) {
        st.sleep_minutes = static_cast<uint16_t>(v->valueint);
      }
    }
    if (cJSON* v = cJSON_GetObjectItem(settings_root, "fade_out_sec"); cJSON_IsNumber(v)) {
      if (v->valueint >= 0 && v->valueint <= 60) {
        st.fade_out_sec = static_cast<uint8_t>(v->valueint);
      }
    }
    if (cJSON* v = cJSON_GetObjectItem(settings_root, "volume_pct"); cJSON_IsNumber(v)) {
      if (v->valueint >= 0 && v->valueint <= 100) {
        st.default_volume_pct = static_cast<uint8_t>(v->valueint);
        st.volume_pct = st.default_volume_pct;
        audio::AudioEngine::set_volume(st.volume_pct);
      }
    }
    res.settings_loaded = true;
    cJSON_Delete(settings_root);
  }

  ambient::reload_library();
  radio::reload_from_sd();
  synth::reload_from_sd();
  power::sync_wifi_power_policy();

  auto& st = state::get();
  st.sd_stations_count = res.stations_count;
  st.sd_ambient_count = ambient::library_count();
  st.sd_presets_count = res.presets_count;
  res.ambient_count = st.sd_ambient_count;
  res.ok = res.settings_loaded || res.stations_count > 0 || res.ambient_count > 0 || res.presets_count > 0;
  return res;
}

static void ensure_dir(const char* path) {
  struct stat st{};
  if (stat(path, &st) != 0) {
    mkdir(path, 0775);
  }
}

static bool write_if_missing(const char* path, const char* content) {
  struct stat st{};
  if (stat(path, &st) == 0) return true;  // Never overwrite existing user files
  FILE* f = fopen(path, "wb");
  if (!f) return false;
  size_t len = strlen(content);
  size_t nw = fwrite(content, 1, len, f);
  fflush(f);
  fsync(fileno(f));
  fclose(f);
  return nw == len;
}

bool initialize_dedicated_card(std::string& out_detail) {
  out_detail.clear();
  if (!unmount()) {
    out_detail = "rec_writer_busy";
    return false;
  }
  if (!init_bus()) {
    out_detail = i18n::sd_err_spi_init;
    return false;
  }

  sdmmc_card_t* raw_card = static_cast<sdmmc_card_t*>(calloc(1, sizeof(sdmmc_card_t)));
  if (!raw_card) {
    out_detail = i18n::sd_err_oom;
    return false;
  }

  int handle = -1;
  SdInfo probed{};
  if (!probe_raw_card(probed, raw_card, &handle)) {
    free(raw_card);
    s_info = probed;
    out_detail = i18n::sd_err_card_init;
    return false;
  }

  BYTE pdrv = 0;
  if (ff_diskio_get_drive(&pdrv) != ESP_OK) {
    sdspi_host_remove_device(handle);
    free(raw_card);
    out_detail = i18n::sd_err_no_pdrv;
    return false;
  }

  ff_diskio_register_sdmmc(pdrv, raw_card);
  char drv[4] = {static_cast<char>('0' + pdrv), ':', '\0', '\0'};

  constexpr size_t kWorkBufSize = 4096;
  void* workbuf = malloc(kWorkBufSize);
  if (!workbuf) {
    ff_diskio_unregister(pdrv);
    sdspi_host_remove_device(handle);
    free(raw_card);
    out_detail = i18n::sd_err_workbuf_oom;
    return false;
  }

  // Create single MBR partition covering 100% of card
  LBA_t plist[] = {100, 0, 0, 0};
  FRESULT res = f_fdisk(pdrv, plist, workbuf);
  if (res != FR_OK) {
    ESP_LOGW(TAG, "f_fdisk returned %d, continuing with f_mkfs", static_cast<int>(res));
  }

  // SPEC_V2 4.4: Prefer FAT16 first on dedicated card; fallback to FAT32 (never exFAT)
  MKFS_PARM opt{};
  opt.fmt = FM_FAT;
  opt.n_fat = 2;
  opt.align = 0;
  opt.n_root = 0;
  opt.au_size = 0;

  res = f_mkfs(drv, &opt, workbuf, kWorkBufSize);
  if (res != FR_OK) {
    ESP_LOGW(TAG, "FAT16 f_mkfs failed (%d), retrying FAT32", static_cast<int>(res));
    opt.fmt = FM_FAT32;
    res = f_mkfs(drv, &opt, workbuf, kWorkBufSize);
  }

  free(workbuf);
  ff_diskio_unregister(pdrv);
  sdspi_host_remove_device(handle);
  free(raw_card);

  if (res != FR_OK) {
    ESP_LOGE(TAG, "f_mkfs failed completely: %d", static_cast<int>(res));
    out_detail = i18n::sd_err_format;
    return false;
  }

  if (!detect_and_mount()) {
    out_detail = i18n::sd_err_remount;
    return false;
  }

  ensure_dir("/sd/pocketradio");
  ensure_dir("/sd/pocketradio/radio");
  ensure_dir("/sd/pocketradio/ambient");
  ensure_dir("/sd/pocketradio/recordings");
  ensure_dir("/sd/pocketradio/synth");
  ensure_dir("/sd/pocketradio/config");
  ensure_dir("/sd/pocketradio/fonts");
  ensure_dir("/sd/pocketradio/licenses");

  bool files_ok = true;
  files_ok &= write_if_missing("/sd/pocketradio/radio/stations.json", kDefaultStationsJson);
  files_ok &= write_if_missing("/sd/pocketradio/radio/favorites.json", kDefaultFavoritesJson);
  files_ok &= write_if_missing("/sd/pocketradio/ambient/library.json", kDefaultLibraryJson);
  files_ok &= write_if_missing("/sd/pocketradio/synth/presets.json", kDefaultPresetsJson);
  files_ok &= write_if_missing("/sd/pocketradio/config/settings.json", kDefaultSettingsJson);
  files_ok &= write_if_missing("/sd/pocketradio/licenses/credits.txt", kDefaultCreditsTxt);

  bool rw_ok = test_rw_temp_file(kRootDir);
  refresh_space();
  reload_content();

  const char* fs_label = (s_info.fs_type == FsType::Fat16)   ? i18n::sd_fat16
                         : (s_info.fs_type == FsType::Fat32) ? i18n::sd_fat32
                         : (s_info.fs_type == FsType::Fat12) ? i18n::sd_fat12
                                                             : i18n::sd_unknown;
  char detail[96];
  snprintf(detail, sizeof(detail), "%s %llu %s %s",
           fs_label,
           static_cast<unsigned long long>(s_info.fs_total_bytes >> 20),
           i18n::unit_mib,
           (files_ok && rw_ok) ? i18n::sd_init_rw_ok : i18n::sd_init_rw_err);
  out_detail = detail;
  return files_ok && rw_ok;
}

}  // namespace sd
