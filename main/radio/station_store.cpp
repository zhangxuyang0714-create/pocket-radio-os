#include "radio/station_store.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <unistd.h>

#include "cJSON.h"

namespace radio {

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

bool is_valid_stream_url(const char* url) {
  if (!url || !url[0]) return false;
  return (std::strncmp(url, "http://", 7) == 0 || std::strncmp(url, "https://", 8) == 0);
}

Station make_station(int id,
                     const char* name,
                     const char* region,
                     const char* group,
                     float freq_mhz,
                     const char* url,
                     const char* fallback_url,
                     bool enabled,
                     int default_slot) {
  Station s{};
  s.id = id;
  copy_str(s.name, sizeof(s.name), name);
  copy_str(s.region, sizeof(s.region), region);
  copy_str(s.group, sizeof(s.group), group);
  s.freq_mhz = freq_mhz;
  copy_str(s.url, sizeof(s.url), url);
  copy_str(s.fallback_url, sizeof(s.fallback_url), fallback_url);
  s.enabled = enabled && is_valid_stream_url(url);
  s.default_slot = default_slot;
  return s;
}

}  // namespace

void StationStore::load_builtins() {
  stations_.clear();
  std::memset(slots_, 0, sizeof(slots_));

  // IDs 1..4: Fast Chinese / Shanghai / HK MP3 streams (verified 2026-12-10)
  stations_.push_back(make_station(
      1, "听云音乐台", "中国", "sh", 101.7f,
      "https://m.tyradio.uk/radio.mp3", "", true, 1));
  stations_.push_back(make_station(
      2, "古典音乐台", "中文", "sh", 97.7f,
      "http://59.120.88.155:8000/live.mp3", "", true, 2));
  stations_.push_back(make_station(
      3, "听云评书台", "中国", "sh", 94.7f,
      "https://m.tyradio.uk/typs.mp3", "", true, 3));
  stations_.push_back(make_station(
      4, "华语流行", "中国", "sh", 103.7f,
      "https://antares.dribbcast.com/proxy/cpop?mp=/s", "", true, 4));

  // IDs 5..7: JP / CN HTTP MP3 streams (verified)
  stations_.push_back(make_station(
      5, "世田谷FM", "东京", "osaka", 83.4f,
      "http://fmsetagaya834.out.airtime.pro:8000/fmsetagaya834_a", "", true, 5));
  stations_.push_back(make_station(
      6, "幸福广播", "中文", "cn", 102.5f,
      "http://61.218.61.251:8080/", "", true, 6));
  stations_.push_back(make_station(
      7, "石川FM", "日本", "osaka", 78.7f,
      "http://radio.kahoku.net:8000/;", "", true, 7));

  // IDs 8..13: Fast Japan City Pop / HK / Chinese / Intl MP3 streams
  stations_.push_back(make_station(
      8, "都市流行", "日本", "jp", 88.5f,
      "http://65.21.61.215:8000/citypopone",
      "https://play.streamafrica.net/japancitypop", true, 8));
  stations_.push_back(make_station(
      9, "湘南海岸", "日本", "jp", 78.9f,
      "http://shonanbeachfm.out.airtime.pro:8000/shonanbeachfm_a", "", true, 9));
  stations_.push_back(make_station(
      10, "栗子轻音", "中文", "cn", 93.6f,
      "http://lizeradio.com:8080/", "", true, 0));
  stations_.push_back(make_station(
      11, "听云相声台", "中国", "cn", 96.8f,
      "https://m.tyradio.uk/tyxs.mp3",
      "https://stream.zeno.fm/yqawwmweq8mtv", true, 10));
  stations_.push_back(make_station(
      12, "律动沙拉", "国际", "intl", 99.4f,
      "https://ice1.somafm.com/groovesalad-128-mp3", "", true, 0));
  stations_.push_back(make_station(
      13, "氛围深空", "国际", "intl", 105.2f,
      "https://ice1.somafm.com/dronezone-128-mp3", "", true, 0));

  for (const auto& s : stations_) {
    if (s.default_slot >= 1 && s.default_slot <= kFavoriteSlots) {
      slots_[s.default_slot - 1] = s.id;
    }
  }
}

void StationStore::apply_stations_json(const char* path) {
  const std::string raw = read_file_all(path);
  if (raw.empty()) return;

  cJSON* root = cJSON_Parse(raw.c_str());
  if (!root) return;

  cJSON* arr = cJSON_GetObjectItemCaseSensitive(root, "stations");
  if (!cJSON_IsArray(arr)) {
    cJSON_Delete(root);
    return;
  }

  std::vector<Station> parsed;
  cJSON* item = nullptr;
  cJSON_ArrayForEach(item, arr) {
    if (!cJSON_IsObject(item)) continue;
    cJSON* jid = cJSON_GetObjectItemCaseSensitive(item, "id");
    cJSON* jname = cJSON_GetObjectItemCaseSensitive(item, "name");
    if (!cJSON_IsString(jname) || !jname->valuestring[0]) {
      jname = cJSON_GetObjectItemCaseSensitive(item, "name_zh");
    }
    if (!cJSON_IsNumber(jid) || !cJSON_IsString(jname) || !jname->valuestring[0]) continue;

    Station s{};
    s.id = jid->valueint;
    copy_str(s.name, sizeof(s.name), jname->valuestring);

    cJSON* jreg = cJSON_GetObjectItemCaseSensitive(item, "region");
    if (cJSON_IsString(jreg)) copy_str(s.region, sizeof(s.region), jreg->valuestring);

    cJSON* jgrp = cJSON_GetObjectItemCaseSensitive(item, "group");
    if (cJSON_IsString(jgrp)) copy_str(s.group, sizeof(s.group), jgrp->valuestring);

    cJSON* jfreq = cJSON_GetObjectItemCaseSensitive(item, "freq_mhz");
    if (!cJSON_IsNumber(jfreq)) {
      jfreq = cJSON_GetObjectItemCaseSensitive(item, "frequency_mhz");
    }
    if (cJSON_IsNumber(jfreq) && jfreq->valuedouble >= 60.0 && jfreq->valuedouble <= 120.0) {
      s.freq_mhz = static_cast<float>(jfreq->valuedouble);
    } else {
      s.freq_mhz = 88.0f + static_cast<float>((s.id * 17) % 200) * 0.1f;
    }

    cJSON* jurl = cJSON_GetObjectItemCaseSensitive(item, "url");
    if (cJSON_IsString(jurl)) copy_str(s.url, sizeof(s.url), jurl->valuestring);

    cJSON* jfb = cJSON_GetObjectItemCaseSensitive(item, "fallback_url");
    if (cJSON_IsString(jfb)) copy_str(s.fallback_url, sizeof(s.fallback_url), jfb->valuestring);

    cJSON* jen = cJSON_GetObjectItemCaseSensitive(item, "enabled");
    const bool en_flag = cJSON_IsBool(jen) ? cJSON_IsTrue(jen) : is_valid_stream_url(s.url);
    s.enabled = en_flag && is_valid_stream_url(s.url);

    cJSON* jslot = cJSON_GetObjectItemCaseSensitive(item, "default_slot");
    if (cJSON_IsNumber(jslot) && jslot->valueint >= 1 && jslot->valueint <= kFavoriteSlots) {
      s.default_slot = jslot->valueint;
    }

    parsed.push_back(s);
    if (parsed.size() >= 32) break;
  }

  cJSON_Delete(root);

  if (!parsed.empty()) {
    stations_ = std::move(parsed);
    std::memset(slots_, 0, sizeof(slots_));
    for (const auto& s : stations_) {
      if (s.default_slot >= 1 && s.default_slot <= kFavoriteSlots && slots_[s.default_slot - 1] == 0) {
        slots_[s.default_slot - 1] = s.id;
      }
    }
  }
}

void StationStore::apply_favorites_json(const char* path) {
  const std::string raw = read_file_all(path);
  if (raw.empty()) return;

  cJSON* root = cJSON_Parse(raw.c_str());
  if (!root) return;

  cJSON* favs = cJSON_GetObjectItemCaseSensitive(root, "favorites");
  if (cJSON_IsArray(favs)) {
    for (auto& s : stations_) s.is_favorite = false;
    cJSON* it = nullptr;
    cJSON_ArrayForEach(it, favs) {
      if (!cJSON_IsNumber(it)) continue;
      for (auto& s : stations_) {
        if (s.id == it->valueint) {
          s.is_favorite = true;
          break;
        }
      }
    }
  }

  cJSON* jslots = cJSON_GetObjectItemCaseSensitive(root, "slots");
  if (cJSON_IsArray(jslots)) {
    int idx = 0;
    cJSON* it = nullptr;
    cJSON_ArrayForEach(it, jslots) {
      if (idx >= kFavoriteSlots) break;
      if (cJSON_IsNumber(it) && it->valueint >= 0) {
        slots_[idx] = it->valueint;
      }
      ++idx;
    }
  }

  cJSON_Delete(root);
}

bool StationStore::load(const char* stations_json_path, const char* favorites_json_path) {
  load_builtins();
  apply_stations_json(stations_json_path);
  apply_favorites_json(favorites_json_path);
  return !stations_.empty();
}

bool StationStore::save_favorites(const char* favorites_json_path) const {
  if (!favorites_json_path || !favorites_json_path[0]) return false;

  cJSON* root = cJSON_CreateObject();
  if (!root) return false;
  cJSON_AddNumberToObject(root, "version", 1);

  cJSON* favs = cJSON_AddArrayToObject(root, "favorites");
  for (const auto& s : stations_) {
    if (s.is_favorite) {
      cJSON_AddItemToArray(favs, cJSON_CreateNumber(s.id));
    }
  }

  cJSON* jslots = cJSON_AddArrayToObject(root, "slots");
  for (int i = 0; i < kFavoriteSlots; ++i) {
    cJSON_AddItemToArray(jslots, cJSON_CreateNumber(slots_[i]));
  }

  char* printed = cJSON_PrintUnformatted(root);
  cJSON_Delete(root);
  if (!printed) return false;

  const std::string tmp_path = std::string(favorites_json_path) + ".tmp";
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

  if (std::rename(tmp_path.c_str(), favorites_json_path) != 0) {
    unlink(favorites_json_path);
    if (std::rename(tmp_path.c_str(), favorites_json_path) != 0) {
      unlink(tmp_path.c_str());
      return false;
    }
  }
  return true;
}

bool StationStore::toggle_favorite(int station_id, const char* favorites_json_path) {
  for (auto& s : stations_) {
    if (s.id == station_id) {
      s.is_favorite = !s.is_favorite;
      if (favorites_json_path && favorites_json_path[0]) {
        save_favorites(favorites_json_path);
      }
      return true;
    }
  }
  return false;
}

bool StationStore::assign_slot(int slot_1_to_10, int station_id, const char* favorites_json_path) {
  if (slot_1_to_10 < 1 || slot_1_to_10 > kFavoriteSlots) return false;
  if (station_id != 0 && !find_by_id(station_id)) return false;
  slots_[slot_1_to_10 - 1] = station_id;
  if (favorites_json_path && favorites_json_path[0]) {
    return save_favorites(favorites_json_path);
  }
  return true;
}

const Station* StationStore::find_by_id(int id) const {
  for (const auto& s : stations_) {
    if (s.id == id) return &s;
  }
  return nullptr;
}

const Station* StationStore::find_by_slot(int slot_1_to_10) const {
  const int id = slot_station_id(slot_1_to_10);
  if (id <= 0) return nullptr;
  return find_by_id(id);
}

int StationStore::slot_station_id(int slot_1_to_10) const {
  if (slot_1_to_10 < 1 || slot_1_to_10 > kFavoriteSlots) return 0;
  return slots_[slot_1_to_10 - 1];
}

int StationStore::enabled_count() const {
  int c = 0;
  for (const auto& s : stations_) {
    if (s.enabled) ++c;
  }
  return c;
}

StationStore& store() {
  static StationStore s_store;
  return s_store;
}

bool reload_from_sd() {
  return store().load("/sd/pocketradio/radio/stations.json",
                      "/sd/pocketradio/radio/favorites.json");
}

}  // namespace radio
