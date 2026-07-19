#pragma once

#include <cstdint>
#include <naddle/capture/source.hpp>
#include <string>
#include <string_view>

namespace naddle::capture::detail {

struct WindowTraits {
  std::string_view title;
  Rectangle bounds;
  bool visible{};
  bool child_window{};
  bool tool_window{};
  bool app_window{};
  bool has_owner{};
  bool cloaked{};
  bool shell_window{};
};

enum class WindowExclusion : std::uint8_t {
  none,
  invisible,
  no_title,
  child_window,
  tool_window,
  cloaked,
  owned_popup,
  shell_window,
  invalid_bounds,
};

[[nodiscard]] WindowExclusion window_exclusion(const WindowTraits& traits) noexcept;
[[nodiscard]] bool is_window_eligible(const WindowTraits& traits) noexcept;
[[nodiscard]] std::string_view exclusion_name(WindowExclusion exclusion) noexcept;

[[nodiscard]] std::string make_window_id(std::uint64_t native_handle);
[[nodiscard]] std::string make_display_label(const DisplaySource& display);
[[nodiscard]] std::string make_window_label(const WindowSource& window);
[[nodiscard]] std::string format_refresh_rate(std::uint32_t numerator, std::uint32_t denominator);

}  // namespace naddle::capture::detail
