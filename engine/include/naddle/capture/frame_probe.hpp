#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <naddle/capture/source.hpp>
#include <optional>
#include <string>

namespace naddle::capture {

enum class CaptureTargetKind : std::uint8_t {
  display,
  window,
};

struct CaptureTarget {
  CaptureTargetKind kind{CaptureTargetKind::display};
  std::uint64_t native_handle{};
  std::string label;
};

[[nodiscard]] CaptureTarget capture_target(const DisplaySource& display);
[[nodiscard]] CaptureTarget capture_target(const WindowSource& window);

struct FrameProbeOptions {
  CaptureTarget target;
  std::size_t queue_capacity{3};
  bool capture_cursor{false};
};

struct FrameProbeSample {
  std::uint64_t sequence{};
  std::uint32_t width{};
  std::uint32_t height{};
  std::int64_t monotonic_timestamp_nanoseconds{};
  bool content_size_changed{};
};

struct FrameProbeStats {
  std::uint64_t received{};
  std::uint64_t dropped{};
  std::size_t queued{};
  std::uint32_t last_width{};
  std::uint32_t last_height{};
  bool running{};
};

// A lightweight Windows Graphics Capture diagnostic. It deliberately queues frame metadata, not
// texture ownership; the production encoder lane can consume GPU textures without changing the
// source-discovery API. The queue drops the oldest sample at capacity and stop() waits for any
// in-flight callback before releasing the capture session.
class FrameProbe final {
 public:
  explicit FrameProbe(FrameProbeOptions options);
  ~FrameProbe();

  FrameProbe(const FrameProbe&) = delete;
  FrameProbe& operator=(const FrameProbe&) = delete;
  FrameProbe(FrameProbe&&) = delete;
  FrameProbe& operator=(FrameProbe&&) = delete;

  [[nodiscard]] bool start();
  void stop() noexcept;

  [[nodiscard]] std::optional<FrameProbeSample> try_pop();
  [[nodiscard]] std::optional<FrameProbeSample> wait_pop(std::chrono::milliseconds timeout);
  [[nodiscard]] FrameProbeStats stats() const;
  [[nodiscard]] std::string last_error() const;

 private:
  class Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace naddle::capture
