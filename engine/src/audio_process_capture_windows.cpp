#include <Windows.h>
#include <audioclient.h>
#include <audioclientactivationparams.h>
#include <ksmedia.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
#include <wrl/implements.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <iomanip>
#include <limits>
#include <memory>
#include <mutex>
#include <naddle/audio/process_capture.hpp>
#include <naddle/core/bounded_queue.hpp>
#include <sstream>
#include <thread>
#include <unordered_set>
#include <utility>

namespace naddle::audio {
namespace {

using Microsoft::WRL::ComPtr;

constexpr DWORD minimum_application_loopback_build = 20'348;

class ComApartment final {
 public:
  ComApartment() : result_(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
  ~ComApartment() {
    if (result_ == S_OK || result_ == S_FALSE) {
      CoUninitialize();
    }
  }

  ComApartment(const ComApartment&) = delete;
  ComApartment& operator=(const ComApartment&) = delete;

  [[nodiscard]] bool available() const {
    return SUCCEEDED(result_) || result_ == RPC_E_CHANGED_MODE;
  }

 private:
  HRESULT result_{};
};

class UniqueHandle final {
 public:
  UniqueHandle() = default;
  explicit UniqueHandle(HANDLE handle) : handle_(handle) {}
  ~UniqueHandle() {
    reset();
  }

  UniqueHandle(const UniqueHandle&) = delete;
  UniqueHandle& operator=(const UniqueHandle&) = delete;

  UniqueHandle(UniqueHandle&& other) noexcept : handle_(std::exchange(other.handle_, nullptr)) {}
  UniqueHandle& operator=(UniqueHandle&& other) noexcept {
    if (this != &other) {
      reset(std::exchange(other.handle_, nullptr));
    }
    return *this;
  }

  void reset(HANDLE handle = nullptr) {
    if (handle_ != nullptr) {
      CloseHandle(handle_);
    }
    handle_ = handle;
  }

  [[nodiscard]] HANDLE get() const {
    return handle_;
  }

  [[nodiscard]] explicit operator bool() const {
    return handle_ != nullptr;
  }

 private:
  HANDLE handle_{};
};

struct CoTaskMemFormatDeleter {
  void operator()(WAVEFORMATEX* format) const {
    CoTaskMemFree(format);
  }
};

using UniqueWaveFormat = std::unique_ptr<WAVEFORMATEX, CoTaskMemFormatDeleter>;

[[nodiscard]] std::string format_hresult(const HRESULT result) {
  std::ostringstream output;
  output << "0x" << std::hex << std::uppercase << std::setw(8) << std::setfill('0')
         << static_cast<std::uint32_t>(result);
  return output.str();
}

[[nodiscard]] SampleEncoding encoding_for(const WAVEFORMATEX& format,
                                          const WAVEFORMATEXTENSIBLE* extensible) {
  if (format.wFormatTag == WAVE_FORMAT_PCM) {
    return SampleEncoding::pcm_integer;
  }
  if (format.wFormatTag == WAVE_FORMAT_IEEE_FLOAT) {
    return SampleEncoding::ieee_float;
  }
  if (extensible != nullptr && IsEqualGUID(extensible->SubFormat, KSDATAFORMAT_SUBTYPE_PCM)) {
    return SampleEncoding::pcm_integer;
  }
  if (extensible != nullptr &&
      IsEqualGUID(extensible->SubFormat, KSDATAFORMAT_SUBTYPE_IEEE_FLOAT)) {
    return SampleEncoding::ieee_float;
  }
  return SampleEncoding::unknown;
}

[[nodiscard]] MixFormat convert_mix_format(const WAVEFORMATEX& format) {
  WAVEFORMATEXTENSIBLE extensible_storage{};
  const WAVEFORMATEXTENSIBLE* extensible = nullptr;
  if (format.wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
      format.cbSize >= sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX)) {
    std::memcpy(&extensible_storage, &format, sizeof(extensible_storage));
    extensible = &extensible_storage;
  }
  return MixFormat{
      .sample_rate = format.nSamplesPerSec,
      .channel_count = format.nChannels,
      .bits_per_sample = format.wBitsPerSample,
      .valid_bits_per_sample =
          extensible != nullptr ? extensible->Samples.wValidBitsPerSample : format.wBitsPerSample,
      .channel_mask = extensible != nullptr ? extensible->dwChannelMask : 0,
      .encoding = encoding_for(format, extensible),
  };
}

[[nodiscard]] std::chrono::nanoseconds qpc_hundred_nanoseconds(const UINT64 value) {
  constexpr UINT64 maximum = static_cast<UINT64>(std::numeric_limits<std::int64_t>::max());
  if (value > maximum / 100) {
    return std::chrono::nanoseconds::max();
  }
  return std::chrono::nanoseconds(static_cast<std::int64_t>(value * 100));
}

[[nodiscard]] ProcessCaptureState state_for_error(const HRESULT result) {
  if (result == E_ACCESSDENIED || result == HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED)) {
    return ProcessCaptureState::access_denied;
  }
  if (result == E_NOTIMPL || result == E_NOINTERFACE || result == E_ILLEGAL_METHOD_CALL ||
      result == HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED) ||
      result == HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND)) {
    return ProcessCaptureState::unsupported;
  }
  if (result == HRESULT_FROM_WIN32(ERROR_INVALID_PARAMETER) ||
      result == HRESULT_FROM_WIN32(ERROR_NOT_FOUND)) {
    return ProcessCaptureState::process_exited;
  }
  return ProcessCaptureState::faulted;
}

[[nodiscard]] PROCESS_LOOPBACK_MODE native_mode(const ProcessLoopbackMode mode) {
  return mode == ProcessLoopbackMode::include_process_tree
             ? PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE
             : PROCESS_LOOPBACK_MODE_EXCLUDE_TARGET_PROCESS_TREE;
}

class ActivateCompletion final
    : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<
                                              Microsoft::WRL::RuntimeClassType::ClassicCom>,
                                          Microsoft::WRL::FtmBase,
                                          IActivateAudioInterfaceCompletionHandler> {
 public:
  ActivateCompletion() : completed_(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}

  [[nodiscard]] HANDLE event() const {
    return completed_.get();
  }

  HRESULT STDMETHODCALLTYPE
  ActivateCompleted(IActivateAudioInterfaceAsyncOperation* operation) override {
    HRESULT activation_result = E_UNEXPECTED;
    ComPtr<IUnknown> activated_interface;
    HRESULT result = operation->GetActivateResult(&activation_result, &activated_interface);
    if (SUCCEEDED(result)) {
      result = activation_result;
    }
    {
      std::lock_guard lock(mutex_);
      result_ = result;
      activated_interface_ = std::move(activated_interface);
    }
    SetEvent(completed_.get());
    return S_OK;
  }

  [[nodiscard]] HRESULT audio_client(ComPtr<IAudioClient>& client) const {
    std::lock_guard lock(mutex_);
    if (FAILED(result_)) {
      return result_;
    }
    if (!activated_interface_) {
      return E_UNEXPECTED;
    }
    return activated_interface_.As(&client);
  }

 private:
  UniqueHandle completed_;
  mutable std::mutex mutex_;
  HRESULT result_{E_PENDING};
  ComPtr<IUnknown> activated_interface_;
};

[[nodiscard]] bool same_target(const ProcessCaptureTarget& left,
                               const ProcessCaptureTarget& right) {
  return left.root_process_id == right.root_process_id && left.mode == right.mode;
}

[[nodiscard]] std::optional<std::string> validate_config(const ProcessCaptureConfig& config) {
  if (config.targets.empty()) {
    return "At least one process audio target is required.";
  }
  if (config.packet_queue_capacity == 0) {
    return "The process audio packet queue capacity must be greater than zero.";
  }
  if (config.activation_timeout.count() <= 0 ||
      config.activation_timeout.count() > static_cast<std::int64_t>(INFINITE - 1)) {
    return "The process audio activation timeout is outside the supported range.";
  }

  std::unordered_set<std::uint32_t> track_ids;
  for (std::size_t index = 0; index < config.targets.size(); ++index) {
    const ProcessCaptureTarget& target = config.targets[index];
    if (target.root_process_id == 0) {
      return "A process audio target cannot use process ID zero.";
    }
    if (!track_ids.insert(target.track_id).second) {
      return "Every process audio target must have a unique track ID.";
    }
    for (std::size_t previous = 0; previous < index; ++previous) {
      if (same_target(target, config.targets[previous])) {
        return "A process tree and loopback mode pair may be configured only once.";
      }
    }
  }
  return std::nullopt;
}

}  // namespace

bool application_loopback_supported() {
  using RtlGetVersionFunction = LONG(WINAPI*)(OSVERSIONINFOW*);
  const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
  if (ntdll == nullptr) {
    return false;
  }
  const auto rtl_get_version =
      reinterpret_cast<RtlGetVersionFunction>(GetProcAddress(ntdll, "RtlGetVersion"));
  if (rtl_get_version == nullptr) {
    return false;
  }

  OSVERSIONINFOW version{};
  version.dwOSVersionInfoSize = sizeof(version);
  return rtl_get_version(&version) == 0 && version.dwMajorVersion >= 10 &&
         version.dwBuildNumber >= minimum_application_loopback_build;
}

class ProcessCaptureSession::Impl final {
 public:
  explicit Impl(ProcessCaptureConfig config) : config_(std::move(config)) {}

  ~Impl() {
    stop();
  }

  [[nodiscard]] ProcessCaptureStartResult start() {
    stop();

    const std::optional<std::string> validation_error = validate_config(config_);
    if (validation_error) {
      return ProcessCaptureStartResult{.error = *validation_error};
    }

    {
      std::lock_guard lock(mutex_);
      statuses_.clear();
      statuses_.reserve(config_.targets.size());
      for (const ProcessCaptureTarget& target : config_.targets) {
        statuses_.push_back(ProcessCaptureTrackStatus{
            .target = target,
            .state = ProcessCaptureState::starting,
        });
      }
      queue_ = std::make_shared<naddle::BoundedQueue<ProcessAudioPacket>>(
          config_.packet_queue_capacity, naddle::QueueOverflowPolicy::drop_oldest);
      stop_event_.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
      pending_starts_ = config_.targets.size();
      successful_starts_ = 0;
    }

    if (!stop_event_) {
      set_all_start_failures(ProcessCaptureState::faulted,
                             "Could not create the process audio stop event.");
      return snapshot_start_result();
    }
    if (!application_loopback_supported()) {
      set_all_start_failures(
          ProcessCaptureState::unsupported,
          "Application Loopback requires Windows 10 build 20348 or newer.");
      return snapshot_start_result();
    }

    for (std::size_t index = 0; index < config_.targets.size(); ++index) {
      workers_.emplace_back([this, index] { capture_main(index); });
    }

    std::unique_lock lock(mutex_);
    state_changed_.wait(lock, [this] { return pending_starts_ == 0; });
    ProcessCaptureStartResult result = snapshot_start_result_locked();
    lock.unlock();

    if (!result.started) {
      join_workers();
      stop_event_.reset();
      if (queue_) {
        queue_->close();
      }
    }
    return result;
  }

  void stop() {
    if (stop_event_) {
      SetEvent(stop_event_.get());
    }
    if (queue_) {
      queue_->close();
    }
    join_workers();

    std::lock_guard lock(mutex_);
    for (ProcessCaptureTrackStatus& status : statuses_) {
      if (status.state == ProcessCaptureState::starting ||
          status.state == ProcessCaptureState::capturing ||
          status.state == ProcessCaptureState::discontinuity) {
        status.state = ProcessCaptureState::stopped;
      }
    }
    pending_starts_ = 0;
    stop_event_.reset();
  }

  [[nodiscard]] bool running() const {
    std::lock_guard lock(mutex_);
    return std::any_of(statuses_.begin(), statuses_.end(), [](const auto& status) {
      return status.state == ProcessCaptureState::starting ||
             status.state == ProcessCaptureState::capturing ||
             status.state == ProcessCaptureState::discontinuity;
    });
  }

  [[nodiscard]] std::vector<ProcessCaptureTrackStatus> track_statuses() const {
    std::lock_guard lock(mutex_);
    return statuses_;
  }

  [[nodiscard]] std::optional<ProcessAudioPacket> try_pop_packet() {
    const auto queue = queue_pointer();
    return queue != nullptr ? queue->try_pop() : std::nullopt;
  }

  [[nodiscard]] std::optional<ProcessAudioPacket> wait_pop_packet(
      const std::chrono::milliseconds timeout) {
    const auto queue = queue_pointer();
    return queue != nullptr ? queue->pop_for(timeout) : std::nullopt;
  }

  [[nodiscard]] std::size_t queued_packet_count() const {
    const auto queue = queue_pointer();
    return queue != nullptr ? queue->size() : 0;
  }

  [[nodiscard]] std::size_t dropped_packet_count() const {
    const auto queue = queue_pointer();
    return queue != nullptr ? queue->dropped_count() : 0;
  }

 private:
  [[nodiscard]] std::shared_ptr<naddle::BoundedQueue<ProcessAudioPacket>> queue_pointer() {
    std::lock_guard lock(mutex_);
    return queue_;
  }

  [[nodiscard]] std::shared_ptr<const naddle::BoundedQueue<ProcessAudioPacket>> queue_pointer()
      const {
    std::lock_guard lock(mutex_);
    return queue_;
  }

  void join_workers() {
    for (std::thread& worker : workers_) {
      if (worker.joinable()) {
        worker.join();
      }
    }
    workers_.clear();
  }

  void set_all_start_failures(const ProcessCaptureState state, const std::string& error) {
    std::lock_guard lock(mutex_);
    for (ProcessCaptureTrackStatus& status : statuses_) {
      status.state = state;
      status.error = error;
    }
    pending_starts_ = 0;
    if (queue_) {
      queue_->close();
    }
    stop_event_.reset();
  }

  [[nodiscard]] ProcessCaptureStartResult snapshot_start_result() const {
    std::lock_guard lock(mutex_);
    return snapshot_start_result_locked();
  }

  [[nodiscard]] ProcessCaptureStartResult snapshot_start_result_locked() const {
    ProcessCaptureStartResult result{
        .started = successful_starts_ != 0,
        .tracks = statuses_,
    };
    if (!result.started) {
      result.error = "No process audio tracks started.";
      if (!statuses_.empty() && !statuses_.front().error.empty()) {
        result.error += " " + statuses_.front().error;
      }
    }
    return result;
  }

  void announce_start(const std::size_t index, const ProcessCaptureState state,
                      std::string error, const std::optional<MixFormat> mix_format = std::nullopt) {
    {
      std::lock_guard lock(mutex_);
      ProcessCaptureTrackStatus& status = statuses_[index];
      status.state = state;
      status.error = std::move(error);
      status.mix_format = mix_format;
      if (state == ProcessCaptureState::capturing) {
        ++successful_starts_;
      }
      if (pending_starts_ > 0) {
        --pending_starts_;
      }
    }
    state_changed_.notify_all();
  }

  void set_runtime_state(const std::size_t index, const ProcessCaptureState state,
                         std::string error = {}) {
    std::lock_guard lock(mutex_);
    statuses_[index].state = state;
    statuses_[index].error = std::move(error);
  }

  [[nodiscard]] bool drain_packets(const std::size_t index, IAudioCaptureClient* capture) {
    for (;;) {
      UINT32 next_packet_frames = 0;
      HRESULT result = capture->GetNextPacketSize(&next_packet_frames);
      if (FAILED(result)) {
        set_runtime_state(index, state_for_error(result),
                          "Reading the next process audio packet size failed (" +
                              format_hresult(result) + ").");
        return false;
      }
      if (next_packet_frames == 0) {
        return true;
      }

      BYTE* samples = nullptr;
      UINT32 frame_count = 0;
      DWORD flags = 0;
      UINT64 endpoint_frame_position = 0;
      UINT64 qpc_position = 0;
      result = capture->GetBuffer(&samples, &frame_count, &flags, &endpoint_frame_position,
                                  &qpc_position);
      if (FAILED(result)) {
        set_runtime_state(index, state_for_error(result),
                          "Reading a process audio packet failed (" + format_hresult(result) +
                              ").");
        return false;
      }

      // Diagnostic-only path: never dereference or copy samples. Release the WASAPI buffer after
      // collecting timestamp/health metadata.
      const bool silent = (flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0;
      const bool discontinuity = (flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) != 0;
      const bool timestamp_error = (flags & AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR) != 0;
      const ProcessCaptureTarget target = config_.targets[index];
      ProcessAudioPacket packet{
          .track_id = target.track_id,
          .root_process_id = target.root_process_id,
          .received_at = std::chrono::steady_clock::now(),
          .endpoint_monotonic_timestamp = qpc_hundred_nanoseconds(qpc_position),
          .frame_count = frame_count,
          .endpoint_frame_position = endpoint_frame_position,
          .silent = silent,
          .discontinuity = discontinuity,
          .timestamp_error = timestamp_error,
      };

      result = capture->ReleaseBuffer(frame_count);
      if (FAILED(result)) {
        set_runtime_state(index, state_for_error(result),
                          "Releasing a process audio packet failed (" + format_hresult(result) +
                              ").");
        return false;
      }

      naddle::QueuePushResult queue_result = naddle::QueuePushResult::closed;
      const auto queue = queue_pointer();
      if (queue != nullptr) {
        queue_result = queue->push(std::move(packet));
      }
      {
        std::lock_guard lock(mutex_);
        ProcessCaptureTrackStatus& status = statuses_[index];
        ++status.packet_count;
        status.frame_count += frame_count;
        status.silent_packet_count += silent ? 1U : 0U;
        status.discontinuity_count += discontinuity ? 1U : 0U;
        status.timestamp_error_count += timestamp_error ? 1U : 0U;
        if (queue_result == naddle::QueuePushResult::accepted_after_dropping_oldest ||
            queue_result == naddle::QueuePushResult::rejected_full) {
          ++status.queue_overflow_count;
        }
        if (status.state == ProcessCaptureState::capturing ||
            status.state == ProcessCaptureState::discontinuity) {
          status.state = discontinuity ? ProcessCaptureState::discontinuity
                                       : ProcessCaptureState::capturing;
        }
      }
      static_cast<void>(samples);
    }
  }

  void capture_main(const std::size_t index) {
    const ProcessCaptureTarget target = config_.targets[index];
    ComApartment apartment;
    if (!apartment.available()) {
      announce_start(index, ProcessCaptureState::faulted,
                     "COM initialization failed in the process audio capture thread.");
      return;
    }

    UniqueHandle process(OpenProcess(SYNCHRONIZE, FALSE, target.root_process_id));
    if (!process) {
      const DWORD error = GetLastError();
      if (error == ERROR_ACCESS_DENIED) {
        announce_start(index, ProcessCaptureState::access_denied,
                       "Windows denied access to synchronize with the target process.");
      } else if (error == ERROR_INVALID_PARAMETER) {
        announce_start(index, ProcessCaptureState::process_exited,
                       "The target process does not exist or has already exited.");
      } else {
        announce_start(index, ProcessCaptureState::faulted,
                       "Could not open the target process (" +
                           format_hresult(HRESULT_FROM_WIN32(error)) + ").");
      }
      return;
    }

    const ComPtr<ActivateCompletion> completion = Microsoft::WRL::Make<ActivateCompletion>();
    if (!completion || completion->event() == nullptr) {
      announce_start(index, ProcessCaptureState::faulted,
                     "Could not create the Application Loopback completion event.");
      return;
    }

    AUDIOCLIENT_ACTIVATION_PARAMS activation{};
    activation.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
    activation.ProcessLoopbackParams.TargetProcessId = target.root_process_id;
    activation.ProcessLoopbackParams.ProcessLoopbackMode = native_mode(target.mode);
    PROPVARIANT parameters{};
    parameters.vt = VT_BLOB;
    parameters.blob.cbSize = sizeof(activation);
    parameters.blob.pBlobData = reinterpret_cast<BYTE*>(&activation);

    ComPtr<IActivateAudioInterfaceAsyncOperation> operation;
    HRESULT result = ActivateAudioInterfaceAsync(
        VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK, __uuidof(IAudioClient), &parameters,
        completion.Get(), &operation);
    if (FAILED(result)) {
      announce_start(index, state_for_error(result),
                     "Starting Application Loopback activation failed (" + format_hresult(result) +
                         ").");
      return;
    }

    const HANDLE activation_events[] = {completion->event(), stop_event_.get(), process.get()};
    const DWORD activation_wait = WaitForMultipleObjects(
        3, activation_events, FALSE, static_cast<DWORD>(config_.activation_timeout.count()));
    if (activation_wait == WAIT_OBJECT_0 + 1) {
      announce_start(index, ProcessCaptureState::stopped,
                     "Process audio capture was stopped during activation.");
      return;
    }
    if (activation_wait == WAIT_OBJECT_0 + 2) {
      announce_start(index, ProcessCaptureState::process_exited,
                     "The target process exited during audio activation.");
      return;
    }
    if (activation_wait == WAIT_TIMEOUT) {
      announce_start(index, ProcessCaptureState::faulted,
                     "Application Loopback activation timed out.");
      return;
    }
    if (activation_wait != WAIT_OBJECT_0) {
      const HRESULT wait_error = HRESULT_FROM_WIN32(GetLastError());
      announce_start(index, ProcessCaptureState::faulted,
                     "Waiting for Application Loopback activation failed (" +
                         format_hresult(wait_error) + ").");
      return;
    }

    ComPtr<IAudioClient> client;
    result = completion->audio_client(client);
    if (FAILED(result) || !client) {
      announce_start(index, state_for_error(result),
                     "Application Loopback activation failed (" + format_hresult(result) + ").");
      return;
    }

    WAVEFORMATEX* allocated_format = nullptr;
    result = client->GetMixFormat(&allocated_format);
    UniqueWaveFormat owned_format(allocated_format);
    WAVEFORMATEX canonical_format{
        .wFormatTag = WAVE_FORMAT_IEEE_FLOAT,
        .nChannels = 2,
        .nSamplesPerSec = 48'000,
        .nAvgBytesPerSec = 48'000 * 2 * sizeof(float),
        .nBlockAlign = 2 * sizeof(float),
        .wBitsPerSample = 32,
        .cbSize = 0,
    };
    // Some Application Loopback virtual clients return E_NOTIMPL from GetMixFormat. Microsoft’s
    // sample initializes those clients with an explicit shared-mode format and asks the audio
    // engine to convert. Prefer the reported format when present, otherwise use canonical float.
    WAVEFORMATEX* format = owned_format.get();
    if (result == E_NOTIMPL) {
      format = &canonical_format;
    } else if (FAILED(result) || format == nullptr) {
      announce_start(index, state_for_error(result),
                     "Could not read the process loopback mix format (" +
                         format_hresult(result) + ").");
      return;
    }
    const MixFormat public_format = convert_mix_format(*format);

    constexpr DWORD stream_flags = AUDCLNT_STREAMFLAGS_LOOPBACK |
                                   AUDCLNT_STREAMFLAGS_EVENTCALLBACK |
                                   AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM;
    result = client->Initialize(AUDCLNT_SHAREMODE_SHARED, stream_flags, 0, 0, format, nullptr);
    if (FAILED(result)) {
      announce_start(index, state_for_error(result),
                     "Could not initialize shared Application Loopback capture (" +
                         format_hresult(result) + ").");
      return;
    }

    UniqueHandle samples_ready(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    if (!samples_ready) {
      announce_start(index, ProcessCaptureState::faulted,
                     "Could not create the process audio sample event.");
      return;
    }
    result = client->SetEventHandle(samples_ready.get());
    if (FAILED(result)) {
      announce_start(index, state_for_error(result),
                     "Could not connect the process audio sample event (" +
                         format_hresult(result) + ").");
      return;
    }

    ComPtr<IAudioCaptureClient> capture;
    result = client->GetService(IID_PPV_ARGS(&capture));
    if (FAILED(result)) {
      announce_start(index, state_for_error(result),
                     "Could not open the process audio capture client (" +
                         format_hresult(result) + ").");
      return;
    }

    result = client->Start();
    if (FAILED(result)) {
      announce_start(index, state_for_error(result),
                     "Could not start Application Loopback capture (" + format_hresult(result) +
                         ").");
      return;
    }
    announce_start(index, ProcessCaptureState::capturing, {}, public_format);

    const HANDLE capture_events[] = {stop_event_.get(), samples_ready.get(), process.get()};
    bool keep_running = true;
    while (keep_running) {
      const DWORD wait_result = WaitForMultipleObjects(3, capture_events, FALSE, INFINITE);
      switch (wait_result) {
        case WAIT_OBJECT_0:
          set_runtime_state(index, ProcessCaptureState::stopped);
          keep_running = false;
          break;
        case WAIT_OBJECT_0 + 1:
          keep_running = drain_packets(index, capture.Get());
          break;
        case WAIT_OBJECT_0 + 2:
          set_runtime_state(index, ProcessCaptureState::process_exited,
                            "The target process exited while audio capture was active.");
          keep_running = false;
          break;
        default: {
          const HRESULT wait_error = HRESULT_FROM_WIN32(GetLastError());
          set_runtime_state(index, ProcessCaptureState::faulted,
                            "Waiting for process audio packets failed (" +
                                format_hresult(wait_error) + ").");
          keep_running = false;
          break;
        }
      }
    }

    result = client->Stop();
    if (FAILED(result) && result != AUDCLNT_E_NOT_INITIALIZED) {
      std::lock_guard lock(mutex_);
      ProcessCaptureTrackStatus& status = statuses_[index];
      if (status.state == ProcessCaptureState::stopped) {
        status.state = state_for_error(result);
        status.error = "Stopping Application Loopback capture failed (" +
                       format_hresult(result) + ").";
      }
    }
  }

  ProcessCaptureConfig config_;
  mutable std::mutex mutex_;
  std::condition_variable state_changed_;
  UniqueHandle stop_event_;
  std::vector<std::thread> workers_;
  std::vector<ProcessCaptureTrackStatus> statuses_;
  std::shared_ptr<naddle::BoundedQueue<ProcessAudioPacket>> queue_;
  std::size_t pending_starts_{};
  std::size_t successful_starts_{};
};

ProcessCaptureSession::ProcessCaptureSession(ProcessCaptureConfig config)
    : impl_(std::make_unique<Impl>(std::move(config))) {}

ProcessCaptureSession::~ProcessCaptureSession() = default;

ProcessCaptureStartResult ProcessCaptureSession::start() {
  return impl_->start();
}

void ProcessCaptureSession::stop() {
  impl_->stop();
}

bool ProcessCaptureSession::running() const {
  return impl_->running();
}

std::vector<ProcessCaptureTrackStatus> ProcessCaptureSession::track_statuses() const {
  return impl_->track_statuses();
}

std::optional<ProcessAudioPacket> ProcessCaptureSession::try_pop_packet() {
  return impl_->try_pop_packet();
}

std::optional<ProcessAudioPacket> ProcessCaptureSession::wait_pop_packet(
    const std::chrono::milliseconds timeout) {
  return impl_->wait_pop_packet(timeout);
}

std::size_t ProcessCaptureSession::queued_packet_count() const {
  return impl_->queued_packet_count();
}

std::size_t ProcessCaptureSession::dropped_packet_count() const {
  return impl_->dropped_packet_count();
}

}  // namespace naddle::audio
