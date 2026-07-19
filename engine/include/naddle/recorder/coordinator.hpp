#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace naddle::recorder {

enum class RecorderState {
  Stopped,
  Starting,
  Buffering,
  Saving,
  Stopping,
  Faulted,
};

enum class RecorderSubsystem {
  Capture,
  Audio,
  Encoder,
  Replay,
  Finalizer,
  Storage,
};

enum class SettingsChange {
  LiveCompatible,
  RestartRequired,
};

struct TargetSummary {
  std::string id;
  std::string name;
  std::string kind;
};

struct AudioSummary {
  std::vector<std::string> tracks;
  std::string microphone;
};

struct EncoderSummary {
  std::string name;
  std::string codec;
  std::string adapter;
  std::uint32_t width{};
  std::uint32_t height{};
  std::uint32_t frames_per_second{};
  bool hardware{};
};

struct RecorderConfiguration {
  std::uint64_t revision{};
  TargetSummary target;
  AudioSummary audio;
  EncoderSummary encoder;
};

struct ActivePipelineSummary {
  std::uint64_t settings_revision{};
  TargetSummary target;
  AudioSummary audio;
  EncoderSummary encoder;
};

using SaveRequestId = std::uint64_t;
using FinalizationJobId = std::uint64_t;

struct FinalizationJob {
  FinalizationJobId id{};
  SaveRequestId request_id{};
  std::uint32_t duration_seconds{};
  std::uint64_t settings_revision{};
  std::string target_id;
};

struct RecorderFault {
  RecorderSubsystem subsystem{RecorderSubsystem::Capture};
  bool retryable{};
  std::uint32_t retries_used{};
  std::string summary;
  std::string technical_detail;
};

struct RecorderCounters {
  std::uint64_t save_requests_accepted{};
  std::uint64_t save_requests_rejected{};
  std::uint64_t saves_completed{};
  std::uint64_t saves_failed{};
};

struct RecorderStatus {
  std::uint64_t generation{};
  RecorderState state{RecorderState::Stopped};
  std::uint64_t desired_settings_revision{};
  std::optional<std::uint64_t> active_settings_revision;
  std::optional<std::uint64_t> applying_settings_revision;
  std::optional<ActivePipelineSummary> active_pipeline;
  std::vector<FinalizationJob> finalization_jobs;
  std::optional<RecorderFault> fault;
  bool pipeline_expected{};
  bool restart_pending{};
  bool retry_in_progress{};
  bool can_retry{};
  RecorderCounters counters;
  std::string last_save_error;
};

enum class CoordinatorError {
  None,
  InvalidArgument,
  InvalidState,
  NoConfiguration,
  StaleSettingsRevision,
  AlreadyRunning,
  QueueFull,
  JobNotFound,
  RetryUnavailable,
  MismatchedEvent,
  IdExhausted,
};

struct CommandResult {
  CoordinatorError error{CoordinatorError::None};
  std::string detail;
};

struct SaveCommandResult {
  CoordinatorError error{CoordinatorError::None};
  std::string detail;
  SaveRequestId request_id{};
  FinalizationJobId job_id{};
};

struct CoordinatorOptions {
  std::size_t maximum_concurrent_finalizations{3};
  std::uint32_t maximum_retry_attempts{3};
};

// Implementations enqueue/forward these commands to subsystem owners. They must not call back into
// RecorderCoordinator synchronously. noexcept keeps a dispatched transition from becoming
// ambiguous.
class RecorderPorts {
 public:
  virtual ~RecorderPorts() = default;

  virtual void start_pipeline(const RecorderConfiguration& configuration) noexcept = 0;
  virtual void stop_pipeline() noexcept = 0;
  virtual void apply_live_settings(const RecorderConfiguration& configuration) noexcept = 0;
  virtual void finalize_clip(const FinalizationJob& job) noexcept = 0;
  virtual void retry_subsystem(RecorderSubsystem subsystem, std::uint32_t attempt,
                               const RecorderConfiguration& configuration) noexcept = 0;
};

class RecorderCoordinator final {
 public:
  explicit RecorderCoordinator(RecorderPorts& ports, CoordinatorOptions options = {});

  // All methods are deterministic and non-blocking, but must be invoked by one serialized event
  // loop. RecorderPorts callbacks are dispatched only after the corresponding state mutation.
  [[nodiscard]] CommandResult configure(RecorderConfiguration configuration, SettingsChange change);
  [[nodiscard]] CommandResult start();
  [[nodiscard]] CommandResult stop();

  [[nodiscard]] CommandResult pipeline_started(const ActivePipelineSummary& summary);
  [[nodiscard]] CommandResult pipeline_stopped();
  [[nodiscard]] CommandResult live_settings_applied(const ActivePipelineSummary& summary);

  [[nodiscard]] SaveCommandResult request_save(std::uint32_t duration_seconds);
  [[nodiscard]] CommandResult finalization_completed(FinalizationJobId job_id, bool succeeded,
                                                     std::string detail = {});

  [[nodiscard]] CommandResult report_fault(RecorderSubsystem subsystem, bool retryable,
                                           std::string summary, std::string technical_detail = {});
  [[nodiscard]] CommandResult retry_fault();
  [[nodiscard]] CommandResult retry_completed(RecorderSubsystem subsystem, bool succeeded,
                                              const ActivePipelineSummary& summary,
                                              std::string failure_detail = {});

  [[nodiscard]] RecorderStatus status() const;

 private:
  void increment_generation() noexcept;
  void set_active_pipeline(const ActivePipelineSummary& summary);
  void clear_active_pipeline();
  void transition_to_running_state() noexcept;
  void begin_restart();
  void dispatch_latest_live_settings();
  [[nodiscard]] bool valid_pipeline_summary(const ActivePipelineSummary& summary,
                                            std::uint64_t expected_revision) const noexcept;
  [[nodiscard]] bool can_retry_fault() const noexcept;

  RecorderPorts& ports_;
  CoordinatorOptions options_;
  RecorderStatus status_;
  std::optional<RecorderConfiguration> desired_configuration_;
  std::optional<std::uint64_t> starting_revision_;
  std::optional<std::uint64_t> retrying_revision_;
  bool pending_change_requires_restart_{};
  SaveRequestId next_request_id_{1};
  FinalizationJobId next_job_id_{1};
};

[[nodiscard]] std::string_view to_string(RecorderState state) noexcept;
[[nodiscard]] std::string_view to_string(RecorderSubsystem subsystem) noexcept;
[[nodiscard]] std::string_view to_string(SettingsChange change) noexcept;
[[nodiscard]] std::string_view to_string(CoordinatorError error) noexcept;

}  // namespace naddle::recorder
