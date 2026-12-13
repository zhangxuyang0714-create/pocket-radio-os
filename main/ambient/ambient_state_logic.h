#pragma once

#include <algorithm>
#include <cstdint>

namespace ambient {

// Mirrors audio::AudioState / audio::SourceKind values without coupling host tests to ESP-IDF.
enum class EngineStateCode : uint8_t {
  Idle = 0,
  Connecting = 1,
  Buffering = 2,
  Playing = 3,
  Paused = 4,
  Recording = 5,
  Saving = 6,
  Stopping = 7,
  Error = 8,
};

enum class EngineSourceCode : uint8_t {
  None = 0,
  Ambient = 1,
  RecordingCapture = 2,
  RecordingPlayback = 3,
  Radio = 4,
  Synth = 5,
};

struct EngineAmbientSnapshot {
  EngineStateCode state = EngineStateCode::Idle;
  EngineSourceCode source = EngineSourceCode::None;
  int active_ambient_id = 0;     // Authoritative track confirmed by AudioEngine
  int requested_ambient_id = 0;  // Track requested via start_ambient() while transitioning
  const char* error_key = nullptr;
};

enum class AmbientDisplayState : uint8_t {
  Stopped = 0,
  Switching,
  Playing,
  Paused,
  Error,
};

struct AmbientScreenModel {
  bool list_mode = false;
  int list_cursor = 0;  // Browsing highlight index in list (0..count-1)
  int preview_id = 0;   // Selected ambient ID when stopped (not actively owned by engine)
};

struct AmbientResolvedView {
  int display_id = 0;
  AmbientDisplayState display_state = AmbientDisplayState::Stopped;
  const char* error_key = nullptr;
  bool engine_owns_display = false;
};

// Resolve authoritative track & playback state for the Ambient Now-Playing screen.
// Rule: AudioEngine's confirmed (or actively transitioning) Ambient state is authoritative.
// List cursor movement without confirmation MUST NOT alter the displayed playing track.
inline AmbientResolvedView resolve_ambient_view(const EngineAmbientSnapshot& eng,
                                                int preview_id,
                                                int fallback_first_id) {
  AmbientResolvedView out{};
  if (eng.source == EngineSourceCode::Ambient) {
    if (eng.state == EngineStateCode::Buffering) {
      out.display_id = (eng.requested_ambient_id > 0)
                           ? eng.requested_ambient_id
                           : ((eng.active_ambient_id > 0) ? eng.active_ambient_id : preview_id);
      if (out.display_id <= 0) out.display_id = fallback_first_id;
      out.display_state = AmbientDisplayState::Switching;
      out.engine_owns_display = true;
      return out;
    }
    if (eng.state == EngineStateCode::Playing && eng.active_ambient_id > 0) {
      out.display_id = eng.active_ambient_id;
      out.display_state = AmbientDisplayState::Playing;
      out.engine_owns_display = true;
      return out;
    }
    if (eng.state == EngineStateCode::Paused && eng.active_ambient_id > 0) {
      out.display_id = eng.active_ambient_id;
      out.display_state = AmbientDisplayState::Paused;
      out.engine_owns_display = true;
      return out;
    }
    if (eng.state == EngineStateCode::Error) {
      out.display_id = (eng.requested_ambient_id > 0)
                           ? eng.requested_ambient_id
                           : ((eng.active_ambient_id > 0) ? eng.active_ambient_id : preview_id);
      if (out.display_id <= 0) out.display_id = fallback_first_id;
      out.display_state = AmbientDisplayState::Error;
      out.error_key = eng.error_key;
      out.engine_owns_display = true;
      return out;
    }
  }

  out.display_id = (preview_id > 0) ? preview_id : fallback_first_id;
  out.display_state = AmbientDisplayState::Stopped;
  out.engine_owns_display = false;
  return out;
}

// Compute the authoritative ambient ID to sync cursor/preview when entering the Ambient screen.
inline int authoritative_ambient_id(const EngineAmbientSnapshot& eng) {
  if (eng.source != EngineSourceCode::Ambient) return 0;
  if (eng.state == EngineStateCode::Buffering || eng.state == EngineStateCode::Error) {
    return (eng.requested_ambient_id > 0) ? eng.requested_ambient_id : eng.active_ambient_id;
  }
  if (eng.state == EngineStateCode::Playing || eng.state == EngineStateCode::Paused) {
    return eng.active_ambient_id;
  }
  return 0;
}

// Returns true if the engine is currently playing or paused on an Ambient track specifically.
inline bool is_ambient_playing_or_paused(const EngineAmbientSnapshot& eng) {
  return eng.source == EngineSourceCode::Ambient &&
         (eng.state == EngineStateCode::Playing ||
          eng.state == EngineStateCode::Paused ||
          eng.state == EngineStateCode::Buffering);
}

}  // namespace ambient
