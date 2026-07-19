#include <chrono>
#include <cstdlib>
#include <iostream>
#include <naddle/runtime/command_dispatcher.hpp>
#include <optional>

namespace {

class DoctorPorts final : public naddle::recorder::RecorderPorts {
 public:
  void start_pipeline(
      const naddle::recorder::RecorderConfiguration& configuration) noexcept override {
    last_start = configuration;
    ++start_count;
    std::cout << "  action start revision=" << configuration.revision << '\n';
  }

  void stop_pipeline() noexcept override {
    ++stop_count;
    std::cout << "  action stop\n";
  }

  void apply_live_settings(
      const naddle::recorder::RecorderConfiguration& configuration) noexcept override {
    std::cout << "  action apply revision=" << configuration.revision << '\n';
  }

  void finalize_clip(const naddle::recorder::FinalizationJob& job) noexcept override {
    jobs.push_back(job);
    std::cout << "  action finalize job=" << job.id << " duration=" << job.duration_seconds
              << "s\n";
  }

  void retry_subsystem(naddle::recorder::RecorderSubsystem, std::uint32_t,
                       const naddle::recorder::RecorderConfiguration&) noexcept override {}

  std::optional<naddle::recorder::RecorderConfiguration> last_start;
  std::vector<naddle::recorder::FinalizationJob> jobs;
  std::size_t start_count{};
  std::size_t stop_count{};
};

class DoctorSettings final : public naddle::runtime::RuntimeSettingsSource {
 public:
  [[nodiscard]] std::optional<naddle::runtime::ResolvedSettings> load(
      const std::uint64_t revision) override {
    ++loads;
    if (revision != 42) {
      return std::nullopt;
    }

    naddle::AppSettings settings;
    settings.capture_mode = naddle::CaptureMode::window;
    settings.capture_target_id = "doctor-window";
    settings.video.width = 1920;
    settings.video.height = 1080;
    settings.video.encoder = naddle::EncoderPreference::nvidia;
    settings.audio.voice_chat_process = "voice.exe";
    return naddle::runtime::ResolvedSettings{
        .settings = std::move(settings),
        .change = naddle::recorder::SettingsChange::RestartRequired,
    };
  }

  std::size_t loads{};
};

[[nodiscard]] naddle::recorder::ActivePipelineSummary active_summary(
    const naddle::recorder::RecorderConfiguration& configuration) {
  return {
      .settings_revision = configuration.revision,
      .target = configuration.target,
      .audio = configuration.audio,
      .encoder = configuration.encoder,
  };
}

[[nodiscard]] naddle::service::CommandCode result_code(const naddle::service::Message& response) {
  const auto result = naddle::service::parse_command_result(response);
  return result.has_value() ? result->code : naddle::service::CommandCode::internal_error;
}

[[nodiscard]] bool same_message(const naddle::service::Message& left,
                                const naddle::service::Message& right) {
  return left.version == right.version && left.kind == right.kind &&
         left.request_id == right.request_id && left.payload == right.payload;
}

}  // namespace

int main() {
  DoctorPorts ports;
  naddle::recorder::RecorderCoordinator coordinator(
      ports, {.maximum_concurrent_finalizations = 3, .maximum_retry_attempts = 2});
  DoctorSettings settings;
  naddle::runtime::RecorderRuntimeDispatcher runtime(coordinator, settings);

  std::cout << "Naddle recorder runtime scripted diagnostic\n";
  const auto hello = runtime.dispatch(naddle::service::make_hello(1, 1, 1));
  const auto hello_ack = naddle::service::parse_hello_ack(hello);
  if (!hello_ack.has_value()) {
    return EXIT_FAILURE;
  }
  std::cout << "  hello version=" << hello_ack->selected_version << " capabilities=0x" << std::hex
            << hello_ack->capabilities << std::dec << '\n';

  const auto apply_request = naddle::service::make_apply_settings(2, 42);
  const auto apply_first = runtime.dispatch(apply_request);
  const auto apply_retry = runtime.dispatch(apply_request);
  if (result_code(apply_first) != naddle::service::CommandCode::success ||
      !same_message(apply_first, apply_retry) || settings.loads != 1) {
    return EXIT_FAILURE;
  }
  std::cout << "  exact apply retry replayed without a second settings load\n";

  const auto start_request = naddle::service::make_start_buffering(3);
  const auto start_first = runtime.dispatch(start_request);
  const auto start_retry = runtime.dispatch(start_request);
  if (result_code(start_first) != naddle::service::CommandCode::success ||
      !same_message(start_first, start_retry) || ports.start_count != 1 ||
      !ports.last_start.has_value()) {
    return EXIT_FAILURE;
  }
  if (coordinator.pipeline_started(active_summary(*ports.last_start)).error !=
      naddle::recorder::CoordinatorError::None) {
    return EXIT_FAILURE;
  }
  std::cout << "  exact start retry emitted one pipeline action\n";

  const naddle::input::ReplayHotkeyEvent hotkey{
      .action_id = 30,
      .replay_duration = std::chrono::seconds(30),
      .monotonic_timestamp_nanoseconds = 1,
  };
  if (!runtime.dispatch_hotkey(hotkey).accepted) {
    return EXIT_FAILURE;
  }

  const auto save_request = naddle::service::make_save_clip(4, 60'000);
  const auto save_first = runtime.dispatch(save_request);
  const auto save_retry = runtime.dispatch(save_request);
  if (result_code(save_first) != naddle::service::CommandCode::success ||
      !same_message(save_first, save_retry) || ports.jobs.size() != 2) {
    return EXIT_FAILURE;
  }
  std::cout << "  hotkey plus replay-safe IPC save produced exactly two jobs\n";

  const auto conflict = runtime.dispatch(naddle::service::make_save_clip(4, 120'000));
  if (result_code(conflict) != naddle::service::CommandCode::duplicate_request_id) {
    return EXIT_FAILURE;
  }
  std::cout << "  changed request with reused ID rejected\n";

  for (const auto& job : ports.jobs) {
    if (coordinator.finalization_completed(job.id, true).error !=
        naddle::recorder::CoordinatorError::None) {
      return EXIT_FAILURE;
    }
  }
  const auto status_response = runtime.dispatch(naddle::service::make_status_request(5));
  const auto protocol_status = naddle::service::parse_status_response(status_response);
  const auto sanitized = runtime.sanitized_status();
  if (!protocol_status.has_value() || protocol_status->saved_clip_count != 2 ||
      sanitized.saved_clip_count != 2 || sanitized.target_kind != "window") {
    return EXIT_FAILURE;
  }
  std::cout << "  sanitized status state=" << naddle::recorder::to_string(sanitized.state)
            << " revision=" << sanitized.desired_settings_revision
            << " saved=" << sanitized.saved_clip_count << " target_kind=" << sanitized.target_kind
            << '\n';

  if (result_code(runtime.dispatch(naddle::service::make_stop_buffering(6))) !=
          naddle::service::CommandCode::success ||
      coordinator.pipeline_stopped().error != naddle::recorder::CoordinatorError::None ||
      coordinator.status().state != naddle::recorder::RecorderState::Stopped ||
      ports.stop_count != 1) {
    return EXIT_FAILURE;
  }

  std::cout << "Recorder runtime scripted diagnostic: PASS\n";
  return EXIT_SUCCESS;
}
