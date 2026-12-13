#include "board/board.h"

#include <M5Unified.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include "driver/gpio.h"
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

namespace board {

static const char* TAG = "board";
static bool s_screen_on = true;
static uint8_t s_last_pct = 60;
static SemaphoreHandle_t s_i2c_mtx = nullptr;

void i2c_lock() {
  if (s_i2c_mtx) {
    xSemaphoreTake(s_i2c_mtx, portMAX_DELAY);
  }
}

void i2c_unlock() {
  if (s_i2c_mtx) {
    xSemaphoreGive(s_i2c_mtx);
  }
}

void codec_off() {
  i2c_lock();
  auto& i2c = M5.In_I2C;
  static constexpr uint8_t kEs8311Addr = 0x18;
  static constexpr uint32_t kFreq = 100000;
  static const uint8_t kSeq[][2] = {
      {0x32, 0x00},
      {0x31, 0x60},
      {0x12, 0x02},
      {0x13, 0x00},
      {0x0E, 0x6A},
      {0x0D, 0xFC},
      {0x00, 0x00},
  };
  for (const auto& reg : kSeq) {
    i2c.writeRegister8(kEs8311Addr, reg[0], reg[1], kFreq);
  }
  i2c_unlock();
}

bool init() {
  if (!s_i2c_mtx) {
    s_i2c_mtx = xSemaphoreCreateMutex();
  }
  auto cfg = M5.config();
  cfg.internal_spk = false;
  cfg.internal_mic = false;
  cfg.internal_imu = true;
  cfg.internal_rtc = false;
  cfg.led_brightness = 0;

  M5.begin(cfg);
  // M5Unified 0.2.23 drives GPIO46 high as POWER_HOLD before board autodetect;
  // on Cardputer-ADV GPIO46 is ES8311 ASDOUT (I2S MIC input), so release it cleanly.
  gpio_reset_pin(GPIO_NUM_46);
  gpio_set_direction(GPIO_NUM_46, GPIO_MODE_INPUT);
  gpio_set_pull_mode(GPIO_NUM_46, GPIO_PULLDOWN_ONLY);
  codec_off();

  if (!usb_serial_jtag_is_driver_installed()) {
    usb_serial_jtag_driver_config_t ucfg = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    ucfg.rx_buffer_size = 1024;
    ucfg.tx_buffer_size = 1024;
    esp_err_t uerr = usb_serial_jtag_driver_install(&ucfg);
    if (uerr == ESP_OK || uerr == ESP_ERR_INVALID_STATE) {
      usb_serial_jtag_vfs_use_driver();
    }
  } else {
    usb_serial_jtag_vfs_use_driver();
  }

  if (M5.Led.isEnabled()) {
    M5.Led.setBrightness(0);
    M5.Led.setAllColor(0, 0, 0);
    M5.Led.display();
  }

  uint8_t target_rot = 1;
  uint8_t off_rot = 0;
  if (auto* panel = M5.Display.getPanel()) {
    off_rot = panel->config().offset_rotation & 3;
    target_rot = static_cast<uint8_t>((4 + 1 - off_rot) & 3);
  }
  M5.Display.setRotation(target_rot);
  M5.Display.setColorDepth(16);
  M5.Display.setTextWrap(false, false);
  set_backlight_pct(s_last_pct);

  ESP_LOGI(TAG, "Board init: board=%d rot=%u off_rot=%u display=%dx%d imu=%d(%d)",
           static_cast<int>(M5.getBoard()),
           static_cast<unsigned>(target_rot),
           static_cast<unsigned>(off_rot),
           M5.Display.width(),
           M5.Display.height(),
           M5.Imu.isEnabled() ? 1 : 0,
           static_cast<int>(M5.Imu.getType()));
  return true;
}

void set_backlight_pct(uint8_t pct) {
  pct = std::min<uint8_t>(pct, 100);
  if (pct > 0) {
    s_last_pct = pct;
  }
  if (!s_screen_on && pct > 0) {
    return;
  }
  uint8_t raw = static_cast<uint8_t>((static_cast<uint16_t>(pct) * 255) / 100);
  M5.Display.setBrightness(raw);
}

void set_screen_power(bool on, uint8_t restore_pct) {
  if (on == s_screen_on) {
    if (on) set_backlight_pct(restore_pct);
    return;
  }
  s_screen_on = on;
  if (on) {
    M5.Display.wakeup();
    set_backlight_pct(restore_pct > 0 ? restore_pct : s_last_pct);
  } else {
    M5.Display.setBrightness(0);
    M5.Display.sleep();
  }
}

bool is_screen_on() {
  return s_screen_on;
}

BatteryInfo read_battery() {
  const int32_t raw_mv = M5.Power.getBatteryVoltage();
  const int32_t raw_lvl = M5.Power.getBatteryLevel();
  const auto chg = M5.Power.isCharging();
  int raw_chg = 2;  // unknown
  if (chg == m5::Power_Class::is_charging_t::is_charging) {
    raw_chg = 1;
  } else if (chg == m5::Power_Class::is_charging_t::is_discharging) {
    raw_chg = 0;
  }
  const bool usb_conn = usb_serial_jtag_is_connected();
  return classify_battery_reading(raw_mv, raw_lvl, raw_chg, usb_conn);
}

ImuData read_imu() {
  ImuData out{};
  if (!M5.Imu.isEnabled()) {
    return out;
  }
  i2c_lock();
  M5.Imu.update();
  M5.Imu.getAccel(&out.ax, &out.ay, &out.az);
  M5.Imu.getGyro(&out.gx, &out.gy, &out.gz);
  M5.Imu.getTemp(&out.temp_c);
  i2c_unlock();
  out.valid = !std::isnan(out.ax) && !std::isnan(out.ay) && !std::isnan(out.az);
  return out;
}

void log_heap_stats(const char* tag) {
  size_t free_internal = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  size_t largest_block = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
  size_t min_free = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
  ESP_LOGI(TAG, "[heap:%s] free=%u largest=%u min_free=%u",
           tag ? tag : "tick",
           static_cast<unsigned>(free_internal),
           static_cast<unsigned>(largest_block),
           static_cast<unsigned>(min_free));
}

}  // namespace board
