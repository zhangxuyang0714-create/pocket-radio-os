#pragma once

#include <cstdint>
#include <string>

namespace sd {

enum class MountStatus : uint8_t {
  Unmounted = 0,
  Mounted,
  NoCard,
  CommFailed,
  FsUnsupported,
  ReadOnlyOrIoError,
};

enum class FsType : uint8_t {
  None = 0,
  Fat12,
  Fat16,
  Fat32,
  ExFat,
  Unknown,
};

struct SdInfo {
  MountStatus status = MountStatus::Unmounted;
  FsType fs_type = FsType::None;
  bool card_detected = false;
  bool is_sdhc = false;
  char cid_name[8]{};
  uint64_t phys_bytes = 0;
  uint64_t fs_total_bytes = 0;
  uint64_t fs_used_bytes = 0;
  uint64_t fs_free_bytes = 0;
  int max_freq_khz = 0;
};

struct CheckReport {
  bool ok = false;
  bool rw_ok = false;
  int dir_count = 0;
  int file_count = 0;
  int wav_count = 0;
  int json_count = 0;
  std::string summary;
};

struct ReloadResult {
  bool ok = false;
  int stations_count = 0;
  int ambient_count = 0;
  int presets_count = 0;
  bool settings_loaded = false;
};

bool init_bus();
bool detect_and_mount();
bool unmount();

const SdInfo& info();
bool is_mounted();
void refresh_space();

CheckReport run_storage_check();
ReloadResult reload_content();

// Only called after explicit double OK confirmation from user!
bool initialize_dedicated_card(std::string& out_detail);

}  // namespace sd
