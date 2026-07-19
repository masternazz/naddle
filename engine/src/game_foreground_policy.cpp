#include <algorithm>
#include <chrono>
#include <naddle/game/profile_switch_policy.hpp>
#include <optional>
#include <string_view>
#include <utility>

namespace naddle::game {

ForegroundIgnoreReason foreground_ignore_reason(const ForegroundWindowTraits& traits) noexcept {
  if (!traits.has_window) {
    return ForegroundIgnoreReason::no_foreground_window;
  }
  if (!traits.visible) {
    return ForegroundIgnoreReason::invisible;
  }
  if (traits.child_window) {
    return ForegroundIgnoreReason::child_window;
  }
  if (traits.tool_window) {
    return ForegroundIgnoreReason::tool_window;
  }
  if (traits.cloaked) {
    return ForegroundIgnoreReason::cloaked;
  }
  if (traits.has_owner && !traits.app_window) {
    return ForegroundIgnoreReason::owned_popup;
  }
  if (traits.shell_surface) {
    return ForegroundIgnoreReason::shell_surface;
  }
  if (!traits.bounds.has_area()) {
    return ForegroundIgnoreReason::invalid_bounds;
  }
  if (traits.naddle_process) {
    return ForegroundIgnoreReason::naddle_process;
  }
  if (traits.system_process) {
    return ForegroundIgnoreReason::system_process;
  }
  if (!traits.executable_available) {
    return ForegroundIgnoreReason::executable_unavailable;
  }
  return ForegroundIgnoreReason::none;
}

std::string_view to_string(const ForegroundIgnoreReason reason) noexcept {
  switch (reason) {
    case ForegroundIgnoreReason::none:
      return "eligible";
    case ForegroundIgnoreReason::no_foreground_window:
      return "no foreground window";
    case ForegroundIgnoreReason::invisible:
      return "invisible window";
    case ForegroundIgnoreReason::child_window:
      return "child window";
    case ForegroundIgnoreReason::tool_window:
      return "tool window";
    case ForegroundIgnoreReason::cloaked:
      return "cloaked window";
    case ForegroundIgnoreReason::owned_popup:
      return "owned popup";
    case ForegroundIgnoreReason::shell_surface:
      return "Windows shell surface";
    case ForegroundIgnoreReason::invalid_bounds:
      return "empty window bounds";
    case ForegroundIgnoreReason::naddle_process:
      return "Naddle process";
    case ForegroundIgnoreReason::system_process:
      return "Windows system process";
    case ForegroundIgnoreReason::executable_unavailable:
      return "executable unavailable";
  }
  return "unknown";
}

ForegroundDebouncer::ForegroundDebouncer(const std::chrono::milliseconds delay)
    : delay_(std::max(delay, std::chrono::milliseconds::zero())) {}

ForegroundDebouncer::Identity ForegroundDebouncer::identity(
    const ForegroundApplication& application) noexcept {
  return {.window_handle = application.native_window_handle, .process_id = application.process_id};
}

void ForegroundDebouncer::observe(std::optional<ForegroundApplication> application,
                                  const std::chrono::steady_clock::time_point now) {
  if (!application.has_value()) {
    candidate_.reset();
    candidate_identity_.reset();
    candidate_since_.reset();
    return;
  }

  const Identity observed_identity = identity(*application);
  if (emitted_identity_ == observed_identity) {
    candidate_.reset();
    candidate_identity_.reset();
    candidate_since_.reset();
    return;
  }
  if (candidate_identity_ == observed_identity) {
    candidate_ = std::move(application);
    return;
  }
  candidate_ = std::move(application);
  candidate_identity_ = observed_identity;
  candidate_since_ = now;
}

std::optional<ForegroundApplication> ForegroundDebouncer::take_ready(
    const std::chrono::steady_clock::time_point now) {
  if (!candidate_.has_value() || !candidate_since_.has_value() ||
      now - *candidate_since_ < delay_) {
    return std::nullopt;
  }
  emitted_identity_ = candidate_identity_;
  auto result = std::move(candidate_);
  candidate_.reset();
  candidate_identity_.reset();
  candidate_since_.reset();
  return result;
}

std::optional<std::chrono::steady_clock::time_point> ForegroundDebouncer::ready_at()
    const noexcept {
  return candidate_since_.has_value()
             ? std::optional<std::chrono::steady_clock::time_point>(*candidate_since_ + delay_)
             : std::nullopt;
}

void ForegroundDebouncer::reset() noexcept {
  candidate_.reset();
  candidate_identity_.reset();
  candidate_since_.reset();
  emitted_identity_.reset();
}

ProfileSwitchDecision decide_profile_switch(const ProfileSwitchRequest& request) {
  config::EffectiveSettings resolved = config::resolve_effective_settings(
      request.fallback_settings, request.profiles, request.foreground_executable);
  const bool unchanged =
      request.applied.initialized && request.applied.profile_index == resolved.profile_index;
  if (unchanged) {
    return {
        .action = ProfileSwitchAction::no_change,
        .effective_settings = std::move(resolved.settings),
        .profile_index = resolved.profile_index,
    };
  }

  if (request.finalization_protected_until.has_value() &&
      request.now < *request.finalization_protected_until) {
    return {
        .action = ProfileSwitchAction::deferred_finalization,
        .effective_settings = std::move(resolved.settings),
        .profile_index = resolved.profile_index,
        .retry_after = std::chrono::duration_cast<std::chrono::milliseconds>(
            *request.finalization_protected_until - request.now),
    };
  }

  return {
      .action = resolved.profile_index.has_value() ? ProfileSwitchAction::apply_profile
                                                   : ProfileSwitchAction::apply_fallback,
      .effective_settings = std::move(resolved.settings),
      .profile_index = resolved.profile_index,
  };
}

}  // namespace naddle::game
