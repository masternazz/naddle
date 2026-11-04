#include <chrono>
#include <cstdlib>
#include <iostream>
#include <naddle/runtime/command_dispatcher.hpp>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

using naddle::runtime::RecorderRuntimeDispatcher;
using naddle::runtime::ResolvedSettings;
using naddle::runtime::RuntimeSettingsSource;

class FakeRecorderPorts final : public naddle::recorder::RecorderPorts {
 public:
  void start_pipeline(
      const naddle::recorder::RecorderConfiguration& configuration) noexcept override {
    starts.push_back(configuration);
  }

  void stop_pipeline() noexcept override {
    ++stops;
  }

  void apply_live_settings(
      const naddle::recorder::RecorderConfiguration& configuration) noexcept override {
    applies.push_back(configuration);
  }

  void finalize_clip(const naddle::recorder::FinalizationJob& job) noexcept override {
    finalizations.push_back(job);
  }

  void retry_subsystem(naddle::recorder::RecorderSubsystem, std::uint32_t,
                       const naddle::recorder::RecorderConfiguration&) noexcept override {}

  std::vector<naddle::recorder::RecorderConfiguration> starts;
  std::vector<naddle::recorder::RecorderConfiguration> applies;
  std::vector<naddle::recorder::FinalizationJob> finalizations;
  std::size_t stops{};
};

class FakeSettingsSource final : public RuntimeSettingsSource {
 public:
  [[nodiscard]] std::optional<ResolvedSettings> load(const std::uint64_t revision) override {
    ++load_calls;
    if (throw_on_load) {
      throw std::runtime_error("fake settings failure");
    }
    for (const auto& [stored_revision, resolved] : revisions) {
      if (stored_revision == revision) {
        return resolved;
      }
    }
    return std::nullopt;
  }

  std::vector<std::pair<std::uint64_t, ResolvedSettings>> revisions;
  std::size_t load_calls{};
  bool throw_on_load{};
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

[[nodiscard]] naddle::AppSettings valid_settings(const std::string& suffix = {}) {
  naddle::AppSettings settings;
  settings.capture_mode = naddle::CaptureMode::window;
  settings.capture_target_id = "secret-target-" + suffix;
  settings.video.width = 1920;
  settings.video.height = 1080;
  settings.video.frames_per_second = 60;
  settings.video.bitrate_bits_per_second = 20'000'000;
  settings.video.encoder = naddle::EncoderPreference::nvidia;
  settings.video.codec = naddle::CodecPreference::h264;
  settings.audio.microphone_device_id = "secret-microphone-" + suffix;
  settings.audio.voice_chat_process = "voice.exe";
  return settings;
}

[[nodiscard]] naddle::recorder::ActivePipelineSummary active_summary(
    const naddle::recorder::RecorderConfiguration& configuration) {
  return {
      .settings_revision = configuration.revision,
      .target = configuration.target,
      .audio = configuration.audio,
      .encoder = configuration.encoder,
  };
}

[[nodiscard]] naddle::service::CommandResult command_result(
    const naddle::service::Message& response) {
  const auto parsed = naddle::service::parse_command_result(response);
  if (!parsed.has_value()) {
    throw std::runtime_error("test expected a command-result response");
  }
  return *parsed;
}

void expect_code(const naddle::service::Message& response,
                 const naddle::service::CommandCode expected, const std::string& message) {
  expect_equal(command_result(response).code, expected, message);
}

[[nodiscard]] bool same_message(const naddle::service::Message& left,
                                const naddle::service::Message& right) {
  return left.version == right.version && left.kind == right.kind &&
         left.request_id == right.request_id && left.payload == right.payload;
}

void configure_and_start(RecorderRuntimeDispatcher& runtime,
                         naddle::recorder::RecorderCoordinator& coordinator,
                         FakeRecorderPorts& ports, const std::uint64_t revision = 1,
                         const std::uint64_t request_base = 100) {
  const auto apply = runtime.dispatch(naddle::service::make_apply_settings(request_base, revision));
  expect_code(apply, naddle::service::CommandCode::success, "test setup applies settings");
  const auto start = runtime.dispatch(naddle::service::make_start_buffering(request_base + 1));
  expect_code(start, naddle::service::CommandCode::success, "test setup starts buffering");
  expect(!ports.starts.empty(), "test setup emits pipeline start");
  expect_equal(coordinator.pipeline_started(active_summary(ports.starts.back())).error,
               naddle::recorder::CoordinatorError::None, "test setup confirms pipeline start");
}

void test_hello_and_response_only_messages() {
  FakeRecorderPorts ports;
  naddle::recorder::RecorderCoordinator coordinator(ports);
  FakeSettingsSource settings;
  RecorderRuntimeDispatcher runtime(coordinator, settings);

  const auto hello = runtime.dispatch(naddle::service::make_hello(1, 1, 1));
  const auto ack = naddle::service::parse_hello_ack(hello);
  expect(ack.has_value(), "compatible hello returns acknowledgement");
  expect_equal(ack->selected_version, naddle::service::protocol_version,
               "hello selects current version");
  expect_equal(ack->capabilities, naddle::runtime::runtime_capabilities,
               "hello advertises runtime capabilities");

  expect_code(runtime.dispatch(naddle::service::make_hello(2, 2, 3)),
              naddle::service::CommandCode::unsupported_version,
              "incompatible hello reports unsupported version");
  expect_code(runtime.dispatch(naddle::service::make_hello_ack(3, 1)),
              naddle::service::CommandCode::malformed_request,
              "response-only hello acknowledgement is rejected");
  expect_code(runtime.dispatch(naddle::service::make_command_result(4, {})),
              naddle::service::CommandCode::malformed_request,
              "response-only command result is rejected");
}

void test_invalid_states() {
  FakeRecorderPorts ports;
  naddle::recorder::RecorderCoordinator coordinator(ports);
  FakeSettingsSource settings;
  RecorderRuntimeDispatcher runtime(coordinator, settings);

  expect_code(runtime.dispatch(naddle::service::make_start_buffering(1)),
              naddle::service::CommandCode::invalid_state,
              "start without settings maps to invalid state");
  expect_code(runtime.dispatch(naddle::service::make_save_clip(2, 30'000)),
              naddle::service::CommandCode::invalid_state,
              "save while stopped maps to invalid state");
  expect_code(runtime.dispatch(naddle::service::make_stop_buffering(3)),
              naddle::service::CommandCode::success, "stop while stopped is idempotent");

  const naddle::input::ReplayHotkeyEvent hotkey{
      .action_id = 1,
      .replay_duration = std::chrono::seconds(30),
  };
  const auto hotkey_result = runtime.dispatch_hotkey(hotkey);
  expect(!hotkey_result.accepted, "hotkey save while stopped is rejected");
  expect_equal(hotkey_result.error, naddle::recorder::CoordinatorError::InvalidState,
               "hotkey preserves coordinator state error");
}

void test_settings_resolution_and_mapping() {
  FakeRecorderPorts ports;
  naddle::recorder::RecorderCoordinator coordinator(ports);
  FakeSettingsSource settings;
  settings.revisions.push_back({7,
                                {.settings = valid_settings("seven"),
                                 .change = naddle::recorder::SettingsChange::RestartRequired}});
  RecorderRuntimeDispatcher runtime(coordinator, settings);

  expect_code(runtime.dispatch(naddle::service::make_apply_settings(1, 99)),
              naddle::service::CommandCode::invalid_settings_revision,
              "missing settings revision rejected");

  auto invalid = valid_settings("invalid");
  invalid.video.width = 1919;
  settings.revisions.push_back(
      {8, {.settings = invalid, .change = naddle::recorder::SettingsChange::RestartRequired}});
  const auto invalid_response = runtime.dispatch(naddle::service::make_apply_settings(2, 8));
  expect_code(invalid_response, naddle::service::CommandCode::invalid_settings_revision,
              "invalid stored settings rejected");
  expect(command_result(invalid_response).detail.find("video.resolution") != std::string::npos,
         "settings validation field is returned safely");

  const auto accepted = runtime.dispatch(naddle::service::make_apply_settings(3, 7));
  expect_code(accepted, naddle::service::CommandCode::success, "valid revision accepted");
  expect_equal(command_result(accepted).applied_settings_revision, std::uint64_t{7},
               "accepted revision echoed in result");
  expect_code(runtime.dispatch(naddle::service::make_apply_settings(4, 7)),
              naddle::service::CommandCode::invalid_settings_revision,
              "same revision under a new request ID is stale");

  expect_code(runtime.dispatch(naddle::service::make_start_buffering(5)),
              naddle::service::CommandCode::success, "mapped configuration starts");
  expect_equal(ports.starts.size(), std::size_t{1}, "one start action emitted");
  const auto& configuration = ports.starts.front();
  expect_equal(configuration.revision, std::uint64_t{7}, "configuration revision mapped");
  expect_equal(configuration.target.id, std::string("secret-target-seven"),
               "internal target ID reaches coordinator port");
  expect_equal(configuration.target.kind, std::string("window"), "capture mode mapped");
  expect_equal(configuration.audio.tracks.size(), std::size_t{4}, "enabled audio tracks mapped");
  expect_equal(configuration.audio.microphone, std::string("secret-microphone-seven"),
               "internal microphone selector reaches coordinator port");
  expect_equal(configuration.encoder.codec, std::string("h264"), "codec mapped");
  expect(configuration.encoder.hardware, "NVIDIA preference maps to hardware");

  FakeRecorderPorts throw_ports;
  naddle::recorder::RecorderCoordinator throw_coordinator(throw_ports);
  FakeSettingsSource throwing;
  throwing.throw_on_load = true;
  RecorderRuntimeDispatcher throw_runtime(throw_coordinator, throwing);
  expect_code(throw_runtime.dispatch(naddle::service::make_apply_settings(6, 1)),
              naddle::service::CommandCode::internal_error,
              "settings source exception is contained");
}

void test_exact_request_replay_and_conflict() {
  FakeRecorderPorts ports;
  naddle::recorder::RecorderCoordinator coordinator(ports);
  FakeSettingsSource settings;
  settings.revisions.push_back({1, {.settings = valid_settings("one")}});
  settings.revisions.push_back({2, {.settings = valid_settings("two")}});
  RecorderRuntimeDispatcher runtime(coordinator, settings, {.response_cache_capacity = 4});

  const auto apply_request = naddle::service::make_apply_settings(10, 1);
  const auto first = runtime.dispatch(apply_request);
  const auto repeated = runtime.dispatch(apply_request);
  expect(same_message(first, repeated),
         "exact apply retry returns byte-equivalent response message");
  expect_equal(settings.load_calls, std::size_t{1}, "exact apply retry does not reload settings");

  expect_code(runtime.dispatch(naddle::service::make_apply_settings(10, 2)),
              naddle::service::CommandCode::duplicate_request_id,
              "changed command reusing request ID rejected");
  expect_equal(settings.load_calls, std::size_t{1}, "conflicting request never reaches settings");

  const auto start_request = naddle::service::make_start_buffering(11);
  const auto start = runtime.dispatch(start_request);
  expect_code(start, naddle::service::CommandCode::success, "initial start accepted");
  expect_code(runtime.dispatch(start_request), naddle::service::CommandCode::success,
              "exact start retry replays success");
  expect_equal(ports.starts.size(), std::size_t{1}, "exact start retry emits one side effect");
  expect_code(runtime.dispatch(naddle::service::make_start_buffering(12)),
              naddle::service::CommandCode::invalid_state,
              "new start request observes current state");
  expect_equal(runtime.cached_response_count(), std::size_t{3}, "bounded cache tracks responses");
}

void test_save_replay_and_millisecond_rounding() {
  FakeRecorderPorts ports;
  naddle::recorder::RecorderCoordinator coordinator(
      ports, {.maximum_concurrent_finalizations = 3, .maximum_retry_attempts = 2});
  FakeSettingsSource settings;
  settings.revisions.push_back({1, {.settings = valid_settings("one")}});
  RecorderRuntimeDispatcher runtime(coordinator, settings);
  configure_and_start(runtime, coordinator, ports);

  const auto one_ms = naddle::service::make_save_clip(200, 1);
  const auto first = runtime.dispatch(one_ms);
  expect_code(first, naddle::service::CommandCode::success, "one millisecond save accepted");
  expect_equal(ports.finalizations.back().duration_seconds, std::uint32_t{1},
               "subsecond protocol duration rounds up to one second");
  const auto job_count = ports.finalizations.size();
  const auto repeated = runtime.dispatch(one_ms);
  expect(same_message(first, repeated), "exact save retry returns cached result");
  expect_equal(ports.finalizations.size(), job_count, "exact save retry creates no second job");

  expect_code(runtime.dispatch(naddle::service::make_save_clip(200, 2'000)),
              naddle::service::CommandCode::duplicate_request_id,
              "changed duration reusing request ID rejected");
  expect_equal(ports.finalizations.size(), job_count, "conflicting save creates no job");

  expect_code(runtime.dispatch(naddle::service::make_save_clip(201, 1'001)),
              naddle::service::CommandCode::success, "fractional second save accepted");
  expect_equal(ports.finalizations.back().duration_seconds, std::uint32_t{2},
               "milliseconds round up without shortening requested history");
}

void test_hotkeys_and_queue_pressure() {
  FakeRecorderPorts ports;
  naddle::recorder::RecorderCoordinator coordinator(
      ports, {.maximum_concurrent_finalizations = 1, .maximum_retry_attempts = 2});
  FakeSettingsSource settings;
  settings.revisions.push_back({1, {.settings = valid_settings("one")}});
  RecorderRuntimeDispatcher runtime(
      coordinator, settings,
      {.response_cache_capacity = 8, .maximum_hotkey_duration_seconds = 120});
  configure_and_start(runtime, coordinator, ports);

  const naddle::input::ReplayHotkeyEvent valid{
      .action_id = 42,
      .replay_duration = std::chrono::seconds(30),
      .monotonic_timestamp_nanoseconds = 123,
  };
  const auto accepted = runtime.dispatch_hotkey(valid);
  expect(accepted.accepted, "valid hotkey maps to save request");
  expect(!accepted.marker_added, "save action does not report a marker");
  expect_equal(accepted.action_id, std::uint32_t{42}, "hotkey action ID retained");
  expect(accepted.job_id != 0 && accepted.request_id != 0, "hotkey returns coordinator IDs");
  expect_equal(ports.finalizations.back().duration_seconds, std::uint32_t{30},
               "hotkey duration mapped exactly");

  auto overflow = valid;
  overflow.action_id = 43;
  const auto full = runtime.dispatch_hotkey(overflow);
  expect(!full.accepted, "hotkey respects finalization bound");
  expect_equal(full.error, naddle::recorder::CoordinatorError::QueueFull,
               "hotkey exposes queue pressure");

  auto invalid = valid;
  invalid.action_id = 0;
  expect_equal(runtime.dispatch_hotkey(invalid).error,
               naddle::recorder::CoordinatorError::InvalidArgument,
               "zero hotkey action ID rejected");
  invalid.action_id = 44;
  invalid.replay_duration = std::chrono::seconds(121);
  expect_equal(runtime.dispatch_hotkey(invalid).error,
               naddle::recorder::CoordinatorError::InvalidArgument,
               "hotkey duration above runtime bound rejected");
}

void test_marker_hotkeys() {
  FakeRecorderPorts ports;
  naddle::recorder::RecorderCoordinator coordinator(ports);
  FakeSettingsSource settings;
  std::vector<naddle::input::ReplayHotkeyEvent> markers;
  bool persist = true;
  bool throw_on_marker = false;
  RecorderRuntimeDispatcher runtime(coordinator, settings, {}, [&](const auto& event) {
    if (throw_on_marker) {
      throw std::runtime_error("private marker failure");
    }
    markers.push_back(event);
    return persist;
  });
  const naddle::input::ReplayHotkeyEvent marker{
      .action_id = 7,
      .action = naddle::input::HotkeyAction::add_marker,
      .monotonic_timestamp_nanoseconds = 123,
  };
  const auto added = runtime.dispatch_hotkey(marker);
  expect(added.accepted && added.marker_added && added.job_id == 0 && added.request_id == 0,
         "marker dispatch persists without queueing finalization");
  expect(markers.size() == 1 && markers[0].action_id == marker.action_id &&
             markers[0].monotonic_timestamp_nanoseconds == marker.monotonic_timestamp_nanoseconds,
         "marker callback receives the original event");

  auto invalid = marker;
  invalid.replay_duration = std::chrono::seconds(1);
  expect(runtime.dispatch_hotkey(invalid).error == naddle::recorder::CoordinatorError::InvalidArgument,
         "marker with positive duration rejected before callback");
  invalid.replay_duration = std::chrono::seconds(-1);
  expect(!runtime.dispatch_hotkey(invalid).accepted, "marker with negative duration rejected");
  invalid = marker;
  invalid.action_id = 0;
  expect(!runtime.dispatch_hotkey(invalid).accepted, "marker requires nonzero action ID");
  invalid = marker;
  invalid.action = static_cast<naddle::input::HotkeyAction>(99);
  expect(!runtime.dispatch_hotkey(invalid).accepted, "unknown hotkey action rejected");
  expect_equal(markers.size(), std::size_t{1}, "invalid events never reach persistence");

  persist = false;
  const auto rejected = runtime.dispatch_hotkey(marker);
  expect(!rejected.accepted && !rejected.marker_added && rejected.job_id == 0 &&
             rejected.error == naddle::recorder::CoordinatorError::InvalidState,
         "failed persistence does not report a marker added");
  throw_on_marker = true;
  const auto failed = runtime.dispatch_hotkey(marker);
  expect(!failed.accepted && !failed.marker_added && failed.job_id == 0 &&
             failed.detail.find("private") == std::string::npos,
         "marker callback exception is contained without private detail");
  RecorderRuntimeDispatcher unwired(coordinator, settings);
  const auto missing = unwired.dispatch_hotkey(marker);
  expect(!missing.accepted && !missing.marker_added && missing.job_id == 0 &&
             missing.error == naddle::recorder::CoordinatorError::InvalidState,
         "unwired marker callback rejects without side effects");
  expect(ports.starts.empty() && ports.applies.empty() && ports.finalizations.empty() &&
             ports.stops == 0 && settings.load_calls == 0 &&
             coordinator.status().state == naddle::recorder::RecorderState::Stopped,
         "marker paths never acquire or change recorder resources");
}

void test_status_mapping_and_sanitization() {
  FakeRecorderPorts ports;
  naddle::recorder::RecorderCoordinator coordinator(ports);
  FakeSettingsSource settings;
  settings.revisions.push_back({1, {.settings = valid_settings("private")}});
  RecorderRuntimeDispatcher runtime(coordinator, settings);

  auto response = runtime.dispatch(naddle::service::make_status_request(1));
  auto status = naddle::service::parse_status_response(response);
  expect_equal(status->state, naddle::service::RecorderState::stopped, "stopped status mapping");

  expect_code(runtime.dispatch(naddle::service::make_apply_settings(2, 1)),
              naddle::service::CommandCode::success, "status test applies settings");
  expect_code(runtime.dispatch(naddle::service::make_start_buffering(3)),
              naddle::service::CommandCode::success, "status test starts");
  response = runtime.dispatch(naddle::service::make_status_request(4));
  status = naddle::service::parse_status_response(response);
  expect_equal(status->state, naddle::service::RecorderState::starting,
               "Starting maps to protocol starting");
  expect_equal(status->settings_revision, std::uint64_t{1}, "desired revision in protocol status");

  expect_equal(coordinator.pipeline_started(active_summary(ports.starts.back())).error,
               naddle::recorder::CoordinatorError::None, "status pipeline starts");
  auto sanitized = runtime.sanitized_status();
  expect_equal(sanitized.state, naddle::recorder::RecorderState::Buffering,
               "sanitized status preserves runtime state");
  expect(sanitized.has_active_target, "sanitized status reports target presence");
  expect_equal(sanitized.target_kind, std::string("window"),
               "sanitized status exposes only target kind");
  expect_equal(sanitized.audio_track_count, std::size_t{4}, "sanitized status exposes track count");
  expect_equal(sanitized.codec, std::string("h264"), "sanitized status exposes codec");
  expect_equal(sanitized.width, std::uint32_t{1920}, "sanitized width");

  const auto save = runtime.dispatch(naddle::service::make_save_clip(5, 30'000));
  expect_code(save, naddle::service::CommandCode::success, "status save accepted");
  response = runtime.dispatch(naddle::service::make_status_request(6));
  status = naddle::service::parse_status_response(response);
  expect_equal(status->state, naddle::service::RecorderState::saving,
               "Saving maps to protocol saving");
  expect_equal(coordinator.finalization_completed(ports.finalizations.back().id, true).error,
               naddle::recorder::CoordinatorError::None, "status save completes");
  response = runtime.dispatch(naddle::service::make_status_request(7));
  status = naddle::service::parse_status_response(response);
  expect_equal(status->saved_clip_count, std::uint64_t{1}, "completed clip count mapped");

  expect_equal(coordinator
                   .report_fault(naddle::recorder::RecorderSubsystem::Audio, true, "Mic\nchanged",
                                 "secret-microphone-private")
                   .error,
               naddle::recorder::CoordinatorError::None, "status fault reported");
  response = runtime.dispatch(naddle::service::make_status_request(8));
  status = naddle::service::parse_status_response(response);
  expect_equal(status->state, naddle::service::RecorderState::faulted,
               "Faulted maps to protocol faulted");
  sanitized = runtime.sanitized_status();
  expect_equal(sanitized.fault_subsystem,
               std::optional<naddle::recorder::RecorderSubsystem>(
                   naddle::recorder::RecorderSubsystem::Audio),
               "sanitized status exposes fault subsystem");
  expect(sanitized.fault_summary.find('\n') == std::string::npos,
         "sanitized fault summary removes control characters");
  expect(sanitized.fault_summary.find("secret") == std::string::npos,
         "technical fault detail is not exposed");

  expect_code(runtime.dispatch(naddle::service::make_stop_buffering(9)),
              naddle::service::CommandCode::success, "faulted stop accepted");
  response = runtime.dispatch(naddle::service::make_status_request(10));
  status = naddle::service::parse_status_response(response);
  expect_equal(status->state, naddle::service::RecorderState::starting,
               "Stopping maps to transitional protocol state");
}

void test_cache_bound_and_options() {
  FakeRecorderPorts ports;
  naddle::recorder::RecorderCoordinator coordinator(ports);
  FakeSettingsSource settings;
  RecorderRuntimeDispatcher runtime(coordinator, settings, {.response_cache_capacity = 2});
  static_cast<void>(runtime.dispatch(naddle::service::make_status_request(1)));
  static_cast<void>(runtime.dispatch(naddle::service::make_status_request(2)));
  static_cast<void>(runtime.dispatch(naddle::service::make_status_request(3)));
  expect_equal(runtime.cached_response_count(), std::size_t{2}, "response cache stays bounded");

  bool threw = false;
  try {
    const RecorderRuntimeDispatcher invalid(coordinator, settings, {.response_cache_capacity = 0});
    static_cast<void>(invalid);
  } catch (const std::invalid_argument&) {
    threw = true;
  }
  expect(threw, "zero response cache capacity rejected");
}

}  // namespace

int main() {
  test_hello_and_response_only_messages();
  test_invalid_states();
  test_settings_resolution_and_mapping();
  test_exact_request_replay_and_conflict();
  test_save_replay_and_millisecond_rounding();
  test_hotkeys_and_queue_pressure();
  test_marker_hotkeys();
  test_status_mapping_and_sanitization();
  test_cache_bound_and_options();

  if (failures == 0) {
    std::cout << "All Naddle runtime-dispatcher tests passed.\n";
    return EXIT_SUCCESS;
  }

  std::cerr << failures << " runtime-dispatcher test(s) failed.\n";
  return EXIT_FAILURE;
}
