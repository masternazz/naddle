#include <cstdlib>
#include <iostream>
#include <naddle/recorder/coordinator.hpp>
#include <string_view>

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

class ConsolePorts final : public RecorderPorts {
 public:
  void start_pipeline(const RecorderConfiguration& configuration) noexcept override {
    std::cout << "  action start_pipeline revision=" << configuration.revision << '\n';
  }

  void stop_pipeline() noexcept override {
    std::cout << "  action stop_pipeline\n";
  }

  void apply_live_settings(const RecorderConfiguration& configuration) noexcept override {
    std::cout << "  action apply_live_settings revision=" << configuration.revision << '\n';
  }

  void finalize_clip(const FinalizationJob& job) noexcept override {
    std::cout << "  action finalize_clip job=" << job.id << " request=" << job.request_id
              << " duration=" << job.duration_seconds << "s\n";
  }

  void retry_subsystem(const RecorderSubsystem subsystem, const std::uint32_t attempt,
                       const RecorderConfiguration& configuration) noexcept override {
    std::cout << "  action retry_subsystem subsystem=" << naddle::recorder::to_string(subsystem)
              << " attempt=" << attempt << " revision=" << configuration.revision << '\n';
  }
};

[[nodiscard]] RecorderConfiguration configuration(const std::uint64_t revision) {
  return {
      .revision = revision,
      .target = {.id = "game:demo", .name = "Demo Game", .kind = "window"},
      .audio = {.tracks = {"compatibility", "game", "microphone"},
                .microphone = "Default microphone"},
      .encoder = {.name = "Hardware H.264 Encoder",
                  .codec = "H.264",
                  .adapter = "Primary GPU",
                  .width = 1920,
                  .height = 1080,
                  .frames_per_second = revision == 1 ? 60U : 120U,
                  .hardware = true},
  };
}

[[nodiscard]] ActivePipelineSummary active_summary(const std::uint64_t revision) {
  const auto configured = configuration(revision);
  return {
      .settings_revision = revision,
      .target = configured.target,
      .audio = configured.audio,
      .encoder = configured.encoder,
  };
}

void print_status(const RecorderCoordinator& coordinator, const std::string_view label) {
  const auto status = coordinator.status();
  std::cout << "  status " << label << " state=" << naddle::recorder::to_string(status.state)
            << " generation=" << status.generation
            << " desired_revision=" << status.desired_settings_revision << " active_revision=";
  if (status.active_settings_revision.has_value()) {
    std::cout << *status.active_settings_revision;
  } else {
    std::cout << "none";
  }
  std::cout << " jobs=" << status.finalization_jobs.size()
            << " retry=" << (status.retry_in_progress ? "yes" : "no") << '\n';
}

[[nodiscard]] bool accepted(const naddle::recorder::CommandResult& result,
                            const std::string_view operation) {
  if (result.error == CoordinatorError::None) {
    return true;
  }
  std::cerr << "FAILED " << operation << ": " << naddle::recorder::to_string(result.error) << " ("
            << result.detail << ")\n";
  return false;
}

}  // namespace

int main() {
  ConsolePorts ports;
  RecorderCoordinator coordinator(
      ports, {.maximum_concurrent_finalizations = 2, .maximum_retry_attempts = 2});

  std::cout << "Naddle recorder coordinator scripted diagnostic\n";
  print_status(coordinator, "initial");

  if (!accepted(coordinator.configure(configuration(1), SettingsChange::RestartRequired),
                "configure revision 1") ||
      !accepted(coordinator.start(), "start") ||
      !accepted(coordinator.pipeline_started(active_summary(1)), "pipeline_started")) {
    return EXIT_FAILURE;
  }
  print_status(coordinator, "buffer ready");

  const auto short_clip = coordinator.request_save(30);
  const auto long_clip = coordinator.request_save(120);
  if (short_clip.error != CoordinatorError::None || long_clip.error != CoordinatorError::None) {
    std::cerr << "FAILED overlapping save requests\n";
    return EXIT_FAILURE;
  }
  const auto overflow = coordinator.request_save(60);
  std::cout << "  expected queue pressure result=" << naddle::recorder::to_string(overflow.error)
            << '\n';
  if (overflow.error != CoordinatorError::QueueFull) {
    return EXIT_FAILURE;
  }
  print_status(coordinator, "two clips saving");

  if (!accepted(coordinator.configure(configuration(2), SettingsChange::LiveCompatible),
                "configure revision 2") ||
      !accepted(coordinator.live_settings_applied(active_summary(2)), "live settings applied") ||
      !accepted(coordinator.report_fault(RecorderSubsystem::Audio, true,
                                         "Microphone device changed", "device invalidated"),
                "report audio fault") ||
      !accepted(coordinator.retry_fault(), "retry audio") ||
      !accepted(coordinator.retry_completed(RecorderSubsystem::Audio, true, active_summary(2)),
                "audio retry completed")) {
    return EXIT_FAILURE;
  }
  print_status(coordinator, "audio recovered");

  if (!accepted(coordinator.finalization_completed(long_clip.job_id, false, "demo remux failure"),
                "long clip failure") ||
      !accepted(coordinator.finalization_completed(short_clip.job_id, true),
                "short clip success")) {
    return EXIT_FAILURE;
  }
  print_status(coordinator, "finalizers drained");

  if (!accepted(coordinator.stop(), "stop") ||
      !accepted(coordinator.pipeline_stopped(), "pipeline stopped")) {
    return EXIT_FAILURE;
  }
  print_status(coordinator, "complete");

  const auto status = coordinator.status();
  const bool passed = status.state == RecorderState::Stopped &&
                      status.counters.save_requests_accepted == 2 &&
                      status.counters.save_requests_rejected == 1 &&
                      status.counters.saves_completed == 1 && status.counters.saves_failed == 1;
  std::cout << "Scripted coordinator diagnostic: " << (passed ? "PASS" : "FAIL") << '\n';
  return passed ? EXIT_SUCCESS : EXIT_FAILURE;
}
