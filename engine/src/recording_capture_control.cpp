#include <naddle/recording/capture_control.hpp>

#include <algorithm>

namespace naddle::recording {

bool ReplayCaptureTarget::valid() const noexcept {
  if (target.source_id.empty()) {
    return false;
  }
  return target.kind == capture::FrameSourceTargetKind::Display ||
         target.kind == capture::FrameSourceTargetKind::Window;
}

PrivacyOutputPlan privacy_output_plan(const ReplayPrivacyMode mode) noexcept {
  switch (mode) {
    case ReplayPrivacyMode::live:
      return {};
    case ReplayPrivacyMode::black_video_microphone_only:
      return {.video = PrivacyVideoOutput::black,
              .system_audio = false,
              .microphone_audio = true,
              .voice_audio = false};
    case ReplayPrivacyMode::pause_all:
      return {.video = PrivacyVideoOutput::none,
              .system_audio = false,
              .microphone_audio = false,
              .voice_audio = false};
  }
  return {};
}

bool audio_packet_crosses_privacy_transition(const std::span<const PrivacyTransition> transitions,
                                             const std::chrono::nanoseconds start,
                                             const std::chrono::nanoseconds end) noexcept {
  return std::ranges::any_of(transitions, [start, end](const PrivacyTransition& transition) {
    return transition.at > start && transition.at < end;
  });
}

ReplayCaptureHealth replay_capture_health(const capture::FrameSourceState state) noexcept {
  switch (state) {
    case capture::FrameSourceState::Running:
      return ReplayCaptureHealth::running;
    case capture::FrameSourceState::TargetClosed:
      return ReplayCaptureHealth::target_lost;
    case capture::FrameSourceState::DeviceLost:
    case capture::FrameSourceState::Failed:
      return ReplayCaptureHealth::capture_failed;
    case capture::FrameSourceState::Stopped:
    case capture::FrameSourceState::Starting:
      return ReplayCaptureHealth::stopped;
  }
  return ReplayCaptureHealth::capture_failed;
}

bool ReplayPrivacyControl::set_mode(const ReplayPrivacyMode mode) noexcept {
  ReplayPrivacyMode expected = mode_.load(std::memory_order_relaxed);
  while (expected != mode) {
    if (mode_.compare_exchange_weak(expected, mode, std::memory_order_release,
                                    std::memory_order_relaxed)) {
      return true;
    }
  }
  return false;
}

ReplayPrivacyMode ReplayPrivacyControl::mode() const noexcept {
  return mode_.load(std::memory_order_acquire);
}

PrivacyOutputPlan ReplayPrivacyControl::output_plan() const noexcept {
  return privacy_output_plan(mode());
}

void ReplayTimelineClock::reset(const Timestamp source_epoch) noexcept {
  epoch_ = source_epoch;
  paused_at_ = Timestamp::zero();
  pauses_.clear();
  initialized_ = true;
  paused_ = false;
}

void ReplayTimelineClock::pause(const Timestamp source_time) noexcept {
  if (!initialized_ || paused_ || source_time < epoch_) {
    return;
  }
  paused_at_ = source_time;
  paused_ = true;
}

void ReplayTimelineClock::resume(const Timestamp source_time) noexcept {
  if (!initialized_ || !paused_) {
    return;
  }
  if (source_time >= paused_at_) {
    pauses_.push_back({.started = paused_at_, .ended = source_time});
  }
  paused_ = false;
}

std::optional<ReplayTimelineClock::Timestamp> ReplayTimelineClock::map(
    const Timestamp source_time) const noexcept {
  if (!initialized_ || source_time < epoch_) {
    return std::nullopt;
  }
  if (paused_ && source_time >= paused_at_) {
    return std::nullopt;
  }
  Timestamp total_paused{};
  for (const PauseInterval& interval : pauses_) {
    if (source_time < interval.started) {
      break;
    }
    if (source_time < interval.ended) {
      return std::nullopt;
    }
    total_paused += interval.ended - interval.started;
  }
  const Timestamp elapsed = source_time - epoch_;
  if (elapsed < total_paused) {
    return std::nullopt;
  }
  return elapsed - total_paused;
}

}  // namespace naddle::recording
