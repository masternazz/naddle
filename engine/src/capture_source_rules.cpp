#include <cmath>
#include <iomanip>
#include <naddle/capture/detail/source_rules.hpp>
#include <sstream>

namespace naddle::capture::detail {

WindowExclusion window_exclusion(const WindowTraits& traits) noexcept {
  if (!traits.visible) {
    return WindowExclusion::invisible;
  }
  if (traits.title.empty()) {
    return WindowExclusion::no_title;
  }
  if (traits.child_window) {
    return WindowExclusion::child_window;
  }
  if (traits.tool_window) {
    return WindowExclusion::tool_window;
  }
  if (traits.cloaked) {
    return WindowExclusion::cloaked;
  }
  if (traits.shell_window) {
    return WindowExclusion::shell_window;
  }
  if (traits.has_owner && !traits.app_window) {
    return WindowExclusion::owned_popup;
  }
  if (!traits.bounds.has_area()) {
    return WindowExclusion::invalid_bounds;
  }
  return WindowExclusion::none;
}

bool is_window_eligible(const WindowTraits& traits) noexcept {
  return window_exclusion(traits) == WindowExclusion::none;
}

std::string_view exclusion_name(const WindowExclusion exclusion) noexcept {
  switch (exclusion) {
    case WindowExclusion::none:
      return "eligible";
    case WindowExclusion::invisible:
      return "not visible";
    case WindowExclusion::no_title:
      return "empty title";
    case WindowExclusion::child_window:
      return "child window";
    case WindowExclusion::tool_window:
      return "tool window";
    case WindowExclusion::cloaked:
      return "cloaked window";
    case WindowExclusion::owned_popup:
      return "owned popup";
    case WindowExclusion::shell_window:
      return "Windows shell surface";
    case WindowExclusion::invalid_bounds:
      return "empty bounds";
  }
  return "unknown";
}

std::string make_window_id(const std::uint64_t native_handle) {
  std::ostringstream output;
  output << "window:0x" << std::hex << std::uppercase << native_handle;
  return output.str();
}

std::string format_refresh_rate(const std::uint32_t numerator, const std::uint32_t denominator) {
  if (numerator == 0 || denominator == 0) {
    return "unknown";
  }

  const double rate = static_cast<double>(numerator) / static_cast<double>(denominator);
  const double rounded = std::round(rate);
  std::ostringstream output;
  if (std::abs(rate - rounded) < 0.005) {
    output << static_cast<std::uint32_t>(rounded);
  } else {
    output << std::fixed << std::setprecision(2) << rate;
  }
  output << " Hz";
  return output.str();
}

std::string make_display_label(const DisplaySource& display) {
  const std::string_view name =
      display.display_name.empty() ? display.device_name : display.display_name;
  const std::int32_t width = display.pixel_width == 0
                                 ? display.bounds.width()
                                 : static_cast<std::int32_t>(display.pixel_width);
  const std::int32_t height = display.pixel_height == 0
                                  ? display.bounds.height()
                                  : static_cast<std::int32_t>(display.pixel_height);
  std::ostringstream output;
  output << name << " (" << width << 'x' << height << " @ "
         << format_refresh_rate(display.refresh_rate_numerator, display.refresh_rate_denominator)
         << ')';
  return output.str();
}

std::string make_window_label(const WindowSource& window) {
  if (window.process_name.empty()) {
    return window.title;
  }
  return window.title + " — " + window.process_name;
}

}  // namespace naddle::capture::detail
