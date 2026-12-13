#pragma once

#include <cstdint>
#include "board/battery_logic.h"

namespace board {

struct ImuData {
  bool valid = false;
  float ax = 0.0f;
  float ay = 0.0f;
  float az = 0.0f;
  float gx = 0.0f;
  float gy = 0.0f;
  float gz = 0.0f;
  float temp_c = 0.0f;
};

// Initialize M5Unified, display, IMU, RGB LED off, and immediately power down ES8311 codec.
bool init();

// Explicit ES8311 shutdown sequence (0x18) required at boot and after audio stops.
void codec_off();

// Thread-safe guard for shared internal I2C bus (M5.In_I2C: TCA8418, BMI270, ES8311).
void i2c_lock();
void i2c_unlock();

// Backlight percentage (0..100) and screen sleep/wake control.
void set_backlight_pct(uint8_t pct);
void set_screen_power(bool on, uint8_t restore_pct);
bool is_screen_on();

// Sensors
BatteryInfo read_battery();
ImuData read_imu();

// Periodic internal SRAM heap statistics logger.
void log_heap_stats(const char* tag);

}  // namespace board
