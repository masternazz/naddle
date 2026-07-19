#include <cstdlib>
#include <iostream>
#include <naddle/recorder/coordinator.hpp>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

using naddle::recorder::ActivePipelineSummary;
using naddle::recorder::CoordinatorError;
using naddle::recorder::FinalizationJob;
using naddle::recorder::RecorderConfiguration;
using naddle::recorder::RecorderCoordinator;
using naddle::recorder::RecorderPorts;
using naddle::recorder::RecorderState;
using naddle::recorder::RecorderSubsystem;
using naddle::recorder::SettingsChange;

enum class ActionType {
  Start,
  Stop,
  Apply,
  Finalize,
  Retry,
};

struct Action {
  ActionType type{ActionType::Start};
  std::uint64_t revision{};
  FinalizationJob job;
  RecorderSubsystem subsystem{RecorderSubsystem::Capture};
  std::uint32_t attempt{};
};

class FakePorts final : public RecorderPorts {
 public:
  void start_pipeline(const RecorderConfiguration& configuration) noexcept override {
    actions.push_back({.type = ActionType::Start, .revision = configuration.revision});
  }

  void stop_pipeline() noexcept override {
    actions.push_back({.type = ActionType::Stop});
  }

  void apply_live_settings(const RecorderConfiguration& configuration) noexcept override {
    actions.push_back({.type = ActionType::Apply, .revision = configuration.revision});
  }

  void finalize_clip(const FinalizationJob& job) noexcept override {
    actions.push_back({.type = ActionType::Finalize, .job = job});
  }

  void retry_subsystem(const RecorderSubsystem subsystem, const std::uint32_t attempt,
                       const RecorderConfiguration& configuration) noexcept override {
    actions.push_back({.type = ActionType::Retry,
                       .revision = configuration.revision,
                       .subsystem = subsystem,
                       .attempt = attempt});
  }

  std::vector<Action> actions;
};

int failures = 0;

void expect(const bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAILED: " << message << '\n';
    ++failures;
  }
}

template <typename Actual, typename Expected>
void expect_equal(const Actual& actual, const Expected& expected, const std::string& message) {
  expect(actual == expected, message);
}

void expect_error(const CoordinatorError actual, const CoordinatorError expected,
                  const std::string& message) {
  expect_equal(actual, expected, message);
}

[[nodiscard]] RecorderConfiguration configuration(const std::uint64_t revision,
                                                  std::string suffix = {}) {
  return {
      .revision = revision,
      .target =
          {
              .id = "target-" + suffix,
              .name = "Game " + suffix,
              .kind = "window",
          },
      .audio =
          {
              .tracks = {"game", "microphone"},
              .microphone = "Mic " + suffix,
          },
      .encoder =
          {
              .name = "Encoder " + suffix,
              .codec = "H.264",
              .adapter = "GPU " + suffix,
              .width = 1920,
              .height = 1080,
              .frames_per_second = 60,
              .hardware = true,
          },
  };
}

[[nodiscard]] ActivePipelineSummary active_summary(const std::uint64_t revision,
                                                   std::string suffix = {}) {
  const auto configured = configuration(revision, std::move(suffix));
  return {
      .settings_revision = revision,
      .target = configured.target,
      .audio = configured.audio,
      .encoder = configured.encoder,
  };
}

void start_buffering(RecorderCoordinator& coordinator, FakePorts& ports,
                     const std::uint64_t revision = 1) {
  expect_error(coordinator
                   .configure(configuration(revision, std::to_string(revision)),
                              SettingsChange::RestartRequired)
                   .error,
               CoordinatorError::None, "test setup configures recorder");
  expect_error(coordinator.start().error, CoordinatorError::None, "test setup starts recorder");
  expect_equal(ports.actions.back().type, ActionType::Start, "start action is dispatched");
  expect_error(
      coordinator.pipeline_started(active_summary(revision, std::to_string(revision))).error,
      CoordinatorError::None, "test setup confirms pipeline start");
  expect_equal(coordinator.status().state, RecorderState::Buffering,
               "test setup reaches buffering");
}

void test_initial_configuration_and_start() {
  FakePorts ports;
  RecorderCoordinator coordinator(ports);
  const auto initial = coordinator.status();
  expect_equal(initial.state, RecorderState::Stopped, "coordinator starts stopped");
  expect_equal(initial.generation, std::uint64_t{0}, "initial generation is zero");
  expect_error(coordinator.start().error, CoordinatorError::NoConfiguration,
               "start requires configuration");
  expect(ports.actions.empty(), "invalid start dispatches no action");

  expect_error(coordinator.configure(configuration(0), SettingsChange::LiveCompatible).error,
               CoordinatorError::InvalidArgument, "revision zero is rejected");
  expect_error(
      coordinator.configure(configuration(1, "one"), SettingsChange::RestartRequired).error,
      CoordinatorError::None, "first revision is accepted");
  expect_equal(coordinator.status().desired_settings_revision, std::uint64_t{1},
               "desired revision is visible in status");
  expect_error(coordinator.configure(configuration(1), SettingsChange::LiveCompatible).error,
               CoordinatorError::StaleSettingsRevision, "duplicate revision is rejected");

  expect_error(coordinator.start().error, CoordinatorError::None, "configured start succeeds");
  expect_equal(coordinator.status().state, RecorderState::Starting, "start enters Starting");
  expect(coordinator.status().pipeline_expected, "start marks pipeline expected");
  expect_equal(ports.actions.size(), std::size_t{1}, "one start command dispatched");
  expect_equal(ports.actions.back().revision, std::uint64_t{1}, "start uses desired revision");
  expect_error(coordinator.start().error, CoordinatorError::AlreadyRunning,
               "duplicate start is rejected");

  expect_error(coordinator.pipeline_started(active_summary(2)).error,
               CoordinatorError::MismatchedEvent, "wrong start revision is rejected");
  expect_equal(coordinator.status().state, RecorderState::Starting,
               "mismatched start leaves state unchanged");
  expect_error(coordinator.pipeline_started(active_summary(1, "active")).error,
               CoordinatorError::None, "matching start event succeeds");
  const auto running = coordinator.status();
  expect_equal(running.state, RecorderState::Buffering, "matching start enters Buffering");
  expect_equal(running.active_settings_revision, std::optional<std::uint64_t>(1),
               "active revision is reported");
  expect_equal(running.active_pipeline->target.id, std::string("target-active"),
               "actual target summary is reported");
}

void test_live_settings_are_coalesced() {
  FakePorts ports;
  RecorderCoordinator coordinator(ports);
  start_buffering(coordinator, ports);

  expect_error(coordinator.configure(configuration(2, "two"), SettingsChange::LiveCompatible).error,
               CoordinatorError::None, "live revision two accepted");
  expect_equal(ports.actions.back().type, ActionType::Apply, "live apply dispatched");
  expect_equal(ports.actions.back().revision, std::uint64_t{2}, "revision two dispatched");
  expect_equal(coordinator.status().applying_settings_revision, std::optional<std::uint64_t>(2),
               "in-flight revision visible");

  const auto action_count = ports.actions.size();
  expect_error(
      coordinator.configure(configuration(3, "three"), SettingsChange::LiveCompatible).error,
      CoordinatorError::None, "newer live revision is accepted while one is in flight");
  expect_equal(ports.actions.size(), action_count, "new live revision is coalesced");
  expect_error(coordinator.live_settings_applied(active_summary(3)).error,
               CoordinatorError::MismatchedEvent, "out-of-order live completion rejected");

  expect_error(coordinator.live_settings_applied(active_summary(2, "two-active")).error,
               CoordinatorError::None, "revision two completion accepted");
  expect_equal(ports.actions.back().type, ActionType::Apply, "coalesced apply dispatched next");
  expect_equal(ports.actions.back().revision, std::uint64_t{3}, "latest coalesced revision used");
  expect_error(coordinator.live_settings_applied(active_summary(3, "three-active")).error,
               CoordinatorError::None, "latest live revision completes");
  expect_equal(coordinator.status().active_settings_revision, std::optional<std::uint64_t>(3),
               "latest live revision becomes active");
  expect(!coordinator.status().applying_settings_revision.has_value(),
         "no settings remain in flight");
}

void test_changes_during_start() {
  FakePorts ports;
  RecorderCoordinator coordinator(ports);
  expect_error(coordinator.configure(configuration(1), SettingsChange::RestartRequired).error,
               CoordinatorError::None, "initial configure succeeds");
  expect_error(coordinator.start().error, CoordinatorError::None, "initial start succeeds");
  expect_error(coordinator.configure(configuration(2), SettingsChange::LiveCompatible).error,
               CoordinatorError::None, "live change during start is staged");
  expect_error(coordinator.pipeline_started(active_summary(1)).error, CoordinatorError::None,
               "original start completes");
  expect_equal(coordinator.status().state, RecorderState::Buffering,
               "live-compatible change keeps pipeline running");
  expect_equal(ports.actions.back().type, ActionType::Apply,
               "staged live settings apply after start");
  expect_equal(ports.actions.back().revision, std::uint64_t{2}, "staged live revision dispatched");

  FakePorts restart_ports;
  RecorderCoordinator restart_coordinator(restart_ports);
  expect_error(
      restart_coordinator.configure(configuration(1), SettingsChange::RestartRequired).error,
      CoordinatorError::None, "restart test configures");
  expect_error(restart_coordinator.start().error, CoordinatorError::None, "restart test starts");
  expect_error(
      restart_coordinator.configure(configuration(2), SettingsChange::RestartRequired).error,
      CoordinatorError::None, "restart-required change during start is staged");
  expect_error(restart_coordinator.pipeline_started(active_summary(1)).error,
               CoordinatorError::None, "old start completion accepted before restart");
  expect_equal(restart_coordinator.status().state, RecorderState::Stopping,
               "staged restart enters Stopping");
  expect(restart_coordinator.status().restart_pending, "restart is visible in status");
  expect_equal(restart_ports.actions.back().type, ActionType::Stop, "pipeline stop dispatched");
  expect_error(restart_coordinator.pipeline_stopped().error, CoordinatorError::None,
               "restart stop completion accepted");
  expect_equal(restart_coordinator.status().state, RecorderState::Starting,
               "restart returns to Starting");
  expect_equal(restart_ports.actions.back().type, ActionType::Start,
               "new pipeline start dispatched");
  expect_equal(restart_ports.actions.back().revision, std::uint64_t{2},
               "restart uses latest desired revision");
}

void test_restart_uses_latest_revision() {
  FakePorts ports;
  RecorderCoordinator coordinator(ports);
  start_buffering(coordinator, ports);
  expect_error(coordinator.configure(configuration(2), SettingsChange::RestartRequired).error,
               CoordinatorError::None, "active restart setting accepted");
  expect_equal(coordinator.status().state, RecorderState::Stopping,
               "restart setting enters Stopping");
  expect_error(coordinator.configure(configuration(3), SettingsChange::LiveCompatible).error,
               CoordinatorError::None, "new revision can arrive while stopping");
  expect_error(coordinator.pipeline_stopped().error, CoordinatorError::None,
               "pipeline stop completes restart");
  expect_equal(ports.actions.back().type, ActionType::Start, "restart start action dispatched");
  expect_equal(ports.actions.back().revision, std::uint64_t{3},
               "restart starts latest desired revision");
  expect_error(coordinator.pipeline_started(active_summary(3)).error, CoordinatorError::None,
               "latest restarted pipeline becomes active");
  expect_equal(coordinator.status().state, RecorderState::Buffering,
               "restart returns to Buffering");
}

void test_overlapping_saves_and_bound() {
  FakePorts ports;
  RecorderCoordinator coordinator(
      ports, {.maximum_concurrent_finalizations = 2, .maximum_retry_attempts = 3});
  start_buffering(coordinator, ports);

  const auto first = coordinator.request_save(30);
  const auto second = coordinator.request_save(120);
  expect_error(first.error, CoordinatorError::None, "first save accepted");
  expect_error(second.error, CoordinatorError::None, "overlapping save accepted");
  expect(first.job_id != second.job_id && first.request_id != second.request_id,
         "overlapping saves have independent IDs");
  expect_equal(coordinator.status().state, RecorderState::Saving, "active jobs enter Saving");
  expect_equal(coordinator.status().finalization_jobs.size(), std::size_t{2},
               "both jobs are visible");
  expect_equal(coordinator.status().finalization_jobs[0].duration_seconds, std::uint32_t{30},
               "first duration retained");
  expect_equal(coordinator.status().finalization_jobs[1].duration_seconds, std::uint32_t{120},
               "second duration retained");

  const auto full = coordinator.request_save(60);
  expect_error(full.error, CoordinatorError::QueueFull, "bounded queue rejects overflow");
  expect_equal(coordinator.status().counters.save_requests_rejected, std::uint64_t{1},
               "queue rejection is counted");
  expect_error(coordinator.request_save(0).error, CoordinatorError::InvalidArgument,
               "zero-duration save rejected");

  expect_error(coordinator.finalization_completed(second.job_id, false, "remux failed").error,
               CoordinatorError::None, "jobs may fail out of request order");
  expect_equal(coordinator.status().state, RecorderState::Saving, "one remaining job keeps Saving");
  expect_equal(coordinator.status().last_save_error, std::string("remux failed"),
               "last save error is retained");
  expect_error(coordinator.finalization_completed(first.job_id, true).error, CoordinatorError::None,
               "first job completes");
  const auto finished = coordinator.status();
  expect_equal(finished.state, RecorderState::Buffering, "last completion returns to Buffering");
  expect_equal(finished.counters.save_requests_accepted, std::uint64_t{2},
               "accepted saves counted");
  expect_equal(finished.counters.saves_completed, std::uint64_t{1}, "successful save counted");
  expect_equal(finished.counters.saves_failed, std::uint64_t{1}, "failed save counted");
  expect_error(coordinator.finalization_completed(first.job_id, true).error,
               CoordinatorError::JobNotFound, "duplicate completion rejected");
}

void test_stop_waits_for_pipeline_and_jobs() {
  FakePorts ports;
  RecorderCoordinator coordinator(ports);
  start_buffering(coordinator, ports);
  const auto save = coordinator.request_save(30);
  expect_error(coordinator.stop().error, CoordinatorError::None, "stop accepted while saving");
  expect_equal(coordinator.status().state, RecorderState::Stopping, "stop enters Stopping");
  expect_equal(ports.actions.back().type, ActionType::Stop, "pipeline stop dispatched");
  const auto action_count = ports.actions.size();
  expect_error(coordinator.stop().error, CoordinatorError::None, "repeated stop is idempotent");
  expect_equal(ports.actions.size(), action_count, "repeated stop emits no action");

  expect_error(coordinator.pipeline_stopped().error, CoordinatorError::None,
               "pipeline may stop before finalizer");
  expect_equal(coordinator.status().state, RecorderState::Stopping,
               "active job holds Stopping after pipeline stops");
  expect(!coordinator.status().pipeline_expected, "pipeline is recorded stopped");
  expect_error(coordinator.finalization_completed(save.job_id, true).error, CoordinatorError::None,
               "final job completes after pipeline");
  expect_equal(coordinator.status().state, RecorderState::Stopped, "both conditions complete stop");

  FakePorts reverse_ports;
  RecorderCoordinator reverse(reverse_ports);
  start_buffering(reverse, reverse_ports);
  const auto reverse_save = reverse.request_save(30);
  expect_error(reverse.stop().error, CoordinatorError::None, "reverse stop accepted");
  expect_error(reverse.finalization_completed(reverse_save.job_id, true).error,
               CoordinatorError::None, "job may finish before pipeline");
  expect_equal(reverse.status().state, RecorderState::Stopping,
               "pipeline holds Stopping after job finishes");
  expect_error(reverse.pipeline_stopped().error, CoordinatorError::None,
               "pipeline finishes reverse stop");
  expect_equal(reverse.status().state, RecorderState::Stopped,
               "reverse completion order also stops");
}

void test_fault_retry_success_and_settings_change() {
  FakePorts ports;
  RecorderCoordinator coordinator(
      ports, {.maximum_concurrent_finalizations = 3, .maximum_retry_attempts = 2});
  start_buffering(coordinator, ports);
  const auto save = coordinator.request_save(30);
  expect_error(coordinator
                   .report_fault(RecorderSubsystem::Audio, true, "Microphone disconnected",
                                 "device invalidated")
                   .error,
               CoordinatorError::None, "retryable fault accepted");
  auto status = coordinator.status();
  expect_equal(status.state, RecorderState::Faulted, "fault enters Faulted");
  expect(status.can_retry, "retryable fault advertises retry");
  expect_equal(status.finalization_jobs.size(), std::size_t{1},
               "fault does not discard finalization jobs");

  expect_error(coordinator.retry_fault().error, CoordinatorError::None, "fault retry starts");
  expect_equal(coordinator.status().state, RecorderState::Starting, "retry uses Starting state");
  expect(coordinator.status().pipeline_expected,
         "in-flight retry is treated as pipeline work for stop safety");
  expect(coordinator.status().retry_in_progress, "retry is visible in status");
  expect_equal(ports.actions.back().type, ActionType::Retry, "targeted retry dispatched");
  expect_equal(ports.actions.back().subsystem, RecorderSubsystem::Audio,
               "faulted subsystem is retried");
  expect_equal(ports.actions.back().attempt, std::uint32_t{1}, "first retry attempt numbered");

  expect_error(coordinator.configure(configuration(2), SettingsChange::LiveCompatible).error,
               CoordinatorError::None, "settings can advance during retry");
  expect_error(
      coordinator.retry_completed(RecorderSubsystem::Capture, true, active_summary(1)).error,
      CoordinatorError::MismatchedEvent, "wrong retry subsystem rejected");
  expect_error(coordinator.retry_completed(RecorderSubsystem::Audio, true, active_summary(1)).error,
               CoordinatorError::None, "matching retry succeeds at dispatched revision");
  status = coordinator.status();
  expect_equal(status.state, RecorderState::Saving,
               "successful retry returns to Saving when a job remains");
  expect(!status.fault.has_value(), "successful retry clears fault");
  expect_equal(status.applying_settings_revision, std::optional<std::uint64_t>(2),
               "newer live settings apply after retry");
  expect_equal(ports.actions.back().type, ActionType::Apply, "post-retry live apply dispatched");
  expect_error(coordinator.live_settings_applied(active_summary(2)).error, CoordinatorError::None,
               "post-retry settings complete");
  expect_error(coordinator.finalization_completed(save.job_id, true).error, CoordinatorError::None,
               "preserved job completes");
  expect_equal(coordinator.status().state, RecorderState::Buffering,
               "recovered recorder continues buffering");
}

void test_retry_bound_and_fatal_fault() {
  FakePorts ports;
  RecorderCoordinator coordinator(
      ports, {.maximum_concurrent_finalizations = 1, .maximum_retry_attempts = 2});
  start_buffering(coordinator, ports);
  expect_error(coordinator.report_fault(RecorderSubsystem::Encoder, true, "Encoder reset").error,
               CoordinatorError::None, "recoverable encoder fault accepted");
  expect_error(coordinator.retry_fault().error, CoordinatorError::None, "retry one starts");
  expect_error(
      coordinator.retry_completed(RecorderSubsystem::Encoder, false, {}, "attempt one").error,
      CoordinatorError::None, "retry one failure recorded");
  expect(coordinator.status().can_retry, "one retry remains");
  expect_equal(coordinator.status().fault->retries_used, std::uint32_t{1},
               "first attempt retained");
  expect_error(coordinator.retry_fault().error, CoordinatorError::None, "retry two starts");
  expect_error(
      coordinator.retry_completed(RecorderSubsystem::Encoder, false, {}, "attempt two").error,
      CoordinatorError::None, "retry two failure recorded");
  expect(!coordinator.status().can_retry, "retry budget is exhausted");
  expect_error(coordinator.retry_fault().error, CoordinatorError::RetryUnavailable,
               "retry beyond bound rejected");
  expect_equal(ports.actions.back().attempt, std::uint32_t{2}, "no third retry action dispatched");

  FakePorts fatal_ports;
  RecorderCoordinator fatal(fatal_ports);
  start_buffering(fatal, fatal_ports);
  expect_error(fatal.report_fault(RecorderSubsystem::Storage, false, "Disk is full").error,
               CoordinatorError::None, "fatal storage fault accepted");
  expect(!fatal.status().can_retry, "fatal fault is not retryable");
  expect_error(fatal.retry_fault().error, CoordinatorError::RetryUnavailable,
               "fatal retry rejected");
}

void test_stop_from_fault_and_events() {
  FakePorts ports;
  RecorderCoordinator coordinator(ports);
  start_buffering(coordinator, ports);
  expect_error(coordinator.pipeline_stopped().error, CoordinatorError::InvalidState,
               "unsolicited pipeline stop rejected while buffering");
  expect_error(coordinator.report_fault(RecorderSubsystem::Capture, true, "Target closed").error,
               CoordinatorError::None, "capture fault accepted");
  expect_error(coordinator.report_fault(RecorderSubsystem::Audio, true, "second fault").error,
               CoordinatorError::InvalidState, "faulted state does not reset retry budget");
  expect_error(coordinator.pipeline_stopped().error, CoordinatorError::None,
               "faulted pipeline may report it stopped");
  expect_equal(coordinator.status().state, RecorderState::Faulted,
               "pipeline stop preserves fault for inspection");
  expect_error(coordinator.stop().error, CoordinatorError::None, "stop clears stopped fault");
  expect_equal(coordinator.status().state, RecorderState::Stopped,
               "faulted recorder with no pipeline stops immediately");
  expect(!coordinator.status().fault.has_value(), "explicit stop clears fault");
  expect_error(coordinator.pipeline_stopped().error, CoordinatorError::MismatchedEvent,
               "duplicate stopped event rejected");
}

void test_status_snapshot_and_names() {
  FakePorts ports;
  RecorderCoordinator coordinator(ports);
  start_buffering(coordinator, ports);
  auto snapshot = coordinator.status();
  const auto generation = snapshot.generation;
  snapshot.state = RecorderState::Faulted;
  expect_equal(coordinator.status().state, RecorderState::Buffering,
               "status returns an independent snapshot");
  const auto save = coordinator.request_save(10);
  expect(coordinator.status().generation > generation, "status generation advances on mutation");
  expect_equal(naddle::recorder::to_string(RecorderState::Saving), std::string_view("saving"),
               "state name");
  expect_equal(naddle::recorder::to_string(RecorderSubsystem::Replay), std::string_view("replay"),
               "subsystem name");
  expect_equal(naddle::recorder::to_string(SettingsChange::RestartRequired),
               std::string_view("restart_required"), "settings change name");
  expect_equal(naddle::recorder::to_string(CoordinatorError::QueueFull),
               std::string_view("queue_full"), "error name");
  expect_error(coordinator.finalization_completed(save.job_id, true).error, CoordinatorError::None,
               "status test job completes");
}

void test_invalid_options() {
  FakePorts ports;
  bool threw = false;
  try {
    const RecorderCoordinator invalid(
        ports, {.maximum_concurrent_finalizations = 0, .maximum_retry_attempts = 1});
    static_cast<void>(invalid);
  } catch (const std::invalid_argument&) {
    threw = true;
  }
  expect(threw, "zero finalization bound is rejected");
}

}  // namespace

int main() {
  test_initial_configuration_and_start();
  test_live_settings_are_coalesced();
  test_changes_during_start();
  test_restart_uses_latest_revision();
  test_overlapping_saves_and_bound();
  test_stop_waits_for_pipeline_and_jobs();
  test_fault_retry_success_and_settings_change();
  test_retry_bound_and_fatal_fault();
  test_stop_from_fault_and_events();
  test_status_snapshot_and_names();
  test_invalid_options();

  if (failures == 0) {
    std::cout << "All Naddle recorder-coordinator tests passed.\n";
    return EXIT_SUCCESS;
  }

  std::cerr << failures << " recorder-coordinator test(s) failed.\n";
  return EXIT_FAILURE;
}
