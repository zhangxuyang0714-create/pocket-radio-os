#include "ambient/ambient_library.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>

#include "cJSON.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "storage/sd_manager.h"
#include "ui/i18n_zh.h"

namespace ambient {

static const char* TAG = "amb_lib";
static constexpr const char* kAmbientDir = "/sd/pocketradio/ambient";
static constexpr const char* kLibraryPath = "/sd/pocketradio/ambient/library.json";
static constexpr size_t kMaxJsonBytes = 32768;
static constexpr int kMaxItems = 32;

static std::vector<AmbientItem> s_items;
static SemaphoreHandle_t s_lib_mtx = nullptr;

static void lib_lock() {
  if (!s_lib_mtx) {
    s_lib_mtx = xSemaphoreCreateMutex();
  }
  if (s_lib_mtx) xSemaphoreTake(s_lib_mtx, portMAX_DELAY);
}

static void lib_unlock() {
  if (s_lib_mtx) xSemaphoreGive(s_lib_mtx);
}

static bool is_safe_rel_path(const char* p) {
  if (!p || !p[0]) return false;
  if (p[0] == '/' || p[0] == '\\') return false;
  if (strchr(p, ':') != nullptr || strchr(p, '\\') != nullptr) return false;
  if (strstr(p, "..") != nullptr) return false;
  return true;
}

static bool ends_with_wav_ci(const char* name) {
  if (!name) return false;
  size_t len = strlen(name);
  if (len < 5) return false;
  const char* ext = name + len - 4;
  return tolower(static_cast<unsigned char>(ext[0])) == '.' &&
         tolower(static_cast<unsigned char>(ext[1])) == 'w' &&
         tolower(static_cast<unsigned char>(ext[2])) == 'a' &&
         tolower(static_cast<unsigned char>(ext[3])) == 'v';
}

static uint16_t gain_to_q15(double g) {
  if (g < 0.0) g = 0.0;
  if (g > 1.0) g = 1.0;
  return static_cast<uint16_t>(g * 32768.0 + 0.5);
}

static bool parse_noise_type(const char* gen, NoiseType& out) {
  if (!gen) return false;
  if (strcmp(gen, "white_noise") == 0) {
    out = NoiseType::White;
    return true;
  }
  if (strcmp(gen, "pink_noise") == 0) {
    out = NoiseType::Pink;
    return true;
  }
  if (strcmp(gen, "brown_noise") == 0) {
    out = NoiseType::Brown;
    return true;
  }
  return false;
}

static void add_builtin_fallback(std::vector<AmbientItem>& out) {
  struct BuiltinDef {
    int id;
    ItemKind kind;
    const char* name;
    const char* cat;
    const char* file;
    NoiseType noise;
    double gain;
  };
  static const BuiltinDef kDefs[] = {
      {1, ItemKind::Wav,   i18n::rain,   i18n::nature,        "01_rain.wav",   NoiseType::White, 0.95},
      {2, ItemKind::Wav,   i18n::fire,   i18n::nature,        "02_fire.wav",   NoiseType::White, 0.85},
      {3, ItemKind::Wav,   i18n::ocean,  i18n::nature,        "03_ocean.wav",  NoiseType::White, 0.95},
      {4, ItemKind::Wav,   i18n::train,  i18n::nature,        "04_train.wav",  NoiseType::White, 0.85},
      {5, ItemKind::Wav,   i18n::forest, i18n::nature,        "05_forest.wav", NoiseType::White, 0.85},
      {6, ItemKind::Wav,   i18n::fan,    i18n::nature,        "06_fan.wav",    NoiseType::White, 0.85},
      {7, ItemKind::Noise, i18n::white,  i18n::amb_cat_synth, "",              NoiseType::White, 0.55},
      {8, ItemKind::Noise, i18n::pink,   i18n::amb_cat_synth, "",              NoiseType::Pink,  0.55},
      {9, ItemKind::Noise, i18n::brown,  i18n::amb_cat_synth, "",              NoiseType::Brown, 0.55},
  };
  out.clear();
  for (const auto& d : kDefs) {
    AmbientItem it{};
    it.id = d.id;
    it.kind = d.kind;
    it.name = d.name;
    it.category = d.cat;
    it.file_rel = d.file;
    if (d.kind == ItemKind::Wav) {
      it.full_path = std::string(kAmbientDir) + "/" + d.file;
      it.available = false;
    } else {
      it.noise_type = d.noise;
      it.available = true;  // Noise is always available even without SD card
    }
    it.gain_q15 = gain_to_q15(d.gain);
    it.loop = true;
    out.push_back(std::move(it));
  }
}

static bool load_from_json(std::vector<AmbientItem>& out) {
  struct stat st{};
  if (stat(kLibraryPath, &st) != 0 || st.st_size <= 0 ||
      static_cast<size_t>(st.st_size) > kMaxJsonBytes) {
    return false;
  }
  FILE* f = fopen(kLibraryPath, "rb");
  if (!f) return false;
  char* buf = static_cast<char*>(malloc(static_cast<size_t>(st.st_size) + 1));
  if (!buf) {
    fclose(f);
    return false;
  }
  const size_t nr = fread(buf, 1, static_cast<size_t>(st.st_size), f);
  fclose(f);
  buf[nr] = '\0';

  const char* ptr = buf;
  if (nr >= 3 && static_cast<uint8_t>(buf[0]) == 0xEF &&
      static_cast<uint8_t>(buf[1]) == 0xBB && static_cast<uint8_t>(buf[2]) == 0xBF) {
    ptr += 3;
  }
  cJSON* root = cJSON_Parse(ptr);
  free(buf);
  if (!root) return false;

  cJSON* ver = cJSON_GetObjectItem(root, "version");
  cJSON* sounds = cJSON_GetObjectItem(root, "sounds");
  if (!cJSON_IsNumber(ver) || ver->valueint != 1 || !cJSON_IsArray(sounds)) {
    cJSON_Delete(root);
    return false;
  }

  out.clear();
  const int n = cJSON_GetArraySize(sounds);
  for (int i = 0; i < n && static_cast<int>(out.size()) < kMaxItems; ++i) {
    cJSON* item = cJSON_GetArrayItem(sounds, i);
    if (!cJSON_IsObject(item)) continue;

    cJSON* j_id = cJSON_GetObjectItem(item, "id");
    cJSON* j_name = cJSON_GetObjectItem(item, "name_zh");
    if (!cJSON_IsString(j_name) || !j_name->valuestring[0]) {
      j_name = cJSON_GetObjectItem(item, "name");
    }
    cJSON* j_file = cJSON_GetObjectItem(item, "file");
    cJSON* j_gen = cJSON_GetObjectItem(item, "generator");
    cJSON* j_gain = cJSON_GetObjectItem(item, "gain");
    cJSON* j_loop = cJSON_GetObjectItem(item, "loop");

    AmbientItem entry{};
    entry.id = cJSON_IsNumber(j_id) ? j_id->valueint : (static_cast<int>(out.size()) + 1);
    entry.name = (cJSON_IsString(j_name) && j_name->valuestring[0]) ? j_name->valuestring : i18n::ambient;
    entry.gain_q15 = cJSON_IsNumber(j_gain) ? gain_to_q15(j_gain->valuedouble) : gain_to_q15(0.85);
    entry.loop = cJSON_IsBool(j_loop) ? cJSON_IsTrue(j_loop) : true;

    if (cJSON_IsString(j_gen) && parse_noise_type(j_gen->valuestring, entry.noise_type)) {
      entry.kind = ItemKind::Noise;
      entry.category = i18n::amb_cat_synth;
      entry.available = true;
      out.push_back(std::move(entry));
    } else if (cJSON_IsString(j_file) && is_safe_rel_path(j_file->valuestring)) {
      entry.kind = ItemKind::Wav;
      entry.category = i18n::nature;
      entry.file_rel = j_file->valuestring;
      entry.full_path = std::string(kAmbientDir) + "/" + entry.file_rel;
      entry.available = false;
      out.push_back(std::move(entry));
    }
  }

  cJSON_Delete(root);
  return !out.empty();
}

static void discover_extra_wavs(std::vector<AmbientItem>& items) {
  if (!sd::is_mounted()) return;
  DIR* dir = opendir(kAmbientDir);
  if (!dir) return;

  std::vector<std::string> extras;
  struct dirent* ent = nullptr;
  while ((ent = readdir(dir)) != nullptr) {
    if (ent->d_name[0] == '.') continue;  // Skip ., .., .DS_Store, ._ files
    if (!ends_with_wav_ci(ent->d_name)) continue;

    bool known = false;
    for (const auto& it : items) {
      if (it.kind == ItemKind::Wav && strcasecmp(it.file_rel.c_str(), ent->d_name) == 0) {
        known = true;
        break;
      }
    }
    if (!known) {
      extras.emplace_back(ent->d_name);
    }
  }
  closedir(dir);

  std::sort(extras.begin(), extras.end());
  int next_id = 1;
  for (const auto& it : items) {
    if (it.id >= next_id) next_id = it.id + 1;
  }
  for (const auto& fname : extras) {
    if (static_cast<int>(items.size()) >= kMaxItems) break;
    AmbientItem it{};
    it.id = next_id++;
    it.kind = ItemKind::Wav;
    it.category = i18n::amb_extra_wav;
    it.file_rel = fname;
    it.full_path = std::string(kAmbientDir) + "/" + fname;
    // Strip .wav extension for concise display name
    size_t dot = fname.rfind('.');
    it.name = (dot != std::string::npos) ? fname.substr(0, dot) : fname;
    it.gain_q15 = gain_to_q15(0.85);
    it.loop = true;
    it.available = true;
    items.push_back(std::move(it));
  }
}

static void refresh_availability_locked() {
  const bool mounted = sd::is_mounted();
  for (auto& it : s_items) {
    if (it.kind == ItemKind::Noise) {
      it.available = true;
    } else if (!mounted || it.full_path.empty()) {
      it.available = false;
    } else {
      struct stat st{};
      it.available = (stat(it.full_path.c_str(), &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 44);
    }
  }
}

void refresh_availability() {
  lib_lock();
  refresh_availability_locked();
  lib_unlock();
}

void reload_library() {
  std::vector<AmbientItem> next_items;
  if (!sd::is_mounted() || !load_from_json(next_items)) {
    add_builtin_fallback(next_items);
  }
  discover_extra_wavs(next_items);
  lib_lock();
  s_items = std::move(next_items);
  refresh_availability_locked();
  const int n = static_cast<int>(s_items.size());
  lib_unlock();
  ESP_LOGI(TAG, "Ambient library loaded: %d items", n);
}

int library_count() {
  lib_lock();
  const int n = static_cast<int>(s_items.size());
  lib_unlock();
  return n;
}

const AmbientItem* library_at(int index) {
  lib_lock();
  const AmbientItem* res = (index >= 0 && index < static_cast<int>(s_items.size()))
                               ? &s_items[static_cast<size_t>(index)]
                               : nullptr;
  lib_unlock();
  return res;
}

const AmbientItem* library_find_by_id(int id) {
  lib_lock();
  const AmbientItem* res = nullptr;
  for (const auto& it : s_items) {
    if (it.id == id) {
      res = &it;
      break;
    }
  }
  lib_unlock();
  return res;
}

bool library_copy_by_id(int id, AmbientItem& out) {
  lib_lock();
  bool found = false;
  for (const auto& it : s_items) {
    if (it.id == id) {
      out = it;
      found = true;
      break;
    }
  }
  lib_unlock();
  return found;
}

}  // namespace ambient
