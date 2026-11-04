#pragma once

#include <naddle/config/settings.hpp>
#include <naddle/game/foreground.hpp>
#include <optional>
#include <string>
#include <string_view>

namespace naddle::game {

// Caller-owned metadata for a selected, still-available capture target. A missing target means
// no selection is active (including a target that has closed). No capture resources are owned here.
struct ActiveCaptureTarget {
  CaptureMode mode{CaptureMode::automatic_game};
  std::string target_id;  // Explicit Window/Display selection identity, matching capture_target_id.
  std::string executable_filename;  // UTF-8 filename required for Auto Game exclusions.
  bool focused{true};  // Caller-observed focus of the selected target, not the latest candidate.
};

enum class CapturePolicyAction { arm, keep_buffering, mask_video, pause, disarm };

struct CapturePolicyDecision {
  CapturePolicyAction action{CapturePolicyAction::disarm};
  bool keep_microphone{};
  std::string_view reason;  // Static diagnostic text; never contains application metadata.
};

// Pure decision over validated settings and eligible foreground metadata from the detector.
// With an active Auto Game target, focus loss retains that selection and applies its privacy mode.
// Explicit Window/Display selection overrides Auto Game exclusions and focus privacy.
[[nodiscard]] CapturePolicyDecision decide_capture_policy(
    const AppSettings& settings, const std::optional<ForegroundApplication>& foreground,
    const std::optional<ActiveCaptureTarget>& active_target);

}  // namespace naddle::game
