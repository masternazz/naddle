#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <naddle/audio/endpoints.hpp>

namespace naddle::audio {

// Application Loopback always applies to a root process and all processes descended from it.
// It is an OS-supported capture boundary and does not inject code into the target process.
enum class ProcessLoopbackMode {
  include_process_tree,
  exclude_process_tree,
};

enum class ProcessCaptureState {
  stopped,
  starting,
  capturing,
  discontinuity,
  unsupported,
  access_denied,
  process_exited,
  faulted,
};

struct ProcessCaptureTarget {
  // track_id is an application-owned, privacy-safe identifier. It need only be unique within a
  // ProcessCaptureConfig.
  std::uint32_t track_id{};
  std::uint32_t root_process_id{};
  ProcessLoopbackMode mode{ProcessLoopbackMode::include_process_tree};
};

struct ProcessAudioPacket {
  std::uint32_t track_id{};
  std::uint32_t root_process_id{};
  std::chrono::steady_clock::time_point received_at;
  // WASAPI reports the endpoint audio-engine QPC position in 100-nanosecond units. Converting it
  // to nanoseconds preserves the shared monotonic epoch used by concurrent endpoint streams.
  std::chrono::nanoseconds endpoint_monotonic_timestamp{};
  std::uint32_t frame_count{};
  std::uint64_t endpoint_frame_position{};
  bool silent{};
  bool discontinuity{};
  bool timestamp_error{};
};

struct ProcessCaptureTrackStatus {
  ProcessCaptureTarget target;
  ProcessCaptureState state{ProcessCaptureState::stopped};
  std::optional<MixFormat> mix_format;
  std::uint64_t packet_count{};
  std::uint64_t frame_count{};
  std::uint64_t silent_packet_count{};
  std::uint64_t discontinuity_count{};
  std::uint64_t timestamp_error_count{};
  std::uint64_t queue_overflow_count{};
  std::string error;
};

struct ProcessCaptureConfig {
  std::vector<ProcessCaptureTarget> targets;
  std::size_t packet_queue_capacity{256};
  std::chrono::milliseconds activation_timeout{5'000};
};

struct ProcessCaptureStartResult {
  // True when at least one configured track reached the capturing state. Individual tracks can
  // still fail; inspect tracks for access_denied, process_exited, unsupported, or faulted states.
  bool started{};
  std::vector<ProcessCaptureTrackStatus> tracks;
  std::string error;
};

[[nodiscard]] std::string_view to_string(ProcessLoopbackMode mode);
[[nodiscard]] std::string_view to_string(ProcessCaptureState state);
[[nodiscard]] bool application_loopback_supported();

class ProcessCaptureSession final {
 public:
  explicit ProcessCaptureSession(ProcessCaptureConfig config);
  ~ProcessCaptureSession();

  ProcessCaptureSession(const ProcessCaptureSession&) = delete;
  ProcessCaptureSession& operator=(const ProcessCaptureSession&) = delete;
  ProcessCaptureSession(ProcessCaptureSession&&) = delete;
  ProcessCaptureSession& operator=(ProcessCaptureSession&&) = delete;

  [[nodiscard]] ProcessCaptureStartResult start();
  void stop();
  [[nodiscard]] bool running() const;
  [[nodiscard]] std::vector<ProcessCaptureTrackStatus> track_statuses() const;

  // Only packet metadata crosses this diagnostic API. Sample buffers remain owned by WASAPI and
  // are released without being dereferenced, copied, or persisted.
  [[nodiscard]] std::optional<ProcessAudioPacket> try_pop_packet();
  [[nodiscard]] std::optional<ProcessAudioPacket> wait_pop_packet(
      std::chrono::milliseconds timeout);
  [[nodiscard]] std::size_t queued_packet_count() const;
  [[nodiscard]] std::size_t dropped_packet_count() const;

 private:
  class Impl;
  std::unique_ptr<Impl> impl_;
};

struct IsolatedProcessTrack {
  std::uint32_t track_id{};
  std::uint32_t root_process_id{};
};

enum class ProcessAudioRoutingState {
  ready,
  invalid_process_id,
  duplicate_track_id,
  duplicate_process_tree,
  multiple_remaining_exclusions_unsupported,
};

struct ProcessAudioRoutingPlan {
  ProcessAudioRoutingState state{ProcessAudioRoutingState::ready};
  // These targets can be passed directly to ProcessCaptureConfig.
  std::vector<ProcessCaptureTarget> process_targets;
  // True only when a remaining-system track was requested with no isolated processes. The caller
  // should use the ordinary endpoint loopback API for that track.
  bool capture_remaining_system_with_endpoint_loopback{};
  std::optional<std::uint32_t> remaining_system_track_id;
  std::string error;

  [[nodiscard]] bool valid() const {
    return state == ProcessAudioRoutingState::ready;
  }
};

// A remaining-system stream is safe with zero isolated trees (ordinary endpoint loopback) or one
// isolated tree (Application Loopback exclude mode). Windows cannot atomically exclude a union of
// multiple process trees, so that request is rejected instead of producing a duplicated mix.
[[nodiscard]] ProcessAudioRoutingPlan plan_process_audio_routes(
    std::span<const IsolatedProcessTrack> isolated_tracks,
    std::optional<std::uint32_t> remaining_system_track_id = std::nullopt);
[[nodiscard]] std::string_view to_string(ProcessAudioRoutingState state);

}  // namespace naddle::audio
