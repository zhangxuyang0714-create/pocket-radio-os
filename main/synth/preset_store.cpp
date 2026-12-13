#include "synth/preset_store.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <unistd.h>

#include "cJSON.h"

namespace synth {

namespace {

std::string read_file_all(const char* path) {
  if (!path || !path[0]) return {};
  std::ifstream ifs(path, std::ios::binary);
  if (!ifs.is_open()) return {};
  std::ostringstream oss;
  oss << ifs.rdbuf();
  return oss.str();
}

void copy_str(char* dst, size_t dst_sz, const char* src) {
  if (!dst || dst_sz == 0) return;
  if (!src) {
    dst[0] = '\0';
    return;
  }
  std::snprintf(dst, dst_sz, "%s", src);
}

const char* default_label_for_source_id(int sid) {
  switch (sid) {
    case 1: return "雨声";
    case 2: return "柴火";
    case 3: return "海浪";
    case 4: return "列车";
    case 5: return "森林";
    case 6: return "风扇";
    default: return "环境";
  }
}

const char* default_label_for_kind(LayerKind k, int sid) {
  switch (k) {
    case LayerKind::WavSourceId: return default_label_for_source_id(sid);
    case LayerKind::WhiteNoise:  return "白噪音";
    case LayerKind::PinkNoise:   return "粉红噪音";
    case LayerKind::BrownNoise:  return "棕噪音";
    case LayerKind::WindMod:     return "风声";
    case LayerKind::None:        return "空轨";
  }
  return "音轨";
}

LayerKind parse_generator_name(const char* s) {
  if (!s) return LayerKind::None;
  if (std::strcmp(s, "white_noise") == 0) return LayerKind::WhiteNoise;
  if (std::strcmp(s, "pink_noise") == 0) return LayerKind::PinkNoise;
  if (std::strcmp(s, "brown_noise") == 0) return LayerKind::BrownNoise;
  if (std::strcmp(s, "wind") == 0 || std::strcmp(s, "wind_mod") == 0) return LayerKind::WindMod;
  return LayerKind::None;
}

const char* generator_name(LayerKind k) {
  switch (k) {
    case LayerKind::WhiteNoise: return "white_noise";
    case LayerKind::PinkNoise:  return "pink_noise";
    case LayerKind::BrownNoise: return "brown_noise";
    case LayerKind::WindMod:    return "wind_mod";
    default: return "";
  }
}

}  // namespace

void PresetStore::load_builtins() {
  presets_.clear();

  // Preset 1: 雨夜小屋 (Rain WAV + Brown Noise + Wind Modulation)
  SynthPreset p1{};
  p1.id = 1;
  copy_str(p1.name, sizeof(p1.name), "雨夜小屋");
  p1.seed = 2201;
  p1.master_gain_pct = 85;
  p1.limiter = true;
  p1.is_builtin = true;
  p1.layers[0] = {LayerKind::WavSourceId, 1, 65, {}};
  copy_str(p1.layers[0].label, sizeof(p1.layers[0].label), "雨声");
  p1.layers[1] = {LayerKind::BrownNoise, 0, 25, {}};
  copy_str(p1.layers[1].label, sizeof(p1.layers[1].label), "棕噪音");
  p1.layers[2] = {LayerKind::WindMod, 0, 20, {}};
  copy_str(p1.layers[2].label, sizeof(p1.layers[2].label), "风声");
  presets_.push_back(p1);

  // Preset 2: 深夜列车 (Train WAV + Pink Noise + Rain WAV)
  SynthPreset p2{};
  p2.id = 2;
  copy_str(p2.name, sizeof(p2.name), "深夜列车");
  p2.seed = 2202;
  p2.master_gain_pct = 85;
  p2.limiter = true;
  p2.is_builtin = true;
  p2.layers[0] = {LayerKind::WavSourceId, 4, 55, {}};
  copy_str(p2.layers[0].label, sizeof(p2.layers[0].label), "列车");
  p2.layers[1] = {LayerKind::PinkNoise, 0, 20, {}};
  copy_str(p2.layers[1].label, sizeof(p2.layers[1].label), "粉红噪音");
  p2.layers[2] = {LayerKind::WavSourceId, 1, 15, {}};
  copy_str(p2.layers[2].label, sizeof(p2.layers[2].label), "雨声");
  presets_.push_back(p2);
}

void PresetStore::apply_json(const char* path) {
  const std::string raw = read_file_all(path);
  if (raw.empty()) return;

  cJSON* root = cJSON_Parse(raw.c_str());
  if (!root) return;

  cJSON* arr = cJSON_GetObjectItemCaseSensitive(root, "presets");
  if (!cJSON_IsArray(arr)) {
    cJSON_Delete(root);
    return;
  }

  cJSON* item = nullptr;
  cJSON_ArrayForEach(item, arr) {
    if (!cJSON_IsObject(item)) continue;
    cJSON* jid = cJSON_GetObjectItemCaseSensitive(item, "id");
    cJSON* jname = cJSON_GetObjectItemCaseSensitive(item, "name");
    if (!cJSON_IsString(jname) || !jname->valuestring[0]) {
      jname = cJSON_GetObjectItemCaseSensitive(item, "name_zh");
    }
    if (!cJSON_IsNumber(jid) || jid->valueint <= 0 || !cJSON_IsString(jname) || !jname->valuestring[0]) {
      continue;
    }

    SynthPreset p{};
    p.id = jid->valueint;
    p.is_builtin = (p.id <= 2);
    copy_str(p.name, sizeof(p.name), jname->valuestring);

    cJSON* jseed = cJSON_GetObjectItemCaseSensitive(item, "seed");
    p.seed = cJSON_IsNumber(jseed) ? static_cast<uint32_t>(jseed->valueint) : (2200u + static_cast<uint32_t>(p.id));

    cJSON* jmg = cJSON_GetObjectItemCaseSensitive(item, "master_gain");
    if (cJSON_IsNumber(jmg)) {
      double g = jmg->valuedouble;
      if (g <= 1.0) g *= 100.0;
      p.master_gain_pct = static_cast<uint8_t>(std::clamp<int>(static_cast<int>(g + 0.5), 10, 100));
    } else {
      p.master_gain_pct = 85;
    }

    cJSON* jlim = cJSON_GetObjectItemCaseSensitive(item, "limiter");
    p.limiter = cJSON_IsBool(jlim) ? cJSON_IsTrue(jlim) : true;

    cJSON* jlayers = cJSON_GetObjectItemCaseSensitive(item, "layers");
    if (cJSON_IsArray(jlayers)) {
      int idx = 0;
      cJSON* jl = nullptr;
      cJSON_ArrayForEach(jl, jlayers) {
        if (idx >= kMaxTracks) break;
        if (!cJSON_IsObject(jl)) continue;
        SynthLayer layer{};

        cJSON* jsid = cJSON_GetObjectItemCaseSensitive(jl, "source_id");
        cJSON* jgen = cJSON_GetObjectItemCaseSensitive(jl, "generator");
        if (cJSON_IsNumber(jsid) && jsid->valueint > 0) {
          layer.kind = LayerKind::WavSourceId;
          layer.source_id = jsid->valueint;
        } else if (cJSON_IsString(jgen)) {
          layer.kind = parse_generator_name(jgen->valuestring);
        }

        cJSON* jg = cJSON_GetObjectItemCaseSensitive(jl, "gain");
        if (cJSON_IsNumber(jg)) {
          double gv = jg->valuedouble;
          if (gv <= 1.0) gv *= 100.0;
          layer.gain_pct = static_cast<uint8_t>(std::clamp<int>(static_cast<int>(gv + 0.5), 0, 100));
        }

        cJSON* jlbl = cJSON_GetObjectItemCaseSensitive(jl, "label");
        if (cJSON_IsString(jlbl) && jlbl->valuestring[0]) {
          copy_str(layer.label, sizeof(layer.label), jlbl->valuestring);
        } else {
          copy_str(layer.label, sizeof(layer.label), default_label_for_kind(layer.kind, layer.source_id));
        }

        if (layer.kind != LayerKind::None) {
          p.layers[idx++] = layer;
        }
      }
    }

    // If a 2-layer SD preset is loaded, add a subtle 3rd wind track at 0% so 3-track UI stays ready
    if (p.layers[2].kind == LayerKind::None) {
      p.layers[2].kind = LayerKind::WindMod;
      p.layers[2].gain_pct = 0;
      copy_str(p.layers[2].label, sizeof(p.layers[2].label), "风声");
    }

    bool replaced = false;
    for (auto& existing : presets_) {
      if (existing.id == p.id) {
        existing = p;
        replaced = true;
        break;
      }
    }
    if (!replaced && presets_.size() < 16) {
      presets_.push_back(p);
    }
  }

  cJSON_Delete(root);
}

bool PresetStore::load(const char* presets_json_path) {
  load_builtins();
  apply_json(presets_json_path);
  return !presets_.empty();
}

bool PresetStore::write_all_atomic(const char* path) const {
  if (!path || !path[0]) return false;

  cJSON* root = cJSON_CreateObject();
  if (!root) return false;
  cJSON_AddNumberToObject(root, "version", 1);

  cJSON* arr = cJSON_AddArrayToObject(root, "presets");
  for (const auto& p : presets_) {
    cJSON* obj = cJSON_CreateObject();
    cJSON_AddNumberToObject(obj, "id", p.id);
    cJSON_AddStringToObject(obj, "name", p.name);
    cJSON_AddNumberToObject(obj, "seed", static_cast<double>(p.seed));
    cJSON_AddNumberToObject(obj, "master_gain", static_cast<double>(p.master_gain_pct) / 100.0);
    cJSON_AddBoolToObject(obj, "limiter", p.limiter);

    cJSON* larr = cJSON_AddArrayToObject(obj, "layers");
    for (int i = 0; i < kMaxTracks; ++i) {
      const auto& l = p.layers[i];
      if (l.kind == LayerKind::None) continue;
      cJSON* lobj = cJSON_CreateObject();
      if (l.kind == LayerKind::WavSourceId) {
        cJSON_AddNumberToObject(lobj, "source_id", l.source_id);
      } else {
        cJSON_AddStringToObject(lobj, "generator", generator_name(l.kind));
      }
      cJSON_AddNumberToObject(lobj, "gain", static_cast<double>(l.gain_pct) / 100.0);
      cJSON_AddStringToObject(lobj, "label", l.label);
      cJSON_AddItemToArray(larr, lobj);
    }
    cJSON_AddItemToArray(arr, obj);
  }

  char* printed = cJSON_PrintUnformatted(root);
  cJSON_Delete(root);
  if (!printed) return false;

  const std::string tmp_path = std::string(path) + ".tmp";
  const std::string bak_path = std::string(path) + ".bak";

  FILE* fp = std::fopen(tmp_path.c_str(), "wb");
  if (!fp) {
    cJSON_free(printed);
    return false;
  }
  const size_t len = std::strlen(printed);
  const bool wr_ok = (std::fwrite(printed, 1, len, fp) == len) &&
                     (std::fflush(fp) == 0) &&
                     (fsync(fileno(fp)) == 0);
  std::fclose(fp);
  cJSON_free(printed);

  if (!wr_ok) {
    unlink(tmp_path.c_str());
    return false;
  }

  // Backup previous file if it exists
  unlink(bak_path.c_str());
  std::rename(path, bak_path.c_str());

  if (std::rename(tmp_path.c_str(), path) != 0) {
    // Restore backup if rename failed
    std::rename(bak_path.c_str(), path);
    unlink(tmp_path.c_str());
    return false;
  }
  return true;
}

bool PresetStore::save_custom_preset(const SynthPreset& base_preset,
                                     const uint8_t track_gains[kMaxTracks],
                                     const char* presets_json_path,
                                     int* out_new_id) {
  int max_id = 2;  // Never overwrite default presets 1 and 2
  for (const auto& p : presets_) {
    if (p.id > max_id) max_id = p.id;
  }

  SynthPreset custom = base_preset;
  custom.id = max_id + 1;
  custom.is_builtin = false;
  custom.seed = 2200u + static_cast<uint32_t>(custom.id * 37);
  std::snprintf(custom.name, sizeof(custom.name), "自定义%02d", custom.id);
  for (int i = 0; i < kMaxTracks; ++i) {
    custom.layers[i].gain_pct = std::min<uint8_t>(track_gains[i], 100);
  }

  if (presets_.size() >= 16) {
    // Keep builtins (1..2) and replace oldest custom preset
    for (auto it = presets_.begin(); it != presets_.end(); ++it) {
      if (!it->is_builtin) {
        presets_.erase(it);
        break;
      }
    }
  }
  presets_.push_back(custom);
  if (out_new_id) *out_new_id = custom.id;

  if (presets_json_path && presets_json_path[0]) {
    return write_all_atomic(presets_json_path);
  }
  return true;
}

const SynthPreset* PresetStore::find_by_id(int id) const {
  for (const auto& p : presets_) {
    if (p.id == id) return &p;
  }
  return nullptr;
}

PresetStore& store() {
  static PresetStore s_store;
  return s_store;
}

bool reload_from_sd() {
  return store().load("/sd/pocketradio/synth/presets.json");
}

}  // namespace synth
