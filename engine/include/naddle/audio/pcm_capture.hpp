#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <naddle/audio/endpoints.hpp>
#include <naddle/media/packet.hpp>
#include <optional>
#include <string>
#include <vector>

namespace naddle::audio {

enum class PcmCaptureMode {
  render_loopback,
  microphone,
  // Application Loopback: capture only the target process tree's render audio.
  process_include,
  // Application Loopback: capture everything except the target process tree, so a voice-chat app
  // can be excluded from the game track and captured separately.
  process_exclude,
};

struct PcmCaptureConfig {
  PcmCaptureMode mode{PcmCaptureMode::render_loopback};
  // Empty selects the current default endpoint for default_role.
  std::optional<std::string> endpoint_id;
  EndpointRole default_role{EndpointRole::multimedia};
  // Root process for the process_include and process_exclude modes.
  std::uint32_t target_process_id{};
  // Captured PCM stays buffered until take_packets drains it. Packets beyond this limit are
  // dropped whole and counted instead of growing memory without bound.
  std::size_t maximum_buffered_bytes{512ULL * 1024ULL * 1024ULL};
};

struct PcmCapturedPacket {
  // WASAPI supplies its QPC position in 100 ns units. The converted value is monotonic with an
  // arbitrary epoch shared by concurrent audio streams and Windows Graphics Capture frame times.
  std::chrono::nanoseconds monotonic_timestamp{};
  std::uint32_t frame_count{};
  bool silent{};
  bool discontinuity{};
  bool timestamp_error{};
  // Interleaved sample frames in the mix format reported by start. Silent packets are zero-filled.
  std::vector<std::byte> samples;
};

struct PcmCaptureStatistics {
  std::uint64_t packet_count{};
  std::uint64_t frame_count{};
  std::uint64_t silent_packet_count{};
  std::uint64_t discontinuity_count{};
  std::uint64_t dropped_packet_count{};
  bool device_invalidated{};
  std::string last_error;
};

struct PcmCaptureStartResult {
  bool started{};
  MixFormat mix_format;
  media::PcmSampleFormat sample_format{media::PcmSampleFormat::float_32_le};
  std::string error;
};

// Shared-mode WASAPI capture that copies every packet's samples off the callback thread. Unlike
// DiagnosticCaptureSession, this session persists audio so it can be muxed into a recording.
class PcmCaptureSession final {
 public:
  explicit PcmCaptureSession(PcmCaptureConfig config);
  ~PcmCaptureSession();

  PcmCaptureSession(const PcmCaptureSession&) = delete;
  PcmCaptureSession& operator=(const PcmCaptureSession&) = delete;
  PcmCaptureSession(PcmCaptureSession&&) = delete;
  PcmCaptureSession& operator=(PcmCaptureSession&&) = delete;

  [[nodiscard]] PcmCaptureStartResult start();
  void stop();
  [[nodiscard]] bool running() const;
  [[nodiscard]] std::vector<PcmCapturedPacket> take_packets();
  [[nodiscard]] PcmCaptureStatistics statistics() const;

 private:
  class Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace naddle::audio
