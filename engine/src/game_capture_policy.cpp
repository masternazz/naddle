#include <Windows.h>

#include <limits>
#include <naddle/game/capture_policy.hpp>

namespace naddle::game {
namespace {

[[nodiscard]] std::optional<std::wstring> wide_filename(const std::string& filename) {
  if (filename.empty() ||
      filename.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
    return std::nullopt;
  }
  const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, filename.data(),
                                        static_cast<int>(filename.size()), nullptr, 0);
  if (length <= 0) {
    return std::nullopt;
  }
  std::wstring result(static_cast<std::size_t>(length), L'\0');
  if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, filename.data(),
                          static_cast<int>(filename.size()), result.data(), length) != length) {
    return std::nullopt;
  }
  return result;
}

[[nodiscard]] bool excluded(const AppSettings& settings, const std::wstring& filename) {
  for (const auto& name : settings.excluded_executables) {
    const auto candidate = wide_filename(name);
    if (candidate &&
        CompareStringOrdinal(filename.data(), static_cast<int>(filename.size()), candidate->data(),
                              static_cast<int>(candidate->size()), TRUE) == CSTR_EQUAL) {
      return true;
    }
  }
  return false;
}

}  // namespace

CapturePolicyDecision decide_capture_policy(
    const AppSettings& settings, const std::optional<ForegroundApplication>& foreground,
    const std::optional<ActiveCaptureTarget>& active_target) {
  if (settings.capture_mode == CaptureMode::window ||
      settings.capture_mode == CaptureMode::display) {
    if (settings.capture_target_id.empty()) {
      return {.reason = "no explicit target selected"};
    }
    const bool same_target = active_target && active_target->mode == settings.capture_mode &&
                             active_target->target_id == settings.capture_target_id;
    return {
        .action = same_target ? CapturePolicyAction::keep_buffering : CapturePolicyAction::arm,
        .keep_microphone = settings.audio.microphone_track,
        .reason = same_target ? "explicit target active" : "explicit target selected",
    };
  }
  if (settings.capture_mode != CaptureMode::automatic_game) {
    return {.reason = "unsupported capture mode"};
  }

  if (active_target && active_target->mode == CaptureMode::automatic_game) {
    const auto filename = wide_filename(active_target->executable_filename);
    if (!filename) {
      return {.reason = "active executable identity unavailable"};
    }
    if (excluded(settings, *filename)) {
      return {.reason = "active executable excluded"};
    }
    if (!active_target->focused) {
      switch (settings.focus_privacy_mode) {
        case FocusPrivacyMode::black_video_keep_microphone:
          return {
              .action = CapturePolicyAction::mask_video,
              .keep_microphone = settings.audio.microphone_track,
              .reason = "selected game unfocused: mask video",
          };
        case FocusPrivacyMode::pause_capture:
          return {.action = CapturePolicyAction::pause,
                  .reason = "selected game unfocused: pause capture"};
        case FocusPrivacyMode::continue_capture:
          return {
              .action = CapturePolicyAction::keep_buffering,
              .keep_microphone = settings.audio.microphone_track,
              .reason = "selected game unfocused: continue capture",
          };
      }
      return {.reason = "unsupported focus privacy mode"};
    }
    return {
        .action = CapturePolicyAction::keep_buffering,
        .keep_microphone = settings.audio.microphone_track,
        .reason = "selected game focused",
    };
  }

  if (!foreground) {
    return {.reason = "no eligible foreground application"};
  }
  const auto filename = wide_filename(foreground->executable_filename);
  if (!filename) {
    return {.reason = "foreground executable identity unavailable"};
  }
  if (excluded(settings, *filename)) {
    return {.reason = "foreground executable excluded"};
  }
  return {
      .action = CapturePolicyAction::arm,
      .keep_microphone = settings.audio.microphone_track,
      .reason = "eligible foreground application",
  };
}

}  // namespace naddle::game
