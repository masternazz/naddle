#include <Windows.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <naddle/service/ipc.hpp>
#include <naddle/service/protocol.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

namespace {

std::atomic_bool stop_requested{};

BOOL WINAPI handle_console_signal(const DWORD signal) {
  if (signal == CTRL_C_EVENT || signal == CTRL_BREAK_EVENT || signal == CTRL_CLOSE_EVENT) {
    stop_requested.store(true, std::memory_order_relaxed);
    return TRUE;
  }
  return FALSE;
}

struct RecorderModel {
  naddle::service::RecorderState state{naddle::service::RecorderState::stopped};
  std::uint64_t settings_revision{};
  std::uint64_t saved_clips{};
};

[[nodiscard]] naddle::service::Message handle_request(RecorderModel& model,
                                                      const naddle::service::Message& request) {
  using namespace naddle::service;
  const auto result = [&request, &model](const CommandCode code, std::string detail = {}) {
    return make_command_result(request.request_id,
                               CommandResult{
                                   .code = code,
                                   .applied_settings_revision = model.settings_revision,
                                   .detail = std::move(detail),
                               });
  };

  switch (request.kind) {
    case MessageKind::hello: {
      const auto hello = parse_hello(request);
      if (hello && hello->minimum_version <= protocol_version &&
          hello->maximum_version >= protocol_version) {
        return make_hello_ack(request.request_id, protocol_version);
      }
      return result(CommandCode::unsupported_version, "No mutually supported protocol version.");
    }
    case MessageKind::status_request:
      return make_status_response(request.request_id,
                                  RecorderStatus{
                                      .state = model.state,
                                      .settings_revision = model.settings_revision,
                                      .saved_clip_count = model.saved_clips,
                                  });
    case MessageKind::start_buffering:
      if (model.state != RecorderState::stopped) {
        return result(CommandCode::invalid_state, "Recorder is not stopped.");
      }
      model.state = RecorderState::buffering;
      return result(CommandCode::success);
    case MessageKind::stop_buffering:
      model.state = RecorderState::stopped;
      return result(CommandCode::success);
    case MessageKind::apply_settings: {
      const auto revision = parse_settings_revision(request);
      if (!revision || *revision <= model.settings_revision) {
        return result(CommandCode::invalid_settings_revision,
                      "Settings revisions must increase monotonically.");
      }
      model.settings_revision = *revision;
      return result(CommandCode::success);
    }
    case MessageKind::save_clip:
      if (model.state != RecorderState::buffering || !parse_clip_duration_ms(request)) {
        return result(CommandCode::invalid_state, "Recorder is not buffering.");
      }
      ++model.saved_clips;
      return result(CommandCode::success);
    default:
      return result(CommandCode::malformed_request, "Unexpected request kind.");
  }
}

[[nodiscard]] bool send_and_print(naddle::service::RecorderPipeClient& client,
                                  const naddle::service::Message& request) {
  const auto result = client.request(request);
  if (!result.response) {
    std::cerr << "Request " << request.request_id
              << " failed: " << naddle::service::to_string(result.error) << ": " << result.detail
              << '\n';
    return false;
  }

  std::cout << "Request " << request.request_id << " (" << naddle::service::to_string(request.kind)
            << ") -> " << naddle::service::to_string(result.response->kind);
  if (const auto command = naddle::service::parse_command_result(*result.response)) {
    std::cout << ", " << naddle::service::to_string(command->code);
  }
  if (const auto status = naddle::service::parse_status_response(*result.response)) {
    std::cout << ", state=" << naddle::service::to_string(status->state)
              << ", revision=" << status->settings_revision
              << ", clips=" << status->saved_clip_count;
  }
  std::cout << '\n';
  return true;
}

[[nodiscard]] bool verify_request_id_collision(naddle::service::RecorderPipeClient& client) {
  using namespace naddle::service;
  const auto collision = client.request(make_stop_buffering(5));
  const auto result = collision.response ? parse_command_result(*collision.response)
                                         : std::optional<CommandResult>{};
  if (!result || result->code != CommandCode::duplicate_request_id) {
    std::cerr << "A changed request reusing ID 5 was not rejected.\n";
    return false;
  }
  std::cout << "Request 5 collision -> " << to_string(result->code) << '\n';
  return true;
}

[[nodiscard]] bool run_client_sequence(const std::wstring& pipe_name) {
  using namespace naddle::service;
  RecorderPipeClient client(pipe_name);
  bool passed = true;
  passed = send_and_print(client, make_hello(1, 1, 1)) && passed;
  passed = send_and_print(client, make_status_request(2)) && passed;
  passed = send_and_print(client, make_apply_settings(3, 42)) && passed;
  passed = send_and_print(client, make_start_buffering(4)) && passed;
  const Message save = make_save_clip(5, 30'000);
  passed = send_and_print(client, save) && passed;
  // A retry with an identical request ID is replayed and does not execute Save Clip twice.
  passed = send_and_print(client, save) && passed;
  passed = verify_request_id_collision(client) && passed;
  passed = send_and_print(client, make_status_request(6)) && passed;
  passed = send_and_print(client, make_stop_buffering(7)) && passed;
  return passed;
}

int run_server(const std::wstring& pipe_name) {
  RecorderModel model;
  naddle::service::RecorderPipeServer server(
      naddle::service::PipeServerOptions{.pipe_name = pipe_name});
  if (!server.start([&model](const auto& request) { return handle_request(model, request); })) {
    std::cerr << "Server did not start: " << server.last_error() << '\n';
    return EXIT_FAILURE;
  }
  std::cout << "Current-user recorder pipe is ready. Press Ctrl+C to stop.\n";
  while (!stop_requested.load(std::memory_order_relaxed) && server.running()) {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  server.stop();
  return EXIT_SUCCESS;
}

int run_self_test() {
  const std::wstring pipe_name = std::wstring(naddle::service::default_recorder_pipe_name) + L"." +
                                 std::to_wstring(GetCurrentProcessId());
  RecorderModel model;
  naddle::service::RecorderPipeServer server(
      naddle::service::PipeServerOptions{.pipe_name = pipe_name});
  if (!server.start([&model](const auto& request) { return handle_request(model, request); })) {
    std::cerr << "Loopback server did not start: " << server.last_error() << '\n';
    return EXIT_FAILURE;
  }

  naddle::service::RecorderPipeServer duplicate(
      naddle::service::PipeServerOptions{.pipe_name = pipe_name});
  if (duplicate.start([&model](const auto& request) { return handle_request(model, request); })) {
    std::cerr << "Duplicate server unexpectedly acquired the same pipe name.\n";
    duplicate.stop();
    server.stop();
    return EXIT_FAILURE;
  }

  const bool passed = run_client_sequence(pipe_name);
  server.stop();
  if (passed && model.saved_clips == 1 && model.state == naddle::service::RecorderState::stopped) {
    std::cout << "IPC loopback passed; duplicate Save Clip was executed once.\n";
    return EXIT_SUCCESS;
  }
  std::cerr << "IPC loopback state validation failed. Server: " << server.last_error() << '\n';
  return EXIT_FAILURE;
}

}  // namespace

int main(const int argc, char** argv) {
  SetConsoleCtrlHandler(handle_console_signal, TRUE);
  if (argc == 1 || std::string_view(argv[1]) == "--self-test") {
    return run_self_test();
  }
  if (std::string_view(argv[1]) == "--server") {
    return run_server(naddle::service::default_recorder_pipe_name);
  }
  if (std::string_view(argv[1]) == "--client") {
    return run_client_sequence(naddle::service::default_recorder_pipe_name) ? EXIT_SUCCESS
                                                                            : EXIT_FAILURE;
  }
  std::cerr << "Usage: naddle-ipc-doctor [--self-test|--server|--client]\n";
  return EXIT_FAILURE;
}
