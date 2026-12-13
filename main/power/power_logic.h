#pragma once

#include <cmath>
#include <cstdint>

namespace power {

enum class SleepAudioState : uint8_t {
  Idle = 0,
  Connecting = 1,
  Buffering = 2,
  Playing = 3,
  Paused = 4,
  Recording = 5,
  Error = 6,
};

// Connecting, Buffering, Playing, and Paused belong to an active playback session,
// so transient radio stalls/reconnects MUST NOT clear or restart the sleep countdown.
inline bool is_sleep_playback_state(SleepAudioState s) {
  return s == SleepAudioState::Connecting ||
         s == SleepAudioState::Buffering ||
         s == SleepAudioState::Playing ||
         s == SleepAudioState::Paused;
}

inline int64_t next_sleep_deadline_us(SleepAudioState s,
                                      int64_t cur_deadline_us,
                                      int64_t now_us,
                                      uint16_t sleep_minutes) {
  if (!is_sleep_playback_state(s) || sleep_minutes == 0) {
    return 0;
  }
  if (cur_deadline_us == 0 && s == SleepAudioState::Playing) {
    return now_us + static_cast<int64_t>(sleep_minutes) * 60LL * 1000000LL;
  }
  return cur_deadline_us;
}

struct ImuSample {
  bool valid = false;
  float ax = 0.0f;
  float ay = 0.0f;
  float az = 0.0f;
  float gx = 0.0f;
  float gy = 0.0f;
  float gz = 0.0f;
};

// Pure pickup-motion detector for one IMU sample while screen is dimmed or off.
// Triggers on any of:
//  - Gyroscope angular velocity >= 38 deg/s
//  - Linear lift/movement acceleration impulse >= 0.14 g (without an upper clamp that rejects lifts)
//  - Step tilt >= ~10 deg vs previous sample
//  - Cumulative tilt >= ~15 deg vs resting pose captured before dim/screen-off
inline bool is_pickup_motion_sample(const ImuSample& prev,
                                    const ImuSample& rest,
                                    const ImuSample& cur) {
  if (!cur.valid) return false;
  const float m_cur = std::sqrt(cur.ax * cur.ax + cur.ay * cur.ay + cur.az * cur.az);
  if (m_cur < 0.25f) return false;

  const float gyro_mag = std::sqrt(cur.gx * cur.gx + cur.gy * cur.gy + cur.gz * cur.gz);
  if (gyro_mag >= 38.0f) return true;

  if (std::fabs(m_cur - 1.0f) >= 0.14f) return true;

  if (prev.valid) {
    const float dax = cur.ax - prev.ax;
    const float day = cur.ay - prev.ay;
    const float daz = cur.az - prev.az;
    if ((dax * dax + day * day + daz * daz) >= (0.14f * 0.14f)) return true;

    const float m_prev = std::sqrt(prev.ax * prev.ax + prev.ay * prev.ay + prev.az * prev.az);
    if (m_prev >= 0.25f) {
      const float dot_prev = (prev.ax * cur.ax + prev.ay * cur.ay + prev.az * cur.az) / (m_prev * m_cur);
      if (dot_prev < 0.985f) return true;
    }
  }

  if (rest.valid) {
    const float m_rest = std::sqrt(rest.ax * rest.ax + rest.ay * rest.ay + rest.az * rest.az);
    if (m_rest >= 0.25f) {
      const float dot_rest = (rest.ax * cur.ax + rest.ay * cur.ay + rest.az * cur.az) / (m_rest * m_cur);
      if (dot_rest < 0.965f) return true;
    }
  }
  return false;
}

}  // namespace power
