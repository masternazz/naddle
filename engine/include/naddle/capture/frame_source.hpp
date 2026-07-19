#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <d3d11.h>
#include <memory>
#include <naddle/capture/source.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <wrl/client.h>

namespace naddle::capture {

enum class FrameSourceTargetKind : std::uint8_t {
  Display,
  Window,
};

struct FrameSourceTarget {
  FrameSourceTargetKind kind{FrameSourceTargetKind::Display};
  std::string source_id;
};

[[nodiscard]] FrameSourceTarget frame_source_target(const DisplaySource& display);
[[nodiscard]] FrameSourceTarget frame_source_target(const WindowSource& window);

enum class FramePixelFormat : std::uint8_t {
  Bgra8Unorm,
};

enum class FrameSourceState : std::uint8_t {
  Stopped,
  Starting,
  Running,
  TargetClosed,
  DeviceLost,
  Failed,
};

struct FrameSourceOptions {
  FrameSourceTarget target;
  std::size_t queue_capacity{3};
  bool capture_cursor{false};
  std::optional<std::uint64_t> required_adapter_luid;
};

struct GpuFrame {
  std::uint64_t sequence{};
  std::uint32_t width{};
  std::uint32_t height{};
  FramePixelFormat pixel_format{FramePixelFormat::Bgra8Unorm};
  // QPC-domain timestamp reported by Windows Graphics Capture, converted from 100-ns ticks to ns.
  std::int64_t monotonic_timestamp_nanoseconds{};
  bool content_size_changed{};
  // This texture is an owned GPU copy. It remains valid after the WGC pool frame is returned.
  Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
};

struct FrameSourceStats {
  FrameSourceState state{FrameSourceState::Stopped};
  std::uint64_t received{};
  std::uint64_t delivered{};
  std::uint64_t dropped{};
  std::size_t queued{};
  std::uint32_t width{};
  std::uint32_t height{};
  FramePixelFormat pixel_format{FramePixelFormat::Bgra8Unorm};
  std::int64_t first_timestamp_nanoseconds{};
  std::int64_t last_timestamp_nanoseconds{};
  std::int64_t average_frame_interval_nanoseconds{};
  double estimated_frames_per_second{};
  std::uint64_t resize_count{};
  bool target_closed{};
  bool device_lost{};
  std::uint64_t adapter_luid{};
  std::string adapter_name;
};

[[nodiscard]] std::string validate_frame_source_options(const FrameSourceOptions& options);
[[nodiscard]] std::string_view to_string(FramePixelFormat format) noexcept;
[[nodiscard]] std::string_view to_string(FrameSourceState state) noexcept;

// Resolves target.source_id against a fresh source enumeration on every start. Frames are copied
// GPU-to-GPU out of the WGC pool and queued with oldest-drop backpressure. No CPU readback or capture
// persistence is performed.
class FrameSource final {
 public:
  explicit FrameSource(FrameSourceOptions options);
  ~FrameSource();

  FrameSource(const FrameSource&) = delete;
  FrameSource& operator=(const FrameSource&) = delete;
  FrameSource(FrameSource&&) = delete;
  FrameSource& operator=(FrameSource&&) = delete;

  [[nodiscard]] bool start();
  void stop() noexcept;

  [[nodiscard]] std::optional<GpuFrame> try_pop();
  [[nodiscard]] std::optional<GpuFrame> wait_pop(std::chrono::milliseconds timeout);
  [[nodiscard]] FrameSourceStats stats() const;
  [[nodiscard]] std::string last_error() const;

  // The D3D11 device that owns delivered GpuFrame textures, or null before a successful start.
  // Consumers such as encoders must operate on this device to read the textures.
  [[nodiscard]] Microsoft::WRL::ComPtr<ID3D11Device> device() const;

 private:
  class Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace naddle::capture
