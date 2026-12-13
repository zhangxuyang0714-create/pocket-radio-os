#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace radio {

static constexpr int kFavoriteSlots = 10;

struct Station {
  int id = 0;
  char name[48]{};
  char region[24]{};
  char group[16]{};
  float freq_mhz = 88.0f;
  char url[192]{};
  char fallback_url[192]{};
  bool enabled = false;
  bool is_favorite = false;
  int default_slot = 0;  // 1..10, 0 = unassigned
};

class StationStore {
 public:
  // Loads built-in stations, then overlays stations_json_path and favorites_json_path if present.
  bool load(const char* stations_json_path, const char* favorites_json_path);

  // Atomically writes favorite IDs and slot assignments to favorites_json_path (.tmp -> fsync -> rename).
  bool save_favorites(const char* favorites_json_path) const;

  bool toggle_favorite(int station_id, const char* favorites_json_path);
  bool assign_slot(int slot_1_to_10, int station_id, const char* favorites_json_path);

  const std::vector<Station>& stations() const { return stations_; }
  const Station* find_by_id(int id) const;
  const Station* find_by_slot(int slot_1_to_10) const;
  int slot_station_id(int slot_1_to_10) const;

  int enabled_count() const;

 private:
  void load_builtins();
  void apply_stations_json(const char* path);
  void apply_favorites_json(const char* path);

  std::vector<Station> stations_;
  int slots_[kFavoriteSlots]{};  // slots_[0] = slot 1 ... slots_[9] = slot 10 (0 key)
};

// Global singleton store used by firmware UI and AudioEngine
StationStore& store();
bool reload_from_sd();

}  // namespace radio
