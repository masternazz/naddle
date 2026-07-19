#include <algorithm>
#include <limits>
#include <naddle/recorder/coordinator.hpp>
#include <stdexcept>
#include <utility>

namespace naddle::recorder {
namespace {

[[nodiscard]] CommandResult error_result(const CoordinatorError error, std::string detail) {
  return {.error = error, .detail = std::move(detail)};
}

[[nodiscard]] SaveCommandResult save_error(const CoordinatorError error, std::string detail) {
  return {.error = error, .detail = std::move(detail)};
}

}  // namespace

std::string_view to_string(const RecorderState state) noexcept {
  switch (state) {
    case RecorderState::Stopped:
      return "stopped";
    case RecorderState::Starting:
      return "starting";
    case RecorderState::Buffering:
      return "buffering";
    case RecorderState::Saving:
      return "saving";
    case RecorderState::Stopping:
      return "stopping";
    case RecorderState::Faulted:
      return "faulted";
  }
  return "unknown";
}

std::string_view to_string(const RecorderSubsystem subsystem) noexcept {
  switch (subsystem) {
    case RecorderSubsystem::Capture:
      return "capture";
    case RecorderSubsystem::Audio:
      return "audio";
    case RecorderSubsystem::Encoder:
      return "encoder";
    case RecorderSubsystem::Replay:
      return "replay";
    case RecorderSubsystem::Finalizer:
      return "finalizer";
    case RecorderSubsystem::Storage:
      return "storage";
  }
  return "unknown";
}

std::string_view to_string(const SettingsChange change) noexcept {
  switch (change) {
    case SettingsChange::LiveCompatible:
      return "live_compatible";
    case SettingsChange::RestartRequired:
      return "restart_required";
  }
  return "unknown";
}

std::string_view to_string(const CoordinatorError error) noexcept {
  switch (error) {
    case CoordinatorError::None:
      return "none";
    case CoordinatorError::InvalidArgument:
      return "invalid_argument";
    case CoordinatorError::InvalidState:
      return "invalid_state";
    case CoordinatorError::NoConfiguration:
      return "no_configuration";
    case CoordinatorError::StaleSettingsRevision:
      return "stale_settings_revision";
    case CoordinatorError::AlreadyRunning:
      return "already_running";
    case CoordinatorError::QueueFull:
      return "queue_full";
    case CoordinatorError::JobNotFound:
      return "job_not_found";
    case CoordinatorError::RetryUnavailable:
      return "retry_unavailable";
    case CoordinatorError::MismatchedEvent:
      return "mismatched_event";
    case CoordinatorError::IdExhausted:
      return "id_exhausted";
  }
  return "unknown";
}

RecorderCoordinator::RecorderCoordinator(RecorderPorts& ports, const CoordinatorOptions options)
    : ports_(ports), options_(options) {
  if (options_.maximum_concurrent_finalizations == 0 || options_.maximum_retry_attempts == 0) {
    throw std::invalid_argument("RecorderCoordinator bounds must be greater than zero");
  }
}

CommandResult RecorderCoordinator::configure(RecorderConfiguration configuration,
                                             const SettingsChange change) {
  if (configuration.revision == 0) {
    return error_result(CoordinatorError::InvalidArgument,
                        "Settings revision zero is reserved for unconfigured state.");
  }
  if (desired_configuration_.has_value() &&
      configuration.revision <= desired_configuration_->revision) {
    return error_result(CoordinatorError::StaleSettingsRevision,
                        "Settings revisions must increase monotonically.");
  }

  desired_configuration_ = std::move(configuration);
  status_.desired_settings_revision = desired_configuration_->revision;
  increment_generation();

  switch (status_.state) {
    case RecorderState::Stopped:
    case RecorderState::Faulted:
      return {};

    case RecorderState::Starting:
      pending_change_requires_restart_ =
          pending_change_requires_restart_ || change == SettingsChange::RestartRequired;
      status_.restart_pending = pending_change_requires_restart_;
      return {};

    case RecorderState::Stopping:
      if (status_.restart_pending) {
        pending_change_requires_restart_ = true;
      }
      return {};

    case RecorderState::Buffering:
    case RecorderState::Saving:
      if (change == SettingsChange::RestartRequired) {
        begin_restart();
      } else if (!status_.applying_settings_revision.has_value()) {
        dispatch_latest_live_settings();
      }
      return {};
  }
  return {};
}

CommandResult RecorderCoordinator::start() {
  if (!desired_configuration_.has_value()) {
    return error_result(CoordinatorError::NoConfiguration,
                        "Configure the recorder before starting it.");
  }
  if (status_.state != RecorderState::Stopped) {
    return error_result(CoordinatorError::AlreadyRunning,
                        "The recorder is already active or transitioning.");
  }

  status_.state = RecorderState::Starting;
  status_.pipeline_expected = true;
  status_.restart_pending = false;
  pending_change_requires_restart_ = false;
  starting_revision_ = desired_configuration_->revision;
  increment_generation();
  ports_.start_pipeline(*desired_configuration_);
  return {};
}

CommandResult RecorderCoordinator::stop() {
  if (status_.state == RecorderState::Stopped) {
    return {};
  }
  if (status_.state == RecorderState::Stopping && !status_.restart_pending) {
    return {};
  }

  status_.restart_pending = false;
  pending_change_requires_restart_ = false;
  status_.retry_in_progress = false;
  status_.applying_settings_revision.reset();
  starting_revision_.reset();
  retrying_revision_.reset();
  status_.state = RecorderState::Stopping;
  increment_generation();

  if (status_.pipeline_expected) {
    ports_.stop_pipeline();
  } else if (status_.finalization_jobs.empty()) {
    status_.state = RecorderState::Stopped;
    status_.fault.reset();
    status_.can_retry = false;
    increment_generation();
  }
  return {};
}

bool RecorderCoordinator::valid_pipeline_summary(
    const ActivePipelineSummary& summary, const std::uint64_t expected_revision) const noexcept {
  return summary.settings_revision == expected_revision && summary.settings_revision != 0;
}

CommandResult RecorderCoordinator::pipeline_started(const ActivePipelineSummary& summary) {
  if (status_.state != RecorderState::Starting || status_.retry_in_progress ||
      !starting_revision_.has_value()) {
    return error_result(CoordinatorError::InvalidState,
                        "No full pipeline start is awaiting completion.");
  }
  if (!valid_pipeline_summary(summary, *starting_revision_)) {
    return error_result(CoordinatorError::MismatchedEvent,
                        "The start event settings revision does not match the requested revision.");
  }

  set_active_pipeline(summary);
  starting_revision_.reset();
  retrying_revision_.reset();
  transition_to_running_state();
  increment_generation();

  if (desired_configuration_->revision > summary.settings_revision) {
    if (pending_change_requires_restart_) {
      begin_restart();
    } else {
      dispatch_latest_live_settings();
    }
  } else {
    pending_change_requires_restart_ = false;
    status_.restart_pending = false;
  }
  return {};
}

CommandResult RecorderCoordinator::pipeline_stopped() {
  if (!status_.pipeline_expected) {
    return error_result(CoordinatorError::MismatchedEvent,
                        "The pipeline was already recorded as stopped.");
  }
  if (status_.state != RecorderState::Stopping && status_.state != RecorderState::Faulted) {
    return error_result(CoordinatorError::InvalidState,
                        "A pipeline-stopped event is not expected in the current state.");
  }

  status_.pipeline_expected = false;
  clear_active_pipeline();
  starting_revision_.reset();
  retrying_revision_.reset();
  status_.applying_settings_revision.reset();
  increment_generation();

  if (status_.state == RecorderState::Faulted) {
    return {};
  }
  if (status_.restart_pending) {
    status_.state = RecorderState::Starting;
    status_.pipeline_expected = true;
    status_.restart_pending = false;
    pending_change_requires_restart_ = false;
    starting_revision_ = desired_configuration_->revision;
    increment_generation();
    ports_.start_pipeline(*desired_configuration_);
  } else if (status_.finalization_jobs.empty()) {
    status_.state = RecorderState::Stopped;
    status_.fault.reset();
    status_.can_retry = false;
    increment_generation();
  }
  return {};
}

CommandResult RecorderCoordinator::live_settings_applied(const ActivePipelineSummary& summary) {
  if ((status_.state != RecorderState::Buffering && status_.state != RecorderState::Saving) ||
      !status_.applying_settings_revision.has_value()) {
    return error_result(CoordinatorError::InvalidState,
                        "No live settings application is awaiting completion.");
  }
  if (!valid_pipeline_summary(summary, *status_.applying_settings_revision)) {
    return error_result(CoordinatorError::MismatchedEvent,
                        "The applied settings revision does not match the in-flight revision.");
  }

  set_active_pipeline(summary);
  status_.applying_settings_revision.reset();
  increment_generation();

  if (desired_configuration_->revision > summary.settings_revision) {
    dispatch_latest_live_settings();
  }
  return {};
}

SaveCommandResult RecorderCoordinator::request_save(const std::uint32_t duration_seconds) {
  if (duration_seconds == 0) {
    ++status_.counters.save_requests_rejected;
    increment_generation();
    return save_error(CoordinatorError::InvalidArgument,
                      "Clip duration must be greater than zero.");
  }
  if (status_.state != RecorderState::Buffering && status_.state != RecorderState::Saving) {
    ++status_.counters.save_requests_rejected;
    increment_generation();
    return save_error(CoordinatorError::InvalidState,
                      "Clips can be requested only while the replay buffer is active.");
  }
  if (status_.finalization_jobs.size() >= options_.maximum_concurrent_finalizations) {
    ++status_.counters.save_requests_rejected;
    increment_generation();
    return save_error(CoordinatorError::QueueFull, "The bounded clip-finalization queue is full.");
  }
  if (next_request_id_ == std::numeric_limits<SaveRequestId>::max() ||
      next_job_id_ == std::numeric_limits<FinalizationJobId>::max()) {
    ++status_.counters.save_requests_rejected;
    increment_generation();
    return save_error(CoordinatorError::IdExhausted,
                      "Clip request identifiers are exhausted for this process.");
  }

  FinalizationJob job{
      .id = next_job_id_++,
      .request_id = next_request_id_++,
      .duration_seconds = duration_seconds,
      .settings_revision = status_.active_settings_revision.value(),
      .target_id = status_.active_pipeline->target.id,
  };
  status_.finalization_jobs.push_back(job);
  ++status_.counters.save_requests_accepted;
  status_.state = RecorderState::Saving;
  increment_generation();
  ports_.finalize_clip(job);
  return {.request_id = job.request_id, .job_id = job.id};
}

CommandResult RecorderCoordinator::finalization_completed(const FinalizationJobId job_id,
                                                          const bool succeeded,
                                                          std::string detail) {
  const auto found = std::ranges::find_if(status_.finalization_jobs,
                                          [job_id](const auto& job) { return job.id == job_id; });
  if (found == status_.finalization_jobs.end()) {
    return error_result(CoordinatorError::JobNotFound,
                        "No active finalization job has the supplied identifier.");
  }

  status_.finalization_jobs.erase(found);
  if (succeeded) {
    ++status_.counters.saves_completed;
  } else {
    ++status_.counters.saves_failed;
    status_.last_save_error = std::move(detail);
  }

  if (status_.state == RecorderState::Saving && status_.finalization_jobs.empty()) {
    status_.state = RecorderState::Buffering;
  } else if (status_.state == RecorderState::Stopping && status_.finalization_jobs.empty() &&
             !status_.pipeline_expected && !status_.restart_pending) {
    status_.state = RecorderState::Stopped;
    status_.fault.reset();
    status_.can_retry = false;
  }
  increment_generation();
  return {};
}

CommandResult RecorderCoordinator::report_fault(const RecorderSubsystem subsystem,
                                                const bool retryable, std::string summary,
                                                std::string technical_detail) {
  if (status_.state == RecorderState::Stopped || status_.state == RecorderState::Stopping ||
      status_.state == RecorderState::Faulted) {
    return error_result(CoordinatorError::InvalidState,
                        "Inactive or stopping pipelines cannot report a new recorder fault.");
  }
  if (summary.empty()) {
    return error_result(CoordinatorError::InvalidArgument,
                        "A recorder fault requires a user-facing summary.");
  }

  const auto retries_used = status_.fault.has_value() && status_.fault->subsystem == subsystem
                                ? status_.fault->retries_used
                                : 0;
  status_.fault = RecorderFault{
      .subsystem = subsystem,
      .retryable = retryable,
      .retries_used = retries_used,
      .summary = std::move(summary),
      .technical_detail = std::move(technical_detail),
  };
  status_.state = RecorderState::Faulted;
  status_.retry_in_progress = false;
  status_.applying_settings_revision.reset();
  starting_revision_.reset();
  retrying_revision_.reset();
  pending_change_requires_restart_ = false;
  status_.restart_pending = false;
  status_.can_retry = can_retry_fault();
  increment_generation();
  return {};
}

bool RecorderCoordinator::can_retry_fault() const noexcept {
  return status_.fault.has_value() && status_.fault->retryable &&
         status_.fault->retries_used < options_.maximum_retry_attempts;
}

CommandResult RecorderCoordinator::retry_fault() {
  if (status_.state != RecorderState::Faulted || !can_retry_fault() ||
      !desired_configuration_.has_value()) {
    return error_result(CoordinatorError::RetryUnavailable,
                        "The current recorder fault cannot be retried.");
  }

  ++status_.fault->retries_used;
  status_.state = RecorderState::Starting;
  status_.pipeline_expected = true;
  status_.retry_in_progress = true;
  status_.can_retry = false;
  retrying_revision_ = desired_configuration_->revision;
  increment_generation();
  ports_.retry_subsystem(status_.fault->subsystem, status_.fault->retries_used,
                         *desired_configuration_);
  return {};
}

CommandResult RecorderCoordinator::retry_completed(const RecorderSubsystem subsystem,
                                                   const bool succeeded,
                                                   const ActivePipelineSummary& summary,
                                                   std::string failure_detail) {
  if (status_.state != RecorderState::Starting || !status_.retry_in_progress ||
      !status_.fault.has_value() || status_.fault->subsystem != subsystem ||
      !retrying_revision_.has_value()) {
    return error_result(CoordinatorError::MismatchedEvent,
                        "No matching subsystem retry is awaiting completion.");
  }

  if (!succeeded) {
    status_.state = RecorderState::Faulted;
    status_.retry_in_progress = false;
    retrying_revision_.reset();
    if (!failure_detail.empty()) {
      status_.fault->technical_detail = std::move(failure_detail);
    }
    status_.can_retry = can_retry_fault();
    increment_generation();
    return {};
  }
  if (!valid_pipeline_summary(summary, *retrying_revision_)) {
    return error_result(CoordinatorError::MismatchedEvent,
                        "The recovered pipeline does not match the desired settings revision.");
  }

  set_active_pipeline(summary);
  status_.fault.reset();
  status_.retry_in_progress = false;
  retrying_revision_.reset();
  status_.can_retry = false;
  transition_to_running_state();
  increment_generation();
  if (desired_configuration_->revision > summary.settings_revision) {
    if (pending_change_requires_restart_) {
      begin_restart();
    } else {
      dispatch_latest_live_settings();
    }
  }
  return {};
}

RecorderStatus RecorderCoordinator::status() const {
  return status_;
}

void RecorderCoordinator::increment_generation() noexcept {
  ++status_.generation;
}

void RecorderCoordinator::set_active_pipeline(const ActivePipelineSummary& summary) {
  status_.active_pipeline = summary;
  status_.active_settings_revision = summary.settings_revision;
  status_.pipeline_expected = true;
}

void RecorderCoordinator::clear_active_pipeline() {
  status_.active_pipeline.reset();
  status_.active_settings_revision.reset();
}

void RecorderCoordinator::transition_to_running_state() noexcept {
  status_.state =
      status_.finalization_jobs.empty() ? RecorderState::Buffering : RecorderState::Saving;
}

void RecorderCoordinator::begin_restart() {
  status_.state = RecorderState::Stopping;
  status_.restart_pending = true;
  status_.applying_settings_revision.reset();
  pending_change_requires_restart_ = true;
  increment_generation();
  if (status_.pipeline_expected) {
    ports_.stop_pipeline();
  }
}

void RecorderCoordinator::dispatch_latest_live_settings() {
  status_.applying_settings_revision = desired_configuration_->revision;
  increment_generation();
  ports_.apply_live_settings(*desired_configuration_);
}

}  // namespace naddle::recorder
