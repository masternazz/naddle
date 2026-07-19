#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <naddle/audio/endpoints.hpp>
#include <naddle/audio/timing.hpp>
#include <optional>
#include <string>

namespace naddle::audio {

enum class DiagnosticCaptureMode {
  render_loopback,
  microphone,
};

struct DiagnosticCaptureConfig {
  DiagnosticCaptureMode mode{DiagnosticCaptureMode::render_loopback};
  // Empty selects the current default endpoint for default_role.
  std::optional<std::string> endpoint_id;
  EndpointRole default_role{EndpointRole::multimedia};
};

struct CapturedPacketInfo {
  std::chrono::steady_clock::time_point received_at;
  // WASAPI supplies its QPC position in 100 ns units. This is monotonic but has an arbitrary epoch.
  std::chrono::nanoseconds monotonic_timestamp{};
  std::uint32_t frame_count{};
  std::uint64_t device_position{};
  bool silent{};
  bool discontinuity{};
  bool timestamp_error{};
};

struct DiagnosticCaptureStatistics {
  StreamTimingStatistics timing;
  bool device_invalidated{};
  std::string last_error;
};

struct DiagnosticCaptureStartResult {
  bool started{};
  MixFormat mix_format;
  std::string error;
};

// The diagnostic callback deliberately contains timing metadata only. Raw samples never leave the
// capture thread and are never saved by this API.
class DiagnosticCaptureSession final {
 public:
  using PacketCallback = std::function<void(const CapturedPacketInfo&)>;

  explicit DiagnosticCaptureSession(DiagnosticCaptureConfig config, PacketCallback callback = {});
  ~DiagnosticCaptureSession();

  DiagnosticCaptureSession(const DiagnosticCaptureSession&) = delete;
  DiagnosticCaptureSession& operator=(const DiagnosticCaptureSession&) = delete;
  DiagnosticCaptureSession(DiagnosticCaptureSession&&) = delete;
  DiagnosticCaptureSession& operator=(DiagnosticCaptureSession&&) = delete;

  [[nodiscard]] DiagnosticCaptureStartResult start();
  void stop();
  [[nodiscard]] bool running() const;
  [[nodiscard]] DiagnosticCaptureStatistics statistics() const;

 private:
  class Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace naddle::audio
