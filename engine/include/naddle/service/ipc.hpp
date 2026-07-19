#pragma once

#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <naddle/service/protocol.hpp>
#include <optional>
#include <string>

namespace naddle::service {

inline constexpr wchar_t default_recorder_pipe_name[] = LR"(\\.\pipe\Naddle.Recorder.v1)";

enum class IpcError {
  none,
  already_running,
  server_not_found,
  access_denied,
  timed_out,
  cancelled,
  transport_error,
  protocol_error,
};

struct IpcResult {
  std::optional<Message> response;
  IpcError error{IpcError::none};
  std::string detail;
};

struct PipeServerOptions {
  std::wstring pipe_name{default_recorder_pipe_name};
  std::size_t duplicate_cache_capacity{128};
};

class RecorderPipeServer final {
 public:
  using Handler = std::function<Message(const Message&)>;

  explicit RecorderPipeServer(PipeServerOptions options = {});
  ~RecorderPipeServer();

  RecorderPipeServer(const RecorderPipeServer&) = delete;
  RecorderPipeServer& operator=(const RecorderPipeServer&) = delete;
  RecorderPipeServer(RecorderPipeServer&&) = delete;
  RecorderPipeServer& operator=(RecorderPipeServer&&) = delete;

  // Creates a local-only, current-user-only pipe. It does not install or run a Windows service and
  // never requests elevation. A second server for the same name fails instead of replacing it.
  [[nodiscard]] bool start(Handler handler);
  void stop();
  [[nodiscard]] bool running() const;
  [[nodiscard]] std::string last_error() const;

 private:
  class Impl;
  std::unique_ptr<Impl> impl_;
};

class RecorderPipeClient final {
 public:
  explicit RecorderPipeClient(std::wstring pipe_name = default_recorder_pipe_name);

  // Each request uses one bounded connection. Overlapped reads/writes are cancelled when the
  // total deadline expires, so a stalled recorder cannot indefinitely block the UI.
  [[nodiscard]] IpcResult request(const Message& message,
                                  std::chrono::milliseconds timeout = std::chrono::milliseconds{
                                      2'000}) const;

 private:
  std::wstring pipe_name_;
};

[[nodiscard]] std::string_view to_string(IpcError error);

}  // namespace naddle::service
