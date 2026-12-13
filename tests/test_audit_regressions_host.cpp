#include <cassert>
#include <cstdio>
#include <cstring>

#include "ambient/ambient_state_logic.h"
#include "board/battery_logic.h"
#include "power/power_logic.h"

using namespace ambient;
using namespace board;
using namespace power;

static void test_ambient_continuous_and_rapid_switching() {
  // 1. Stopped initially, preview track 1
  EngineAmbientSnapshot eng{};
  auto v = resolve_ambient_view(eng, 1, 1);
  assert(v.display_id == 1);
  assert(v.display_state == AmbientDisplayState::Stopped);
  assert(!v.engine_owns_display);

  // 2. Playing track 1 confirmed
  eng.source = EngineSourceCode::Ambient;
  eng.state = EngineStateCode::Playing;
  eng.active_ambient_id = 1;
  eng.requested_ambient_id = 1;
  v = resolve_ambient_view(eng, 1, 1);
  assert(v.display_id == 1);
  assert(v.display_state == AmbientDisplayState::Playing);
  assert(v.engine_owns_display);

  // 3. User selects track 2 in list -> async Buffering (active_ambient_id still 1 until audio_task finishes)
  eng.state = EngineStateCode::Buffering;
  eng.requested_ambient_id = 2;
  v = resolve_ambient_view(eng, 2, 1);
  assert(v.display_id == 2);
  assert(v.display_state == AmbientDisplayState::Switching);
  assert(authoritative_ambient_id(eng) == 2);

  // 4. Rapid switch: before track 2 finishes, user requests track 3 -> track 5
  eng.requested_ambient_id = 3;
  v = resolve_ambient_view(eng, 3, 1);
  assert(v.display_id == 3);
  assert(v.display_state == AmbientDisplayState::Switching);

  eng.requested_ambient_id = 5;
  v = resolve_ambient_view(eng, 5, 1);
  assert(v.display_id == 5);
  assert(v.display_state == AmbientDisplayState::Switching);
  assert(authoritative_ambient_id(eng) == 5);

  // 5. AudioEngine coalesces queue and confirms track 5 Playing
  eng.state = EngineStateCode::Playing;
  eng.active_ambient_id = 5;
  eng.requested_ambient_id = 5;
  v = resolve_ambient_view(eng, 1, 1);  // Even if stale preview_id were 1, engine is authoritative!
  assert(v.display_id == 5);
  assert(v.display_state == AmbientDisplayState::Playing);
  printf("  [PASS] test_ambient_continuous_and_rapid_switching\n");
}

static void test_ambient_list_cancel_and_reenter() {
  // Track 2 is confirmed playing
  EngineAmbientSnapshot eng{};
  eng.source = EngineSourceCode::Ambient;
  eng.state = EngineStateCode::Playing;
  eng.active_ambient_id = 2;
  eng.requested_ambient_id = 2;

  // User opens list, scrolls cursor to track 6, then presses Back (cancel without OK)
  // preview_id was not changed or even if touched, Now-Playing MUST display track 2!
  auto v = resolve_ambient_view(eng, 6, 1);
  assert(v.display_id == 2);
  assert(v.display_state == AmbientDisplayState::Playing);
  assert(authoritative_ambient_id(eng) == 2);

  // User switches to track 4 (async Buffering while active_ambient_id is still 2),
  // immediately exits Ambient screen and re-enters Ambient screen:
  eng.state = EngineStateCode::Buffering;
  eng.requested_ambient_id = 4;
  assert(authoritative_ambient_id(eng) == 4);  // Must NOT revert to 2!
  v = resolve_ambient_view(eng, authoritative_ambient_id(eng), 1);
  assert(v.display_id == 4);
  assert(v.display_state == AmbientDisplayState::Switching);
  printf("  [PASS] test_ambient_list_cancel_and_reenter\n");
}

static void test_ambient_failure_and_pause_resume() {
  // 1. Track 3 fails to open (missing WAV) -> active_ambient_id=0, requested_ambient_id=3, state=Error
  EngineAmbientSnapshot eng{};
  eng.source = EngineSourceCode::Ambient;
  eng.state = EngineStateCode::Error;
  eng.active_ambient_id = 0;
  eng.requested_ambient_id = 3;
  eng.error_key = "文件缺失";

  auto v = resolve_ambient_view(eng, 1, 1);
  assert(v.display_id == 3);
  assert(v.display_state == AmbientDisplayState::Error);
  assert(v.error_key != nullptr && std::strcmp(v.error_key, "文件缺失") == 0);
  assert(!is_ambient_playing_or_paused(eng));
  assert(authoritative_ambient_id(eng) == 3);

  // 2. Track 7 (White noise) starts, pauses, resumes
  eng.state = EngineStateCode::Playing;
  eng.active_ambient_id = 7;
  eng.requested_ambient_id = 7;
  eng.error_key = nullptr;
  assert(is_ambient_playing_or_paused(eng));
  v = resolve_ambient_view(eng, 7, 1);
  assert(v.display_id == 7 && v.display_state == AmbientDisplayState::Playing);

  eng.state = EngineStateCode::Paused;
  assert(is_ambient_playing_or_paused(eng));
  v = resolve_ambient_view(eng, 1, 1);
  assert(v.display_id == 7 && v.display_state == AmbientDisplayState::Paused);

  eng.state = EngineStateCode::Playing;
  v = resolve_ambient_view(eng, 1, 1);
  assert(v.display_id == 7 && v.display_state == AmbientDisplayState::Playing);
  printf("  [PASS] test_ambient_failure_and_pause_resume\n");
}

static void test_ambient_non_interference_with_stage3_recorder() {
  // Stage 3 recording playback is active
  EngineAmbientSnapshot eng{};
  eng.source = EngineSourceCode::RecordingPlayback;
  eng.state = EngineStateCode::Playing;
  eng.active_ambient_id = 0;
  eng.requested_ambient_id = 0;

  assert(!is_ambient_playing_or_paused(eng));
  assert(authoritative_ambient_id(eng) == 0);
  auto v = resolve_ambient_view(eng, 3, 1);
  assert(v.display_id == 3);
  assert(v.display_state == AmbientDisplayState::Stopped);
  assert(!v.engine_owns_display);

  // Stage 3 active recording capture
  eng.source = EngineSourceCode::RecordingCapture;
  eng.state = EngineStateCode::Recording;
  assert(!is_ambient_playing_or_paused(eng));
  assert(authoritative_ambient_id(eng) == 0);
  printf("  [PASS] test_ambient_non_interference_with_stage3_recorder\n");
}

static void test_battery_classification_and_usb_separation() {
  // 1. Typical Cardputer-ADV reading: valid ADC voltage, unknown charging (no PMIC), USB connected
  auto b = classify_battery_reading(4020, 85, 2, true);
  assert(b.valid);
  assert(b.voltage_mv == 4020);
  assert(b.level_pct == 85);
  assert(b.charge_state == ChargeState::Unknown);
  assert(!b.charging_known);
  assert(!b.is_charging);     // MUST NOT equate USB connected with charging!
  assert(b.usb_connected);

  // 2. Read failure / 0 mV -> MUST report invalid/unknown, NEVER 0%
  b = classify_battery_reading(0, 0, 2, false);
  assert(!b.valid);
  assert(b.level_pct == -1);
  assert(b.voltage_mv == 0);
  assert(b.charge_state == ChargeState::Unknown);

  // 3. Out-of-range voltage (1200 mV or 6000 mV) or negative level -> invalid
  assert(!classify_battery_reading(1200, 0, 2, false).valid);
  assert(!classify_battery_reading(6000, 100, 2, true).valid);
  assert(!classify_battery_reading(3900, -1, 2, false).valid);

  // 4. Hardware-supported charging / discharging states
  b = classify_battery_reading(4100, 95, 1, true);
  assert(b.valid && b.charging_known && b.is_charging && b.charge_state == ChargeState::Charging);

  b = classify_battery_reading(3750, 56, 0, false);
  assert(b.valid && b.charging_known && !b.is_charging && b.charge_state == ChargeState::Discharging);
  printf("  [PASS] test_battery_classification_and_usb_separation\n");
}

static void test_battery_screen_refresh_never_wakes_screen() {
  // Screen OFF -> MUST NEVER refresh regardless of elapsed time
  assert(!should_refresh_battery_screen(false, false, true, 100000, 0, 1500));
  // In Help overlay -> do not overwrite help screen
  assert(!should_refresh_battery_screen(true, true, true, 100000, 0, 1500));
  // Different screen -> do not refresh
  assert(!should_refresh_battery_screen(true, false, false, 100000, 0, 1500));
  // Screen ON on Battery screen, interval not yet elapsed
  assert(!should_refresh_battery_screen(true, false, true, 2400, 1000, 1500));
  // Screen ON on Battery screen, interval elapsed (>=1500ms)
  assert(should_refresh_battery_screen(true, false, true, 2500, 1000, 1500));
  printf("  [PASS] test_battery_screen_refresh_never_wakes_screen\n");
}

static void test_pickup_motion_wake() {
  const ImuSample rest{true, 0.0f, 0.0f, 1.0f, 0.2f, -0.3f, 0.1f};

  // 1. Flat stationary desk noise -> NO trigger
  const ImuSample noise{true, 0.01f, -0.02f, 1.01f, 0.8f, -0.4f, 0.3f};
  assert(!is_pickup_motion_sample(rest, rest, noise));

  // 2. Vertical upward lift (>1.18g, previously falsely rejected!) -> trigger
  const ImuSample lift{true, 0.02f, 0.01f, 1.24f, 1.0f, 0.5f, 0.0f};
  assert(is_pickup_motion_sample(rest, rest, lift));

  // 3. Slow gradual tilt (5 deg per step, reaching 18 deg from rest) -> trigger via rest_imu!
  const ImuSample step2{true, 0.17f, 0.0f, 0.985f, 6.0f, 0.0f, 0.0f};   // ~10 deg
  const ImuSample step3{true, 0.31f, 0.0f, 0.951f, 8.0f, 0.0f, 0.0f};   // ~18 deg vs rest, only 8 deg vs step2!
  assert(is_pickup_motion_sample(step2, rest, step3));

  // 4. Wrist rotation via gyroscope (55 deg/s) -> trigger
  const ImuSample twist{true, 0.0f, 0.0f, 1.0f, 55.0f, 0.0f, 0.0f};
  assert(is_pickup_motion_sample(rest, rest, twist));

  printf("  [PASS] test_pickup_motion_wake\n");
}

static void test_sleep_timer_survives_radio_rebuffering() {
  const uint16_t sleep_min = 15;
  const int64_t t0 = 100'000'000LL;
  // 1. Connecting/Buffering before playback confirms Playing stays unarmed (0)
  int64_t dl = next_sleep_deadline_us(SleepAudioState::Connecting, 0, t0, sleep_min);
  assert(dl == 0);
  dl = next_sleep_deadline_us(SleepAudioState::Buffering, dl, t0 + 1'000'000LL, sleep_min);
  assert(dl == 0);

  // 2. Enters Playing -> arms exact 15:00 deadline
  const int64_t t_play = t0 + 2'000'000LL;
  dl = next_sleep_deadline_us(SleepAudioState::Playing, dl, t_play, sleep_min);
  const int64_t expected_dl = t_play + 15LL * 60LL * 1000000LL;
  assert(dl == expected_dl);

  // 3. Radio underrun/rebuffer -> Connecting -> Buffering -> Playing MUST preserve original deadline!
  dl = next_sleep_deadline_us(SleepAudioState::Buffering, dl, t_play + 35'000'000LL, sleep_min);
  assert(dl == expected_dl);
  dl = next_sleep_deadline_us(SleepAudioState::Connecting, dl, t_play + 36'000'000LL, sleep_min);
  assert(dl == expected_dl);
  dl = next_sleep_deadline_us(SleepAudioState::Buffering, dl, t_play + 38'000'000LL, sleep_min);
  assert(dl == expected_dl);
  dl = next_sleep_deadline_us(SleepAudioState::Playing, dl, t_play + 40'000'000LL, sleep_min);
  assert(dl == expected_dl);

  // 4. Explicit stop (Idle) or Error clears the deadline
  assert(next_sleep_deadline_us(SleepAudioState::Idle, dl, t_play + 50'000'000LL, sleep_min) == 0);
  assert(next_sleep_deadline_us(SleepAudioState::Error, dl, t_play + 50'000'000LL, sleep_min) == 0);
  assert(next_sleep_deadline_us(SleepAudioState::Recording, dl, t_play + 50'000'000LL, sleep_min) == 0);
  printf("  [PASS] test_sleep_timer_survives_radio_rebuffering\n");
}

int main() {
  printf("Running Stage 1-3 audit regression host tests...\n");
  test_ambient_continuous_and_rapid_switching();
  test_ambient_list_cancel_and_reenter();
  test_ambient_failure_and_pause_resume();
  test_ambient_non_interference_with_stage3_recorder();
  test_battery_classification_and_usb_separation();
  test_battery_screen_refresh_never_wakes_screen();
  test_pickup_motion_wake();
  test_sleep_timer_survives_radio_rebuffering();
  printf("ALL AUDIT REGRESSION HOST TESTS PASSED!\n");
  return 0;
}
