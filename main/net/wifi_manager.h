#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include "esp_wifi_types.h"

namespace net {

enum class WifiStatus : uint8_t {
  Off = 0,
  Disconnected,
  Connecting,   // Connecting or L2 associated awaiting IP
  ConnectedIp,  // IP_EVENT_STA_GOT_IP received
};

struct ApInfo {
  std::string ssid;
  int8_t rssi = -127;
  wifi_auth_mode_t authmode = WIFI_AUTH_OPEN;
};

struct WifiSnapshot {
  bool enabled = false;
  WifiStatus status = WifiStatus::Off;
  bool l2_connected = false;
  bool scanning = false;
  bool has_saved_creds = false;
  std::string current_ssid;
  std::string ip_str;
  int8_t rssi = 0;
  uint8_t last_disconnect_reason = 0;
};

void init();
WifiSnapshot snapshot();

bool set_enabled(bool enable);
bool start_scan();
std::vector<ApInfo> scan_results();

bool connect_with_credentials(const char* ssid, const char* password, bool save_to_nvs);
bool reconnect_saved();
void disconnect();
void forget_network();

void refresh_rssi();

}  // namespace net
