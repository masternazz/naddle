#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace naddle::game {

struct WindowBounds {
  std::int32_t left{};
  std::int32_t top{};
  std::int32_t right{};
  std::int32_t bottom{};

  [[nodiscard]] constexpr bool has_area() const noexcept {
    return right > left && bottom > top;
  }
};

// Deliberately excludes window-title text and command-line data. The executable path is retained
// locally because exact-path game profiles require it.
struct ForegroundApplication {
  std::filesystem::path executable_path;
  std::string executable_filename;
  WindowBounds window_bounds;
  std::uint64_t native_window_handle{};
  std::uint32_t process_id{};
  bool fullscreen{};
};

enum class ForegroundIgnoreReason : std::uint8_t {
  none,
  no_foreground_window,
  invisible,
  child_window,
  tool_window,
  cloaked,
  owned_popup,
  shell_surface,
  invalid_bounds,
  naddle_process,
  system_process,
  executable_unavailable,
};

struct ForegroundInspection {
  std::optional<ForegroundApplication> application;
  ForegroundIgnoreReason ignore_reason{ForegroundIgnoreReason::none};
  std::uint32_t system_error{};
};

struct ForegroundWindowTraits {
  WindowBounds bounds;
  bool has_window{};
  bool visible{};
  bool child_window{};
  bool tool_window{};
  bool cloaked{};
  bool has_owner{};
  bool app_window{};
  bool shell_surface{};
  bool naddle_process{};
  bool system_process{};
  bool executable_available{};
};

[[nodiscard]] ForegroundIgnoreReason foreground_ignore_reason(
    const ForegroundWindowTraits& traits) noexcept;
[[nodiscard]] std::string_view to_string(ForegroundIgnoreReason reason) noexcept;

[[nodiscard]] ForegroundInspection inspect_foreground_application();

}  // namespace naddle::game
