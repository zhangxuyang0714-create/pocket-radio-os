#include "net/wifi_manager.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "nvs_flash.h"

namespace net {

static const char* TAG = "wifi_mgr";
static constexpr const char* kNvsNs = "wifi_cfg";
static constexpr uint16_t kMaxScanAps = 20;
static constexpr int kMaxAutoRetries = 3;

static SemaphoreHandle_t s_mutex = nullptr;
static esp_netif_t* s_sta_netif = nullptr;
static bool s_stack_inited = false;
static bool s_wifi_inited = false;
static bool s_wifi_started = false;

static WifiSnapshot s_snap{};
static std::vector<ApInfo> s_aps;
static std::string s_target_ssid;
static std::string s_target_pass;
static bool s_want_connect = false;
static int s_retry_count = 0;

static void lock() {
  if (s_mutex) xSemaphoreTake(s_mutex, portMAX_DELAY);
}

static void unlock() {
  if (s_mutex) xSemaphoreGive(s_mutex);
}

static bool load_nvs_creds(std::string& ssid, std::string& pass, bool& enabled) {
  nvs_handle_t h{};
  if (nvs_open(kNvsNs, NVS_READONLY, &h) != ESP_OK) {
    enabled = false;
    return false;
  }
  uint8_t en = 0;
  if (nvs_get_u8(h, "enabled", &en) == ESP_OK) {
    enabled = (en != 0);
  }
  char sbuf[33]{};
  size_t slen = sizeof(sbuf);
  bool has_ssid = (nvs_get_str(h, "ssid", sbuf, &slen) == ESP_OK && sbuf[0] != '\0');
  if (has_ssid) {
    ssid = sbuf;
    char pbuf[65]{};
    size_t plen = sizeof(pbuf);
    if (nvs_get_str(h, "pass", pbuf, &plen) == ESP_OK) {
      pass = pbuf;
    } else {
      pass.clear();
    }
    memset(pbuf, 0, sizeof(pbuf));
  }
  nvs_close(h);
  return has_ssid;
}

static void save_nvs_enabled(bool enabled) {
  nvs_handle_t h{};
  if (nvs_open(kNvsNs, NVS_READWRITE, &h) == ESP_OK) {
    nvs_set_u8(h, "enabled", enabled ? 1 : 0);
    nvs_commit(h);
    nvs_close(h);
  }
}

static void save_nvs_creds(const char* ssid, const char* pass) {
  nvs_handle_t h{};
  if (nvs_open(kNvsNs, NVS_READWRITE, &h) == ESP_OK) {
    nvs_set_str(h, "ssid", ssid ? ssid : "");
    nvs_set_str(h, "pass", pass ? pass : "");
    nvs_set_u8(h, "enabled", 1);
    nvs_commit(h);
    nvs_close(h);
  }
}

static void clear_nvs_creds() {
  nvs_handle_t h{};
  if (nvs_open(kNvsNs, NVS_READWRITE, &h) == ESP_OK) {
    nvs_erase_key(h, "ssid");
    nvs_erase_key(h, "pass");
    nvs_commit(h);
    nvs_close(h);
  }
}

static void apply_sta_config_and_connect(const std::string& ssid, const std::string& pass) {
  wifi_config_t cfg{};
  size_t slen = std::min<size_t>(ssid.size(), sizeof(cfg.sta.ssid) - 1);
  memcpy(cfg.sta.ssid, ssid.data(), slen);
  if (!pass.empty()) {
    size_t plen = std::min<size_t>(pass.size(), sizeof(cfg.sta.password) - 1);
    memcpy(cfg.sta.password, pass.data(), plen);
    cfg.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
  } else {
    cfg.sta.threshold.authmode = WIFI_AUTH_OPEN;
  }
  cfg.sta.pmf_cfg.capable = true;
  cfg.sta.pmf_cfg.required = false;

  esp_wifi_set_config(WIFI_IF_STA, &cfg);
  // Zero temporary stack copy of password
  memset(&cfg, 0, sizeof(cfg));
  esp_wifi_connect();
}

static void on_wifi_event(void*, esp_event_base_t base, int32_t id, void* data) {
  if (base == WIFI_EVENT) {
    switch (id) {
      case WIFI_EVENT_STA_START: {
        bool do_conn = false;
        std::string ssid, pass;
        lock();
        if (s_want_connect && !s_target_ssid.empty()) {
          do_conn = true;
          ssid = s_target_ssid;
          pass = s_target_pass;
          s_snap.status = WifiStatus::Connecting;
          s_snap.current_ssid = ssid;
        }
        unlock();
        if (do_conn) {
          apply_sta_config_and_connect(ssid, pass);
        }
        std::fill(pass.begin(), pass.end(), '\0');
        break;
      }

      case WIFI_EVENT_STA_CONNECTED: {
        // SPEC_V2 4.3: L2 associated does NOT equal IP obtained!
        auto* ev = static_cast<wifi_event_sta_connected_t*>(data);
        lock();
        s_snap.l2_connected = true;
        s_snap.status = WifiStatus::Connecting;
        if (ev && ev->ssid_len > 0) {
          size_t n = std::min<size_t>(ev->ssid_len, sizeof(ev->ssid));
          s_snap.current_ssid.assign(reinterpret_cast<const char*>(ev->ssid), n);
        }
        unlock();
        ESP_LOGI(TAG, "STA L2 connected (awaiting DHCP IP)");
        break;
      }

      case WIFI_EVENT_STA_DISCONNECTED: {
        auto* ev = static_cast<wifi_event_sta_disconnected_t*>(data);
        bool retry = false;
        std::string ssid, pass;
        lock();
        s_snap.l2_connected = false;
        s_snap.ip_str.clear();
        s_snap.rssi = 0;
        s_snap.last_disconnect_reason = ev ? ev->reason : 0;
        if (s_wifi_started && s_want_connect && !s_target_ssid.empty() && s_retry_count < kMaxAutoRetries) {
          ++s_retry_count;
          retry = true;
          ssid = s_target_ssid;
          pass = s_target_pass;
          s_snap.status = WifiStatus::Connecting;
        } else {
          s_snap.status = s_wifi_started ? WifiStatus::Disconnected : WifiStatus::Off;
        }
        unlock();
        ESP_LOGW(TAG, "STA disconnected (reason=%u, retry=%d)",
                 ev ? static_cast<unsigned>(ev->reason) : 0u, retry ? 1 : 0);
        std::fill(pass.begin(), pass.end(), '\0');
        if (retry) {
          esp_wifi_connect();
        }
        break;
      }

      case WIFI_EVENT_SCAN_DONE: {
        uint16_t ap_num = 0;
        esp_wifi_scan_get_ap_num(&ap_num);
        uint16_t take = std::min<uint16_t>(ap_num, kMaxScanAps);
        std::vector<ApInfo> list;
        if (take > 0) {
          auto* recs = static_cast<wifi_ap_record_t*>(calloc(take, sizeof(wifi_ap_record_t)));
          if (recs) {
            uint16_t got = take;
            if (esp_wifi_scan_get_ap_records(&got, recs) == ESP_OK) {
              list.reserve(got);
              for (uint16_t i = 0; i < got; ++i) {
                if (recs[i].ssid[0] == '\0') continue;
                ApInfo ap;
                ap.ssid = reinterpret_cast<const char*>(recs[i].ssid);
                ap.rssi = recs[i].rssi;
                ap.authmode = recs[i].authmode;
                list.push_back(std::move(ap));
              }
            }
            free(recs);
          }
        }
        esp_wifi_clear_ap_list();

        lock();
        s_aps = std::move(list);
        s_snap.scanning = false;
        unlock();
        ESP_LOGI(TAG, "Scan done: total=%u stored=%u",
                 static_cast<unsigned>(ap_num), static_cast<unsigned>(s_aps.size()));
        break;
      }

      default:
        break;
    }
  } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
    auto* ev = static_cast<ip_event_got_ip_t*>(data);
    char ip_buf[20]{};
    if (ev) {
      snprintf(ip_buf, sizeof(ip_buf), IPSTR, IP2STR(&ev->ip_info.ip));
    }
    wifi_ap_record_t ap{};
    int8_t rssi = 0;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
      rssi = ap.rssi;
    }

    lock();
    s_retry_count = 0;
    s_snap.l2_connected = true;
    s_snap.status = WifiStatus::ConnectedIp;
    s_snap.ip_str = ip_buf;
    s_snap.rssi = rssi;
    unlock();
    ESP_LOGI(TAG, "STA got IP: %s (RSSI %d dBm)", ip_buf, static_cast<int>(rssi));
  }
}

static bool ensure_wifi_started() {
  if (!s_stack_inited) {
    esp_err_t err = esp_netif_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return false;
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return false;
    s_sta_netif = esp_netif_create_default_wifi_sta();
    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &on_wifi_event, nullptr);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &on_wifi_event, nullptr);
    s_stack_inited = true;
  }

  if (!s_wifi_inited) {
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    cfg.nvs_enable = 0;
    if (esp_wifi_init(&cfg) != ESP_OK) {
      ESP_LOGE(TAG, "esp_wifi_init failed");
      return false;
    }
    esp_wifi_set_storage(WIFI_STORAGE_RAM);
    esp_wifi_set_mode(WIFI_MODE_STA);
    s_wifi_inited = true;
  }

  if (!s_wifi_started) {
    if (esp_wifi_start() != ESP_OK) {
      ESP_LOGE(TAG, "esp_wifi_start failed");
      return false;
    }
    s_wifi_started = true;
  }
  return true;
}

void init() {
  if (!s_mutex) {
    s_mutex = xSemaphoreCreateMutex();
  }

  esp_err_t err = nvs_flash_init();
  if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    nvs_flash_erase();
    nvs_flash_init();
  }

  std::string ssid, pass;
  bool enabled = false;
  bool has_creds = load_nvs_creds(ssid, pass, enabled);

  lock();
  s_snap = WifiSnapshot{};
  s_snap.enabled = enabled;
  s_snap.has_saved_creds = has_creds;
  if (has_creds) {
    s_target_ssid = ssid;
    s_target_pass = pass;
    s_snap.current_ssid = ssid;
  }
  s_snap.status = enabled ? WifiStatus::Disconnected : WifiStatus::Off;
  unlock();

  // Scrub temporary stack copies
  std::fill(pass.begin(), pass.end(), '\0');

  if (enabled) {
    set_enabled(true);
  }
}

WifiSnapshot snapshot() {
  lock();
  WifiSnapshot copy = s_snap;
  unlock();
  return copy;
}

bool set_enabled(bool enable) {
  save_nvs_enabled(enable);
  if (enable) {
    lock();
    s_snap.enabled = true;
    s_snap.status = WifiStatus::Disconnected;
    if (s_snap.has_saved_creds && !s_target_ssid.empty()) {
      s_want_connect = true;
      s_retry_count = 0;
    }
    unlock();
    if (!ensure_wifi_started()) {
      lock();
      s_snap.enabled = false;
      s_snap.status = WifiStatus::Off;
      unlock();
      return false;
    }
    return true;
  } else {
    lock();
    s_want_connect = false;
    s_snap.enabled = false;
    s_snap.scanning = false;
    s_snap.l2_connected = false;
    s_snap.status = WifiStatus::Off;
    s_snap.ip_str.clear();
    s_snap.rssi = 0;
    unlock();
    if (s_wifi_started) {
      esp_wifi_scan_stop();
      esp_wifi_disconnect();
      esp_wifi_stop();
      s_wifi_started = false;
    }
    return true;
  }
}

bool start_scan() {
  if (!snapshot().enabled) {
    if (!set_enabled(true)) return false;
  } else if (!ensure_wifi_started()) {
    return false;
  }

  lock();
  if (s_snap.scanning) {
    unlock();
    return true;
  }
  s_snap.scanning = true;
  unlock();

  wifi_scan_config_t sc{};
  sc.show_hidden = false;
  sc.scan_type = WIFI_SCAN_TYPE_ACTIVE;
  esp_err_t err = esp_wifi_scan_start(&sc, false);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "esp_wifi_scan_start failed: %s", esp_err_to_name(err));
    lock();
    s_snap.scanning = false;
    unlock();
    return false;
  }
  return true;
}

std::vector<ApInfo> scan_results() {
  lock();
  std::vector<ApInfo> copy = s_aps;
  unlock();
  return copy;
}

bool connect_with_credentials(const char* ssid, const char* password, bool save_to_nvs) {
  if (!ssid || !ssid[0]) return false;

  if (save_to_nvs) {
    save_nvs_creds(ssid, password ? password : "");
  } else {
    save_nvs_enabled(true);
  }

  lock();
  s_target_ssid = ssid;
  s_target_pass = password ? password : "";
  s_want_connect = true;
  s_retry_count = 0;
  s_snap.enabled = true;
  s_snap.has_saved_creds = save_to_nvs || s_snap.has_saved_creds;
  s_snap.current_ssid = ssid;
  s_snap.l2_connected = false;
  s_snap.ip_str.clear();
  s_snap.rssi = 0;
  s_snap.status = WifiStatus::Connecting;
  unlock();

  ESP_LOGI(TAG, "Connecting to SSID '%s' (credentials saved=%d)", ssid, save_to_nvs ? 1 : 0);

  if (!ensure_wifi_started()) return false;
  std::string local_ssid;
  std::string local_pass;
  lock();
  local_ssid = s_target_ssid;
  local_pass = s_target_pass;
  unlock();
  esp_wifi_disconnect();
  apply_sta_config_and_connect(local_ssid, local_pass);
  std::fill(local_pass.begin(), local_pass.end(), '\0');
  return true;
}

bool reconnect_saved() {
  std::string ssid, pass;
  bool en = false;
  if (!load_nvs_creds(ssid, pass, en) || ssid.empty()) {
    return false;
  }
  bool ok = connect_with_credentials(ssid.c_str(), pass.c_str(), false);
  std::fill(pass.begin(), pass.end(), '\0');
  return ok;
}

void disconnect() {
  lock();
  s_want_connect = false;
  s_snap.l2_connected = false;
  s_snap.ip_str.clear();
  s_snap.rssi = 0;
  s_snap.status = s_wifi_started ? WifiStatus::Disconnected : WifiStatus::Off;
  unlock();
  if (s_wifi_started) {
    esp_wifi_disconnect();
  }
}

void forget_network() {
  clear_nvs_creds();
  lock();
  std::fill(s_target_pass.begin(), s_target_pass.end(), '\0');
  s_target_pass.clear();
  s_target_ssid.clear();
  s_want_connect = false;
  s_snap.has_saved_creds = false;
  s_snap.current_ssid.clear();
  s_snap.l2_connected = false;
  s_snap.ip_str.clear();
  s_snap.rssi = 0;
  s_snap.status = s_wifi_started ? WifiStatus::Disconnected : WifiStatus::Off;
  unlock();
  if (s_wifi_started) {
    esp_wifi_disconnect();
  }
  ESP_LOGI(TAG, "Cleared saved Wi-Fi credentials");
}

void refresh_rssi() {
  if (snapshot().status != WifiStatus::ConnectedIp) return;
  wifi_ap_record_t ap{};
  if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
    lock();
    s_snap.rssi = ap.rssi;
    unlock();
  }
}

}  // namespace net
