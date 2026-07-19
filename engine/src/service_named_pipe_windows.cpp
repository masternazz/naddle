#include <AclAPI.h>
#include <Windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <deque>
#include <iomanip>
#include <limits>
#include <mutex>
#include <naddle/service/ipc.hpp>
#include <ranges>
#include <sstream>
#include <thread>
#include <utility>
#include <vector>

namespace naddle::service {
namespace {

class ScopedHandle final {
 public:
  explicit ScopedHandle(const HANDLE handle = INVALID_HANDLE_VALUE) : handle_(handle) {}
  ~ScopedHandle() {
    if (handle_ != INVALID_HANDLE_VALUE && handle_ != nullptr) {
      CloseHandle(handle_);
    }
  }

  ScopedHandle(const ScopedHandle&) = delete;
  ScopedHandle& operator=(const ScopedHandle&) = delete;

  [[nodiscard]] HANDLE get() const {
    return handle_;
  }

 private:
  HANDLE handle_;
};

class RevertImpersonation final {
 public:
  ~RevertImpersonation() {
    RevertToSelf();
  }
};

[[nodiscard]] std::string windows_error(const std::string_view operation, const DWORD error) {
  std::ostringstream output;
  output << operation << " failed (Win32 0x" << std::hex << std::uppercase << std::setw(8)
         << std::setfill('0') << error << ").";
  return output.str();
}

[[nodiscard]] std::optional<std::vector<std::byte>> token_user_sid(const HANDLE token) {
  DWORD required = 0;
  GetTokenInformation(token, TokenUser, nullptr, 0, &required);
  if (required == 0 || GetLastError() != ERROR_INSUFFICIENT_BUFFER) {
    return std::nullopt;
  }

  std::vector<std::byte> token_information(required);
  if (!GetTokenInformation(token, TokenUser, token_information.data(), required, &required)) {
    return std::nullopt;
  }
  const auto* token_user = reinterpret_cast<const TOKEN_USER*>(token_information.data());
  if (token_user->User.Sid == nullptr || !IsValidSid(token_user->User.Sid)) {
    return std::nullopt;
  }

  const DWORD sid_size = GetLengthSid(token_user->User.Sid);
  std::vector<std::byte> sid(sid_size);
  if (!CopySid(sid_size, sid.data(), token_user->User.Sid)) {
    return std::nullopt;
  }
  return sid;
}

[[nodiscard]] std::optional<std::vector<std::byte>> process_user_sid() {
  HANDLE raw_token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw_token)) {
    return std::nullopt;
  }
  const ScopedHandle token(raw_token);
  return token_user_sid(token.get());
}

class CurrentUserSecurity final {
 public:
  ~CurrentUserSecurity() {
    if (access_control_list_ != nullptr) {
      LocalFree(access_control_list_);
    }
  }

  CurrentUserSecurity(const CurrentUserSecurity&) = delete;
  CurrentUserSecurity& operator=(const CurrentUserSecurity&) = delete;

  explicit CurrentUserSecurity(const std::vector<std::byte>& user_sid) {
    EXPLICIT_ACCESSW access{};
    access.grfAccessPermissions = GENERIC_READ | GENERIC_WRITE;
    access.grfAccessMode = SET_ACCESS;
    access.grfInheritance = NO_INHERITANCE;
    access.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    access.Trustee.TrusteeType = TRUSTEE_IS_USER;
    access.Trustee.ptstrName = reinterpret_cast<LPWSTR>(const_cast<std::byte*>(user_sid.data()));

    const DWORD acl_result = SetEntriesInAclW(1, &access, nullptr, &access_control_list_);
    if (acl_result != ERROR_SUCCESS) {
      error_ = windows_error("Building the current-user pipe ACL", acl_result);
      return;
    }
    if (!InitializeSecurityDescriptor(&descriptor_, SECURITY_DESCRIPTOR_REVISION)) {
      error_ = windows_error("Initializing the pipe security descriptor", GetLastError());
      return;
    }
    if (!SetSecurityDescriptorDacl(&descriptor_, TRUE, access_control_list_, FALSE)) {
      error_ = windows_error("Applying the current-user pipe ACL", GetLastError());
      return;
    }
    if (!SetSecurityDescriptorControl(&descriptor_, SE_DACL_PROTECTED, SE_DACL_PROTECTED)) {
      error_ = windows_error("Protecting the current-user pipe ACL", GetLastError());
      return;
    }

    attributes_.nLength = sizeof(attributes_);
    attributes_.lpSecurityDescriptor = &descriptor_;
    attributes_.bInheritHandle = FALSE;
    valid_ = true;
  }

  [[nodiscard]] bool valid() const {
    return valid_;
  }
  [[nodiscard]] SECURITY_ATTRIBUTES* attributes() {
    return &attributes_;
  }
  [[nodiscard]] const std::string& error() const {
    return error_;
  }

 private:
  PACL access_control_list_{};
  SECURITY_DESCRIPTOR descriptor_{};
  SECURITY_ATTRIBUTES attributes_{};
  bool valid_{};
  std::string error_;
};

[[nodiscard]] bool connected_client_is_current_user(HANDLE pipe,
                                                    const std::vector<std::byte>& expected_sid,
                                                    DWORD& identity_error) {
  if (!ImpersonateNamedPipeClient(pipe)) {
    identity_error = GetLastError();
    return false;
  }
  [[maybe_unused]] const RevertImpersonation revert;

  HANDLE raw_token = nullptr;
  if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &raw_token)) {
    identity_error = GetLastError();
    return false;
  }
  const ScopedHandle token(raw_token);
  auto client_sid = token_user_sid(token.get());
  if (!client_sid) {
    identity_error = ERROR_INVALID_DATA;
    return false;
  }
  if (EqualSid(const_cast<std::byte*>(expected_sid.data()), client_sid->data()) == FALSE) {
    identity_error = ERROR_ACCESS_DENIED;
    return false;
  }
  identity_error = ERROR_SUCCESS;
  return true;
}

[[nodiscard]] IpcError map_connection_error(const DWORD error) {
  switch (error) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PIPE_BUSY:
      return IpcError::server_not_found;
    case ERROR_ACCESS_DENIED:
      return IpcError::access_denied;
    case ERROR_SEM_TIMEOUT:
    case ERROR_TIMEOUT:
      return IpcError::timed_out;
    case ERROR_OPERATION_ABORTED:
      return IpcError::cancelled;
    default:
      return IpcError::transport_error;
  }
}

[[nodiscard]] DWORD remaining_milliseconds(const std::chrono::steady_clock::time_point deadline) {
  const auto now = std::chrono::steady_clock::now();
  if (now >= deadline) {
    return 0;
  }
  const auto remaining =
      std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
  constexpr auto maximum = static_cast<long long>(std::numeric_limits<DWORD>::max() - 1);
  return static_cast<DWORD>(std::clamp(remaining, 1LL, maximum));
}

struct OverlappedResult {
  bool succeeded{};
  bool timed_out{};
  DWORD transferred{};
  DWORD error{};
};

[[nodiscard]] OverlappedResult finish_overlapped(
    const HANDLE handle, OVERLAPPED& overlapped, const BOOL completed_immediately,
    const DWORD immediate_error, const DWORD immediate_bytes,
    const std::chrono::steady_clock::time_point deadline) {
  if (completed_immediately) {
    return OverlappedResult{.succeeded = true, .transferred = immediate_bytes};
  }
  if (immediate_error != ERROR_IO_PENDING) {
    return OverlappedResult{.error = immediate_error};
  }

  const DWORD remaining = remaining_milliseconds(deadline);
  const DWORD wait_result =
      remaining == 0 ? WAIT_TIMEOUT : WaitForSingleObject(overlapped.hEvent, remaining);
  if (wait_result == WAIT_TIMEOUT) {
    CancelIoEx(handle, &overlapped);
    WaitForSingleObject(overlapped.hEvent, INFINITE);
    DWORD ignored = 0;
    GetOverlappedResult(handle, &overlapped, &ignored, FALSE);
    return OverlappedResult{.timed_out = true, .error = ERROR_TIMEOUT};
  }
  if (wait_result != WAIT_OBJECT_0) {
    return OverlappedResult{.error = GetLastError()};
  }

  DWORD transferred = 0;
  if (!GetOverlappedResult(handle, &overlapped, &transferred, FALSE)) {
    return OverlappedResult{.error = GetLastError()};
  }
  return OverlappedResult{.succeeded = true, .transferred = transferred};
}

struct CachedResponse {
  std::uint64_t request_id{};
  std::vector<std::byte> request_frame;
  Message response;
};

}  // namespace

class RecorderPipeServer::Impl final {
 public:
  explicit Impl(PipeServerOptions options) : options_(std::move(options)) {
    options_.duplicate_cache_capacity =
        std::clamp<std::size_t>(options_.duplicate_cache_capacity, 1, 1'024);
  }

  ~Impl() {
    stop();
  }

  bool start(Handler handler) {
    std::lock_guard lifecycle_lock(lifecycle_mutex_);
    if (worker_.joinable() || running_.load(std::memory_order_acquire)) {
      set_error("The recorder pipe server is already running.");
      return false;
    }
    if (!handler) {
      set_error("The recorder pipe server requires a request handler.");
      return false;
    }
    if (options_.pipe_name.empty()) {
      set_error("The recorder pipe name cannot be empty.");
      return false;
    }

    const auto user_sid = process_user_sid();
    if (!user_sid) {
      set_error("Could not determine the current Windows user SID.");
      return false;
    }
    CurrentUserSecurity security(*user_sid);
    if (!security.valid()) {
      set_error(security.error());
      return false;
    }

    constexpr DWORD pipe_buffer_size = static_cast<DWORD>(maximum_frame_size);
    pipe_ = CreateNamedPipeW(
        options_.pipe_name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1,
        pipe_buffer_size, pipe_buffer_size, 0, security.attributes());
    if (pipe_ == INVALID_HANDLE_VALUE) {
      const DWORD error = GetLastError();
      set_error(windows_error("Creating the recorder pipe", error));
      return false;
    }

    handler_ = std::move(handler);
    user_sid_ = *user_sid;
    stopping_.store(false, std::memory_order_release);
    running_.store(true, std::memory_order_release);
    try {
      worker_ = std::thread([this] { worker_main(); });
    } catch (...) {
      running_.store(false, std::memory_order_release);
      CloseHandle(pipe_);
      pipe_ = INVALID_HANDLE_VALUE;
      set_error("Could not create the recorder pipe worker thread.");
      return false;
    }
    return true;
  }

  void stop() {
    std::lock_guard lifecycle_lock(lifecycle_mutex_);
    stopping_.store(true, std::memory_order_release);
    if (worker_.joinable()) {
      CancelSynchronousIo(worker_.native_handle());
      const HANDLE wake = CreateFileW(options_.pipe_name.c_str(), GENERIC_READ | GENERIC_WRITE, 0,
                                      nullptr, OPEN_EXISTING, 0, nullptr);
      if (wake != INVALID_HANDLE_VALUE) {
        CloseHandle(wake);
      }
      worker_.join();
    }
    if (pipe_ != INVALID_HANDLE_VALUE) {
      CloseHandle(pipe_);
      pipe_ = INVALID_HANDLE_VALUE;
    }
    running_.store(false, std::memory_order_release);
  }

  [[nodiscard]] bool running() const {
    return running_.load(std::memory_order_acquire);
  }

  [[nodiscard]] std::string last_error() const {
    std::lock_guard lock(error_mutex_);
    return last_error_;
  }

 private:
  void set_error(std::string error) {
    std::lock_guard lock(error_mutex_);
    last_error_ = std::move(error);
  }

  [[nodiscard]] Message internal_error(const std::uint64_t request_id,
                                       const std::string_view detail) const {
    return make_command_result(request_id, CommandResult{.code = CommandCode::internal_error,
                                                         .detail = std::string(detail)});
  }

  [[nodiscard]] Message dispatch(const Message& request,
                                 const std::vector<std::byte>& request_frame,
                                 std::deque<CachedResponse>& cache) {
    const auto existing = std::ranges::find(cache, request.request_id, &CachedResponse::request_id);
    if (existing != cache.end()) {
      if (existing->request_frame == request_frame) {
        return existing->response;
      }
      return make_command_result(
          request.request_id,
          CommandResult{.code = CommandCode::duplicate_request_id,
                        .detail = "Request ID was already used for a different command."});
    }

    Message response;
    try {
      response = handler_(request);
    } catch (...) {
      response = internal_error(request.request_id, "The recorder request handler failed.");
    }
    if (response.request_id != request.request_id || !validate_message(response)) {
      response = internal_error(request.request_id, "The recorder produced an invalid response.");
    }

    if (cache.size() == options_.duplicate_cache_capacity) {
      cache.pop_front();
    }
    cache.push_back(CachedResponse{
        .request_id = request.request_id,
        .request_frame = request_frame,
        .response = response,
    });
    return response;
  }

  void serve_connection(std::deque<CachedResponse>& cache) {
    DWORD identity_error = ERROR_SUCCESS;
    if (!connected_client_is_current_user(pipe_, user_sid_, identity_error)) {
      set_error(windows_error("Checking the named-pipe client's user identity", identity_error));
      return;
    }

    std::array<std::byte, maximum_frame_size> buffer{};
    DWORD received = 0;
    if (!ReadFile(pipe_, buffer.data(), static_cast<DWORD>(buffer.size()), &received, nullptr)) {
      const DWORD error = GetLastError();
      if (error != ERROR_BROKEN_PIPE && error != ERROR_OPERATION_ABORTED) {
        set_error(windows_error("Reading a recorder IPC request", error));
      }
      return;
    }

    const std::span<const std::byte> request_bytes(buffer.data(), received);
    const DecodeResult decoded = decode_message(request_bytes);
    if (!decoded.message) {
      set_error("Rejected malformed recorder IPC: " + decoded.detail);
      return;
    }

    const std::vector<std::byte> request_frame(request_bytes.begin(), request_bytes.end());
    const Message response = dispatch(*decoded.message, request_frame, cache);
    const auto encoded_response = encode_message(response);
    if (!encoded_response) {
      set_error("Could not encode the recorder IPC response.");
      return;
    }

    DWORD written = 0;
    if (!WriteFile(pipe_, encoded_response->data(), static_cast<DWORD>(encoded_response->size()),
                   &written, nullptr) ||
        written != static_cast<DWORD>(encoded_response->size())) {
      const DWORD error = GetLastError();
      if (error != ERROR_BROKEN_PIPE && error != ERROR_OPERATION_ABORTED) {
        set_error(windows_error("Writing a recorder IPC response", error));
      }
      return;
    }
    FlushFileBuffers(pipe_);
  }

  void worker_main() {
    std::deque<CachedResponse> cache;
    while (!stopping_.load(std::memory_order_acquire)) {
      const BOOL connected = ConnectNamedPipe(pipe_, nullptr);
      const DWORD connect_error = connected ? ERROR_SUCCESS : GetLastError();
      if (!connected && connect_error != ERROR_PIPE_CONNECTED) {
        if (connect_error == ERROR_OPERATION_ABORTED && stopping_.load(std::memory_order_acquire)) {
          break;
        }
        set_error(windows_error("Accepting a recorder IPC client", connect_error));
        break;
      }
      if (!stopping_.load(std::memory_order_acquire)) {
        serve_connection(cache);
      }
      DisconnectNamedPipe(pipe_);
    }
    running_.store(false, std::memory_order_release);
  }

  PipeServerOptions options_;
  Handler handler_;
  std::vector<std::byte> user_sid_;
  HANDLE pipe_{INVALID_HANDLE_VALUE};
  std::thread worker_;
  std::atomic_bool stopping_{};
  std::atomic_bool running_{};
  mutable std::mutex lifecycle_mutex_;
  mutable std::mutex error_mutex_;
  std::string last_error_;
};

RecorderPipeServer::RecorderPipeServer(PipeServerOptions options)
    : impl_(std::make_unique<Impl>(std::move(options))) {}

RecorderPipeServer::~RecorderPipeServer() = default;

bool RecorderPipeServer::start(Handler handler) {
  return impl_->start(std::move(handler));
}

void RecorderPipeServer::stop() {
  impl_->stop();
}

bool RecorderPipeServer::running() const {
  return impl_->running();
}

std::string RecorderPipeServer::last_error() const {
  return impl_->last_error();
}

RecorderPipeClient::RecorderPipeClient(std::wstring pipe_name) : pipe_name_(std::move(pipe_name)) {}

IpcResult RecorderPipeClient::request(const Message& message,
                                      const std::chrono::milliseconds timeout) const {
  std::string protocol_detail;
  const auto frame = encode_message(message, &protocol_detail);
  if (!frame) {
    return IpcResult{.error = IpcError::protocol_error, .detail = std::move(protocol_detail)};
  }
  if (pipe_name_.empty()) {
    return IpcResult{.error = IpcError::server_not_found, .detail = "Pipe name is empty."};
  }
  if (timeout <= std::chrono::milliseconds::zero()) {
    return IpcResult{.error = IpcError::timed_out, .detail = "IPC deadline already expired."};
  }

  const auto deadline = std::chrono::steady_clock::now() + timeout;
  DWORD remaining = remaining_milliseconds(deadline);
  if (remaining == 0 || !WaitNamedPipeW(pipe_name_.c_str(), remaining)) {
    const DWORD error = remaining == 0 ? ERROR_TIMEOUT : GetLastError();
    return IpcResult{.error = map_connection_error(error),
                     .detail = windows_error("Waiting for the recorder pipe", error)};
  }

  const ScopedHandle pipe(
      CreateFileW(pipe_name_.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                  FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr));
  if (pipe.get() == INVALID_HANDLE_VALUE) {
    const DWORD error = GetLastError();
    return IpcResult{.error = map_connection_error(error),
                     .detail = windows_error("Opening the recorder pipe", error)};
  }

  DWORD read_mode = PIPE_READMODE_MESSAGE;
  if (!SetNamedPipeHandleState(pipe.get(), &read_mode, nullptr, nullptr)) {
    const DWORD error = GetLastError();
    return IpcResult{.error = map_connection_error(error),
                     .detail = windows_error("Selecting recorder pipe message mode", error)};
  }

  const ScopedHandle completion_event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
  if (completion_event.get() == nullptr || completion_event.get() == INVALID_HANDLE_VALUE) {
    return IpcResult{.error = IpcError::transport_error,
                     .detail = "Could not create the recorder IPC completion event."};
  }

  OVERLAPPED write_overlapped{};
  write_overlapped.hEvent = completion_event.get();
  DWORD immediate_bytes = 0;
  const BOOL write_completed =
      WriteFile(pipe.get(), frame->data(), static_cast<DWORD>(frame->size()), &immediate_bytes,
                &write_overlapped);
  const DWORD write_error = write_completed ? ERROR_SUCCESS : GetLastError();
  const OverlappedResult write_result = finish_overlapped(
      pipe.get(), write_overlapped, write_completed, write_error, immediate_bytes, deadline);
  if (!write_result.succeeded || write_result.transferred != static_cast<DWORD>(frame->size())) {
    const DWORD error = write_result.timed_out ? ERROR_TIMEOUT : write_result.error;
    return IpcResult{.error = map_connection_error(error),
                     .detail = windows_error("Writing the recorder IPC request", error)};
  }

  ResetEvent(completion_event.get());
  std::array<std::byte, maximum_frame_size> response_buffer{};
  OVERLAPPED read_overlapped{};
  read_overlapped.hEvent = completion_event.get();
  immediate_bytes = 0;
  const BOOL read_completed =
      ReadFile(pipe.get(), response_buffer.data(), static_cast<DWORD>(response_buffer.size()),
               &immediate_bytes, &read_overlapped);
  const DWORD read_error = read_completed ? ERROR_SUCCESS : GetLastError();
  const OverlappedResult read_result = finish_overlapped(
      pipe.get(), read_overlapped, read_completed, read_error, immediate_bytes, deadline);
  if (!read_result.succeeded) {
    const DWORD error = read_result.timed_out ? ERROR_TIMEOUT : read_result.error;
    return IpcResult{.error = map_connection_error(error),
                     .detail = windows_error("Reading the recorder IPC response", error)};
  }

  const DecodeResult decoded =
      decode_message(std::span(response_buffer.data(), read_result.transferred));
  if (!decoded.message) {
    return IpcResult{.error = IpcError::protocol_error, .detail = decoded.detail};
  }
  if (decoded.message->request_id != message.request_id) {
    return IpcResult{.error = IpcError::protocol_error,
                     .detail = "Recorder response used the wrong request ID."};
  }
  return IpcResult{.response = std::move(decoded.message)};
}

std::string_view to_string(const IpcError error) {
  switch (error) {
    case IpcError::none:
      return "none";
    case IpcError::already_running:
      return "already running";
    case IpcError::server_not_found:
      return "server not found";
    case IpcError::access_denied:
      return "access denied";
    case IpcError::timed_out:
      return "timed out";
    case IpcError::cancelled:
      return "cancelled";
    case IpcError::transport_error:
      return "transport error";
    case IpcError::protocol_error:
      return "protocol error";
    default:
      return "unknown";
  }
}

}  // namespace naddle::service
