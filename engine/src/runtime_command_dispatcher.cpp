#include <algorithm>
#include <chrono>
#include <limits>
#include <naddle/runtime/command_dispatcher.hpp>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace naddle::runtime {
namespace {

[[nodiscard]] service::RecorderState protocol_state(const recorder::RecorderState state) noexcept {
  switch (state) {
    case recorder::RecorderState::Stopped:
      return service::RecorderState::stopped;
    case recorder::RecorderState::Starting:
    case recorder::RecorderState::Stopping:
      return service::RecorderState::starting;
    case recorder::RecorderState::Buffering:
      return service::RecorderState::buffering;
    case recorder::RecorderState::Saving:
      return service::RecorderState::saving;
    case recorder::RecorderState::Faulted:
      return service::RecorderState::faulted;
  }
  return service::RecorderState::faulted;
}

[[nodiscard]] service::CommandCode command_code(const recorder::CoordinatorError error) noexcept {
  switch (error) {
    case recorder::CoordinatorError::None:
      return service::CommandCode::success;
    case recorder::CoordinatorError::InvalidArgument:
      return service::CommandCode::malformed_request;
    case recorder::CoordinatorError::StaleSettingsRevision:
      return service::CommandCode::invalid_settings_revision;
    case recorder::CoordinatorError::InvalidState:
    case recorder::CoordinatorError::NoConfiguration:
    case recorder::CoordinatorError::AlreadyRunning:
    case recorder::CoordinatorError::QueueFull:
    case recorder::CoordinatorError::RetryUnavailable:
      return service::CommandCode::invalid_state;
    case recorder::CoordinatorError::JobNotFound:
    case recorder::CoordinatorError::MismatchedEvent:
    case recorder::CoordinatorError::IdExhausted:
      return service::CommandCode::internal_error;
  }
  return service::CommandCode::internal_error;
}

[[nodiscard]] std::string safe_text(const std::string_view input,
                                    const std::size_t maximum_size = 160) {
  std::string output;
  output.reserve(std::min(input.size(), maximum_size));
  for (const unsigned char character : input) {
    if (output.size() >= maximum_size) {
      break;
    }
    if (character >= 0x20 && character != 0x7F) {
      output.push_back(static_cast<char>(character));
    } else {
      output.push_back(' ');
    }
  }
  if (input.size() > maximum_size) {
    output += "...";
  }
  return output;
}

void add_track(std::vector<std::string>& tracks, const bool enabled, std::string name) {
  if (enabled) {
    tracks.push_back(std::move(name));
  }
}

[[nodiscard]] std::string validation_detail(const std::vector<ValidationIssue>& issues) {
  const auto found = std::ranges::find_if(
      issues, [](const auto& issue) { return issue.severity == IssueSeverity::error; });
  if (found == issues.end()) {
    return {};
  }
  return safe_text(found->field + ": " + found->message);
}

}  // namespace

RecorderRuntimeDispatcher::RecorderRuntimeDispatcher(recorder::RecorderCoordinator& coordinator,
                                                     RuntimeSettingsSource& settings_source,
                                                     const RuntimeOptions options,
                                                     MarkerCallback marker_callback)
    : coordinator_(coordinator), settings_source_(settings_source), options_(options),
      marker_callback_(std::move(marker_callback)) {
  if (options_.response_cache_capacity == 0 || options_.response_cache_capacity > 4'096 ||
      options_.maximum_hotkey_duration_seconds == 0 ||
      options_.maximum_hotkey_duration_seconds > 3'600) {
    throw std::invalid_argument("Recorder runtime bounds are invalid");
  }
}

service::Message RecorderRuntimeDispatcher::dispatch(const service::Message& request) {
  if (request.request_id != 0) {
    const auto cached = std::ranges::find_if(response_cache_, [&request](const auto& entry) {
      return entry.request.request_id == request.request_id;
    });
    if (cached != response_cache_.end()) {
      if (same_request(cached->request, request)) {
        return cached->response;
      }
      return command_response(request.request_id, service::CommandCode::duplicate_request_id,
                              "Request ID was already used for a different runtime command.");
    }
  }

  service::Message response = execute(request);
  if (request.request_id != 0 && service::validate_message(response)) {
    cache(request, response);
  }
  return response;
}

service::Message RecorderRuntimeDispatcher::execute(const service::Message& request) {
  std::string request_error;
  if (!service::validate_message(request, &request_error)) {
    const auto response_id = request.request_id == 0 ? std::uint64_t{1} : request.request_id;
    return command_response(response_id, service::CommandCode::malformed_request,
                            safe_text(request_error));
  }

  switch (request.kind) {
    case service::MessageKind::hello: {
      const auto hello = service::parse_hello(request);
      if (!hello.has_value()) {
        return command_response(request.request_id, service::CommandCode::malformed_request,
                                "Hello payload is invalid.");
      }
      if (hello->minimum_version > service::protocol_version ||
          hello->maximum_version < service::protocol_version) {
        return command_response(request.request_id, service::CommandCode::unsupported_version,
                                "No mutually supported recorder protocol version exists.");
      }
      return service::make_hello_ack(request.request_id, service::protocol_version,
                                     runtime_capabilities);
    }

    case service::MessageKind::status_request:
      return service::make_status_response(request.request_id, protocol_status());

    case service::MessageKind::start_buffering:
      return coordinator_response(request.request_id, coordinator_.start());

    case service::MessageKind::stop_buffering:
      return coordinator_response(request.request_id, coordinator_.stop());

    case service::MessageKind::apply_settings: {
      const auto revision = service::parse_settings_revision(request);
      if (!revision.has_value()) {
        return command_response(request.request_id, service::CommandCode::invalid_settings_revision,
                                "Settings revision is missing or invalid.");
      }

      std::optional<ResolvedSettings> resolved;
      try {
        resolved = settings_source_.load(*revision);
      } catch (...) {
        return command_response(request.request_id, service::CommandCode::internal_error,
                                "The settings source failed while loading this revision.");
      }
      if (!resolved.has_value()) {
        return command_response(request.request_id, service::CommandCode::invalid_settings_revision,
                                "The requested settings revision does not exist.");
      }

      const auto issues = validate_settings(resolved->settings);
      if (has_validation_errors(issues)) {
        return command_response(request.request_id, service::CommandCode::invalid_settings_revision,
                                validation_detail(issues));
      }

      auto configuration = make_configuration(*revision, resolved->settings);
      return coordinator_response(
          request.request_id, coordinator_.configure(std::move(configuration), resolved->change),
          *revision);
    }

    case service::MessageKind::save_clip: {
      const auto duration_ms = service::parse_clip_duration_ms(request);
      if (!duration_ms.has_value()) {
        return command_response(request.request_id, service::CommandCode::invalid_duration,
                                "Clip duration is missing or invalid.");
      }
      const std::uint32_t duration_seconds = (*duration_ms + 999U) / 1'000U;
      const auto saved = coordinator_.request_save(duration_seconds);
      if (saved.error != recorder::CoordinatorError::None) {
        auto code = command_code(saved.error);
        if (saved.error == recorder::CoordinatorError::InvalidArgument) {
          code = service::CommandCode::invalid_duration;
        }
        return command_response(request.request_id, code, safe_text(saved.detail));
      }

      std::ostringstream detail;
      detail << "Clip accepted as request " << saved.request_id << ", job " << saved.job_id << '.';
      return command_response(request.request_id, service::CommandCode::success, detail.str());
    }

    case service::MessageKind::hello_ack:
    case service::MessageKind::status_response:
    case service::MessageKind::command_result:
      return command_response(request.request_id, service::CommandCode::malformed_request,
                              "Response-only message kind cannot be sent as a runtime command.");
  }
  return command_response(request.request_id, service::CommandCode::malformed_request,
                          "Unknown runtime command.");
}

HotkeyDispatchResult RecorderRuntimeDispatcher::dispatch_hotkey(
    const input::ReplayHotkeyEvent& event) {
  HotkeyDispatchResult result{.action_id = event.action_id};
  const auto duration = event.replay_duration.count();
  if (event.action_id == 0 ||
      (event.action != input::HotkeyAction::save_replay &&
       event.action != input::HotkeyAction::add_marker)) {
    result.error = recorder::CoordinatorError::InvalidArgument;
    result.detail = "Hotkey action ID or action is invalid.";
    return result;
  }

  if (event.action == input::HotkeyAction::add_marker) {
    if (duration != 0) {
      result.error = recorder::CoordinatorError::InvalidArgument;
      result.detail = "Marker hotkeys must have zero replay duration.";
      return result;
    }
    try {
      if (marker_callback_ && marker_callback_(event)) {
        result.accepted = true;
        result.marker_added = true;
        return result;
      }
    } catch (...) {
      result.error = recorder::CoordinatorError::InvalidState;
      result.detail = "Marker persistence failed.";
      return result;
    }
    result.error = recorder::CoordinatorError::InvalidState;
    result.detail = "Marker persistence is unavailable or rejected this marker.";
    return result;
  }

  if (duration <= 0 ||
      duration > static_cast<std::int64_t>(options_.maximum_hotkey_duration_seconds) ||
      duration > static_cast<std::int64_t>(std::numeric_limits<std::uint32_t>::max())) {
    result.error = recorder::CoordinatorError::InvalidArgument;
    result.detail = "Hotkey action ID or replay duration is invalid.";
    return result;
  }

  const auto saved = coordinator_.request_save(static_cast<std::uint32_t>(duration));
  result.error = saved.error;
  result.detail = safe_text(saved.detail);
  result.request_id = saved.request_id;
  result.job_id = saved.job_id;
  result.accepted = saved.error == recorder::CoordinatorError::None;
  return result;
}

service::RecorderStatus RecorderRuntimeDispatcher::protocol_status() const {
  const auto current = coordinator_.status();
  return {
      .state = protocol_state(current.state),
      .settings_revision = current.desired_settings_revision,
      .saved_clip_count = current.counters.saves_completed,
  };
}

SanitizedRuntimeStatus RecorderRuntimeDispatcher::sanitized_status() const {
  const auto current = coordinator_.status();
  SanitizedRuntimeStatus result{
      .generation = current.generation,
      .state = current.state,
      .desired_settings_revision = current.desired_settings_revision,
      .active_settings_revision = current.active_settings_revision,
      .active_finalization_jobs = current.finalization_jobs.size(),
      .saved_clip_count = current.counters.saves_completed,
      .failed_clip_count = current.counters.saves_failed,
  };

  switch (current.state) {
    case recorder::RecorderState::Buffering:
    case recorder::RecorderState::Saving:
      result.health = RecorderHealth::buffering;
      break;
    case recorder::RecorderState::Faulted:
      result.health = RecorderHealth::faulted;
      break;
    case recorder::RecorderState::Stopped:
    case recorder::RecorderState::Starting:
    case recorder::RecorderState::Stopping:
      break;
  }

  if (current.active_pipeline.has_value()) {
    result.has_active_target = true;
    result.target_kind = safe_text(current.active_pipeline->target.kind, 32);
    result.audio_track_count = current.active_pipeline->audio.tracks.size();
    result.codec = safe_text(current.active_pipeline->encoder.codec, 32);
    result.width = current.active_pipeline->encoder.width;
    result.height = current.active_pipeline->encoder.height;
    result.frames_per_second = current.active_pipeline->encoder.frames_per_second;
    result.hardware_encoder = current.active_pipeline->encoder.hardware;
  }
  if (current.fault.has_value()) {
    result.fault_subsystem = current.fault->subsystem;
    result.fault_retryable = current.fault->retryable;
    result.fault_retries_used = current.fault->retries_used;
    result.fault_summary = safe_text(current.fault->summary);
  }
  return result;
}

std::size_t RecorderRuntimeDispatcher::cached_response_count() const noexcept {
  return response_cache_.size();
}

service::Message RecorderRuntimeDispatcher::command_response(const std::uint64_t request_id,
                                                             const service::CommandCode code,
                                                             std::string detail) const {
  const auto current = coordinator_.status();
  return service::make_command_result(
      request_id, {
                      .code = code,
                      .applied_settings_revision = current.desired_settings_revision,
                      .detail = safe_text(detail, service::maximum_result_detail_size),
                  });
}

service::Message RecorderRuntimeDispatcher::coordinator_response(
    const std::uint64_t request_id, const recorder::CommandResult& result,
    const std::optional<std::uint64_t> accepted_revision) const {
  service::CommandResult response{
      .code = command_code(result.error),
      .applied_settings_revision =
          accepted_revision.value_or(coordinator_.status().desired_settings_revision),
      .detail = safe_text(result.detail, service::maximum_result_detail_size),
  };
  if (result.error != recorder::CoordinatorError::None && accepted_revision.has_value()) {
    response.applied_settings_revision = coordinator_.status().desired_settings_revision;
  }
  return service::make_command_result(request_id, response);
}

recorder::RecorderConfiguration RecorderRuntimeDispatcher::make_configuration(
    const std::uint64_t revision, const AppSettings& settings) const {
  std::vector<std::string> tracks;
  add_track(tracks, settings.audio.compatibility_mix, "compatibility");
  add_track(tracks, settings.audio.game_track, "game");
  add_track(tracks, settings.audio.microphone_track, "microphone");
  add_track(tracks, settings.audio.voice_chat_track, "voice_chat");
  add_track(tracks, settings.audio.music_track, "music");
  add_track(tracks, settings.audio.remaining_system_track, "remaining_system");

  const std::string encoder = std::string(to_string(settings.video.encoder));
  return {
      .revision = revision,
      .target =
          {
              .id = settings.capture_target_id,
              .name = std::string(to_string(settings.capture_mode)),
              .kind = std::string(to_string(settings.capture_mode)),
          },
      .audio =
          {
              .tracks = std::move(tracks),
              .microphone = settings.audio.microphone_device_id,
          },
      .encoder =
          {
              .name = encoder,
              .codec = std::string(to_string(settings.video.codec)),
              .adapter = encoder,
              .width = settings.video.width,
              .height = settings.video.height,
              .frames_per_second = settings.video.frames_per_second,
              .hardware = settings.video.encoder != EncoderPreference::cpu,
          },
  };
}

bool RecorderRuntimeDispatcher::same_request(const service::Message& left,
                                             const service::Message& right) const noexcept {
  return left.version == right.version && left.kind == right.kind &&
         left.request_id == right.request_id && left.payload == right.payload;
}

void RecorderRuntimeDispatcher::cache(service::Message request, service::Message response) {
  if (response_cache_.size() == options_.response_cache_capacity) {
    response_cache_.pop_front();
  }
  response_cache_.push_back(
      CachedResponse{.request = std::move(request), .response = std::move(response)});
}

}  // namespace naddle::runtime
