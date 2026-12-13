#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace synth {

static constexpr int kMaxTracks = 3;

enum class LayerKind : uint8_t {
  None = 0,
  WavSourceId,
  WhiteNoise,
  PinkNoise,
  BrownNoise,
  WindMod,
};

struct SynthLayer {
  LayerKind kind = LayerKind::None;
  int source_id = 0;       // Ambient source_id when kind == WavSourceId (1..6)
  uint8_t gain_pct = 0;    // 0..100
  char label[24]{};        // Short Chinese label for UI
};

struct SynthPreset {
  int id = 0;
  char name[40]{};
  uint32_t seed = 2201;
  uint8_t master_gain_pct = 80;  // 0..100
  bool limiter = true;
  bool is_builtin = false;       // Built-in defaults (ID 1..2) are never overwritten
  SynthLayer layers[kMaxTracks]{};
};

class PresetStore {
 public:
  // Loads built-in presets (1..2), then overlays/appends presets from presets_json_path if present.
  bool load(const char* presets_json_path);

  // Saves a custom preset as a NEW ID (>= 3, never overwriting defaults 1..2).
  // Writes atomically via .tmp -> fsync -> .bak -> rename.
  bool save_custom_preset(const SynthPreset& base_preset,
                          const uint8_t track_gains[kMaxTracks],
                          const char* presets_json_path,
                          int* out_new_id = nullptr);

  const std::vector<SynthPreset>& presets() const { return presets_; }
  const SynthPreset* find_by_id(int id) const;

 private:
  void load_builtins();
  void apply_json(const char* path);
  bool write_all_atomic(const char* path) const;

  std::vector<SynthPreset> presets_;
};

PresetStore& store();
bool reload_from_sd();

}  // namespace synth
