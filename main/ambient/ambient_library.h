#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include "ambient/noise_generator.h"

namespace ambient {

enum class ItemKind : uint8_t {
  Wav = 0,
  Noise,
};

struct AmbientItem {
  int id = 0;                  // 1-based display ID (1..32)
  ItemKind kind = ItemKind::Wav;
  std::string name;            // UTF-8 display name (from library.json or i18n)
  std::string category;        // UTF-8 category (i18n::nature / i18n::amb_cat_synth / i18n::amb_extra_wav)
  std::string file_rel;        // Relative path under /sd/pocketradio/ambient/
  std::string full_path;       // Absolute path /sd/pocketradio/ambient/<file_rel>
  NoiseType noise_type = NoiseType::White;
  uint16_t gain_q15 = 9830;    // Default ~0.30 in Q15
  bool available = false;      // Always true for Noise; file exists for Wav
  bool loop = true;
};

// Reload ambient library from /sd/pocketradio/ambient/library.json (or built-in fallback),
// plus auto-discover extra .wav files in /sd/pocketradio/ambient/ without altering user files.
void reload_library();

// Lightweight re-check of file existence without re-parsing JSON.
void refresh_availability();

int library_count();
const AmbientItem* library_at(int index);
const AmbientItem* library_find_by_id(int id);
bool library_copy_by_id(int id, AmbientItem& out);

}  // namespace ambient
