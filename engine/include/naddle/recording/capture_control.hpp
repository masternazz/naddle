#pragma once

#include <atomic>
#include <chrono>
#include <naddle/capture/frame_source.hpp>
#include <optional>
#include <span>
#include <vector>

namespace naddle::recording {

// A stable display source ID or a freshly enumerated window source ID. The native handle is
// deliberately never stored here; FrameSource resolves the ID at the moment recording starts.
struct ReplayCaptureTarget {
  capture::FrameSourceTarget target;

  [[nodiscard]] bool valid() const noexcept;
};

enum class ReplayPrivacyMode : std::uint8_t {
  live,
  black_video_microphone_only,
  pause_all,
};

enum class ReplayCaptureHealth : std::uint8_t {
  stopped,
  running,
  target_lost,
  capture_failed,
  encoder_failed,
};

enum class PrivacyVideoOutput : std::uint8_t {
  live,
  black,
  none,
};

// The worker consumes this snapshot once per output tick. Audio permissions are intentionally
// per-track: black privacy protects desktop content while preserving the user's microphone.
struct PrivacyOutputPlan {
  PrivacyVideoOutput video{PrivacyVideoOutput::live};
  bool system_audio{true};
  bool microphone_audio{true};
  bool voice_audio{true};
};

[[nodiscard]] PrivacyOutputPlan privacy_output_plan(ReplayPrivacyMode mode) noexcept;

struct PrivacyTransition {
  ReplayPrivacyMode mode{ReplayPrivacyMode::live};
  std::chrono::nanoseconds at{};
};

// Audio packets are dropped when they span any policy boundary. This intentionally treats a
// packet crossing a black-video, pause, or resume boundary as unsafe rather than attempting to
// split samples after the fact.
[[nodiscard]] bool audio_packet_crosses_privacy_transition(
    std::span<const PrivacyTransition> transitions, std::chrono::nanoseconds start,
    std::chrono::nanoseconds end) noexcept;

// Collapses detailed Windows capture-source states into the recorder contract. Callers retain
// detailed errors locally; UI/IPC can safely expose only this coarse health state.
[[nodiscard]] ReplayCaptureHealth replay_capture_health(capture::FrameSourceState state) noexcept;

// A lock-free mode holder for focus-polling/control threads and the recorder worker.
class ReplayPrivacyControl final {
 public:
  [[nodiscard]] bool set_mode(ReplayPrivacyMode mode) noexcept;
  [[nodiscard]] ReplayPrivacyMode mode() const noexcept;
  [[nodiscard]] PrivacyOutputPlan output_plan() const noexcept;

 private:
  std::atomic<ReplayPrivacyMode> mode_{ReplayPrivacyMode::live};
};

// Converts QPC-domain source timestamps to replay time. pause/resume excludes wall-clock time
// from the encoded stream, preventing a resume from creating a catch-up burst or false duration.
class ReplayTimelineClock final {
 public:
  using Timestamp = std::chrono::nanoseconds;

  void reset(Timestamp source_epoch) noexcept;
  void pause(Timestamp source_time) noexcept;
  void resume(Timestamp source_time) noexcept;
  [[nodiscard]] std::optional<Timestamp> map(Timestamp source_time) const noexcept;

 private:
  struct PauseInterval {
    Timestamp started{};
    Timestamp ended{};
  };

  Timestamp epoch_{};
  Timestamp paused_at_{};
  std::vector<PauseInterval> pauses_;
  bool initialized_{};
  bool paused_{};
};

}  // namespace naddle::recording
