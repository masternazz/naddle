#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace naddle::capture {

struct Rectangle {
  std::int32_t left{};
  std::int32_t top{};
  std::int32_t right{};
  std::int32_t bottom{};

  [[nodiscard]] constexpr std::int32_t width() const noexcept {
    return right - left;
  }

  [[nodiscard]] constexpr std::int32_t height() const noexcept {
    return bottom - top;
  }

  [[nodiscard]] constexpr bool has_area() const noexcept {
    return width() > 0 && height() > 0;
  }
};

enum class DisplayRotation : std::uint8_t {
  identity,
  rotate_90,
  rotate_180,
  rotate_270,
  unspecified,
};

// A display ID is persistent across enumerations and reboots when Windows provides a monitor
// device path. The GDI device name is used only as a documented fallback.
struct DisplaySource {
  std::string id;
  std::string device_name;
  std::string display_name;
  std::string adapter_name;
  Rectangle bounds;
  // Physical capture dimensions. bounds describes desktop layout and may be DPI-scaled.
  std::uint32_t pixel_width{};
  std::uint32_t pixel_height{};
  std::uint32_t refresh_rate_numerator{};
  std::uint32_t refresh_rate_denominator{1};
  std::uint32_t adapter_index{};
  std::uint32_t output_index{};
  DisplayRotation rotation{DisplayRotation::unspecified};
  bool primary{};
  bool hardware_id_fallback{};
  // Opaque session-lifetime HMONITOR value for native capture APIs. Never persist this value.
  std::uint64_t native_handle{};
};

// A window ID is deliberately opaque and valid only while the window exists. Callers must
// re-enumerate before starting a capture instead of persisting native_handle.
struct WindowSource {
  std::string id;
  std::string title;
  std::string process_name;
  std::string class_name;
  Rectangle bounds;
  std::uint64_t native_handle{};
  std::uint32_t process_id{};
  bool minimized{};
};

template <typename Source>
struct EnumerationResult {
  std::vector<Source> sources;
  std::vector<std::string> warnings;
};

using DisplayEnumeration = EnumerationResult<DisplaySource>;
using WindowEnumeration = EnumerationResult<WindowSource>;

}  // namespace naddle::capture
