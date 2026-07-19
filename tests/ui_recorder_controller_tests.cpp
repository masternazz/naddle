#include <Windows.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <naddle/service/ipc.hpp>
#include <naddle/service/protocol.hpp>
#include <naddle/ui/recorder_controller.hpp>
#include <string>
#include <string_view>

namespace {

int failures = 0;

void expect(const bool condition, const std::string_view name) {
  if (!condition) {
    std::cerr << "FAILED: " << name << '\n';
    ++failures;
  }
}

struct RecorderModel {
  std::atomic<naddle::service::RecorderState> state{naddle::service::RecorderState::stopped};
  std::atomic_uint64_t saved_clips{};
  std::atomic_uint32_t last_duration_ms{};
};

[[nodiscard]] naddle::service::Message handle_request(RecorderModel& model,
                                                      const naddle::service::Message& request) {
  using namespace naddle::service;
  const auto result = [&request](const CommandCode code, std::string detail = {}) {
    return make_command_result(request.request_id, {.code = code, .detail = std::move(detail)});
  };
  switch (request.kind) {
    case MessageKind::status_request:
      return make_status_response(
          request.request_id,
          {.state = model.state.load(std::memory_order_acquire),
           .settings_revision = 1,
           .saved_clip_count = model.saved_clips.load(std::memory_order_acquire)});
    case MessageKind::start_buffering:
      if (model.state.load(std::memory_order_acquire) != RecorderState::stopped) {
        return result(CommandCode::invalid_state, "Recorder is already active.");
      }
      model.state.store(RecorderState::buffering, std::memory_order_release);
      return result(CommandCode::success);
    case MessageKind::stop_buffering:
      model.state.store(RecorderState::stopped, std::memory_order_release);
      return result(CommandCode::success);
    case MessageKind::save_clip: {
      const auto duration = parse_clip_duration_ms(request);
      if (model.state.load(std::memory_order_acquire) != RecorderState::buffering ||
          !duration.has_value()) {
        return result(CommandCode::invalid_state, "Start buffering before saving a clip.");
      }
      model.last_duration_ms.store(*duration, std::memory_order_release);
      model.saved_clips.fetch_add(1, std::memory_order_acq_rel);
      return result(CommandCode::success);
    }
    default:
      return result(CommandCode::malformed_request, "Unexpected desktop test request.");
  }
}

template <typename Predicate>
[[nodiscard]] bool wait_for_snapshot(naddle::ui::RecorderController& controller,
                                     std::condition_variable& changed, std::mutex& changed_mutex,
                                     Predicate predicate) {
  std::unique_lock lock(changed_mutex);
  return changed.wait_for(lock, std::chrono::seconds(4),
                          [&controller, &predicate] { return predicate(controller.snapshot()); });
}

}  // namespace

int main() {
  using namespace std::chrono_literals;
  using naddle::service::RecorderState;
  using naddle::ui::DesktopCommand;
  using naddle::ui::RecorderConnection;

  const std::wstring pipe_name =
      std::wstring(LR"(\\.\pipe\Naddle.Desktop.Test.)") + std::to_wstring(GetCurrentProcessId());
  naddle::ui::RecorderController controller({
      .pipe_name = pipe_name,
      .poll_interval = 100ms,
      .request_timeout = 250ms,
      .command_queue_capacity = 8,
  });
  std::mutex changed_mutex;
  std::condition_variable changed;
  expect(controller.start([&changed] { changed.notify_all(); }), "controller starts");
  expect(wait_for_snapshot(controller, changed, changed_mutex,
                           [](const auto& snapshot) {
                             return snapshot.connection == RecorderConnection::unavailable;
                           }),
         "missing recorder becomes unavailable");

  RecorderModel model;
  naddle::service::RecorderPipeServer server({.pipe_name = pipe_name});
  expect(server.start([&model](const auto& request) { return handle_request(model, request); }),
         "loopback recorder starts");
  expect(wait_for_snapshot(controller, changed, changed_mutex,
                           [](const auto& snapshot) {
                             return snapshot.connection == RecorderConnection::connected &&
                                    snapshot.recorder_status.has_value() &&
                                    snapshot.recorder_status->state == RecorderState::stopped;
                           }),
         "controller reconnects automatically");

  expect(controller.submit(DesktopCommand::save_30_seconds), "invalid-state save command queued");
  expect(wait_for_snapshot(controller, changed, changed_mutex,
                           [](const auto& snapshot) {
                             return snapshot.last_action_error ==
                                    "Start buffering before saving a clip.";
                           }),
         "server rejection becomes actionable error");

  expect(controller.submit(DesktopCommand::start_buffering), "start command queued");
  expect(wait_for_snapshot(controller, changed, changed_mutex,
                           [](const auto& snapshot) {
                             return snapshot.recorder_status.has_value() &&
                                    snapshot.recorder_status->state == RecorderState::buffering &&
                                    snapshot.last_action_error.empty();
                           }),
         "start command updates status and clears old error");

  expect(controller.submit(DesktopCommand::save_60_seconds), "60-second save queued");
  expect(wait_for_snapshot(controller, changed, changed_mutex,
                           [](const auto& snapshot) {
                             return snapshot.recorder_status.has_value() &&
                                    snapshot.recorder_status->saved_clip_count == 1;
                           }),
         "save command reflected in recorder status");
  expect(model.last_duration_ms.load(std::memory_order_acquire) == std::uint32_t{60'000},
         "save command uses 60-second protocol duration");

  expect(controller.submit(DesktopCommand::stop_buffering), "stop command queued");
  expect(wait_for_snapshot(controller, changed, changed_mutex,
                           [](const auto& snapshot) {
                             return snapshot.recorder_status.has_value() &&
                                    snapshot.recorder_status->state == RecorderState::stopped;
                           }),
         "stop command updates status");

  server.stop();
  expect(wait_for_snapshot(controller, changed, changed_mutex,
                           [](const auto& snapshot) {
                             return snapshot.connection == RecorderConnection::unavailable;
                           }),
         "recorder shutdown returns controller to unavailable");
  controller.stop();
  controller.stop();

  if (failures == 0) {
    std::cout << "All Naddle recorder controller tests passed.\n";
    return EXIT_SUCCESS;
  }
  std::cerr << failures << " recorder controller test(s) failed.\n";
  return EXIT_FAILURE;
}
