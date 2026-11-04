#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <naddle/config/settings.hpp>
#include <naddle/input/hotkey_manager.hpp>
#include <naddle/recorder/coordinator.hpp>
#include <naddle/service/protocol.hpp>
#include <optional>
#include <string>

namespace naddle::runtime {

inline constexpr std::uint32_t capability_status = 1U << 0U;
inline constexpr std::uint32_t capability_settings_revision = 1U << 1U;
inline constexpr std::uint32_t capability_replay_save = 1U << 2U;
inline constexpr std::uint32_t capability_hotkey_dispatch = 1U << 3U;
inline constexpr std::uint32_t runtime_capabilities =
    capability_status | capability_settings_revision | capability_replay_save |
    capability_hotkey_dispatch;

struct ResolvedSettings {
  AppSettings settings;
  recorder::SettingsChange change{recorder::SettingsChange::RestartRequired};
};

class RuntimeSettingsSource {
 public:
  virtual ~RuntimeSettingsSource() = default;
  [[nodiscard]] virtual std::optional<ResolvedSettings> load(std::uint64_t revision) = 0;
};

struct RuntimeOptions {
  std::size_t response_cache_capacity{128};
  std::uint32_t maximum_hotkey_duration_seconds{3'600};
};

struct HotkeyDispatchResult {
  bool accepted{};
  bool marker_added{};
  std::uint32_t action_id{};
  recorder::SaveRequestId request_id{};
  recorder::FinalizationJobId job_id{};
  recorder::CoordinatorError error{recorder::CoordinatorError::None};
  std::string detail;
};

enum class RecorderHealth {
  idle,
  buffering,
  privacy_masking,
  privacy_paused,
  storage_paused,
  cpu_encoding,
  faulted,
};

// This snapshot deliberately excludes capture target IDs/names, device IDs, microphone names,
// adapter names, finalization paths, and technical fault details.
struct SanitizedRuntimeStatus {
  std::uint64_t generation{};
  recorder::RecorderState state{recorder::RecorderState::Stopped};
  std::uint64_t desired_settings_revision{};
  std::optional<std::uint64_t> active_settings_revision;
  std::size_t active_finalization_jobs{};
  std::uint64_t saved_clip_count{};
  std::uint64_t failed_clip_count{};
  RecorderHealth health{RecorderHealth::idle};
  bool has_active_target{};
  std::string target_kind;
  std::size_t audio_track_count{};
  std::string codec;
  std::uint32_t width{};
  std::uint32_t height{};
  std::uint32_t frames_per_second{};
  bool hardware_encoder{};
  std::optional<recorder::RecorderSubsystem> fault_subsystem;
  bool fault_retryable{};
  std::uint32_t fault_retries_used{};
  std::string fault_summary;
};

class RecorderRuntimeDispatcher final {
 public:
  // Return true only after the marker is persisted. Called on the serialized service event loop;
  // no recorder pipeline or finalization resources are involved in marker dispatch.
  using MarkerCallback = std::function<bool(const input::ReplayHotkeyEvent&)>;

  RecorderRuntimeDispatcher(recorder::RecorderCoordinator& coordinator,
                            RuntimeSettingsSource& settings_source, RuntimeOptions options = {},
                            MarkerCallback marker_callback = {});

  // The service event loop must serialize calls. Exact request retries return their cached
  // response; a request ID reused for different message content returns duplicate_request_id.
  [[nodiscard]] service::Message dispatch(const service::Message& request);
  [[nodiscard]] HotkeyDispatchResult dispatch_hotkey(const input::ReplayHotkeyEvent& event);

  [[nodiscard]] service::RecorderStatus protocol_status() const;
  [[nodiscard]] SanitizedRuntimeStatus sanitized_status() const;
  [[nodiscard]] std::size_t cached_response_count() const noexcept;

 private:
  struct CachedResponse {
    service::Message request;
    service::Message response;
  };

  [[nodiscard]] service::Message execute(const service::Message& request);
  [[nodiscard]] service::Message command_response(std::uint64_t request_id,
                                                  service::CommandCode code,
                                                  std::string detail = {}) const;
  [[nodiscard]] service::Message coordinator_response(
      std::uint64_t request_id, const recorder::CommandResult& result,
      std::optional<std::uint64_t> accepted_revision = std::nullopt) const;
  [[nodiscard]] recorder::RecorderConfiguration make_configuration(
      std::uint64_t revision, const AppSettings& settings) const;
  [[nodiscard]] bool same_request(const service::Message& left,
                                  const service::Message& right) const noexcept;
  void cache(service::Message request, service::Message response);

  recorder::RecorderCoordinator& coordinator_;
  RuntimeSettingsSource& settings_source_;
  RuntimeOptions options_;
  MarkerCallback marker_callback_;
  std::deque<CachedResponse> response_cache_;
};

}  // namespace naddle::runtime
