#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace naddle {

struct GraphicsAdapter {
  std::string name;
  std::string vendor;
  std::uint32_t vendor_id{};
  std::uint64_t dedicated_video_memory{};
  std::uint64_t shared_system_memory{};
  bool software{};
};

struct VideoEncoder {
  std::string name;
  std::string codec;
  bool hardware{};
};

struct AudioEndpoints {
  std::uint32_t active_outputs{};
  std::uint32_t active_inputs{};
};

struct SystemCapabilities {
  std::vector<GraphicsAdapter> graphics_adapters;
  std::vector<VideoEncoder> video_encoders;
  AudioEndpoints audio;
  std::vector<std::string> warnings;
};

[[nodiscard]] SystemCapabilities scan_system_capabilities();
[[nodiscard]] std::string vendor_name(std::uint32_t vendor_id);
[[nodiscard]] std::string format_bytes(std::uint64_t bytes);

}  // namespace naddle
