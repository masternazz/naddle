#include <Windows.h>
#include <audioclient.h>
#include <ksmedia.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <iomanip>
#include <limits>
#include <mutex>
#include <naddle/audio/capture.hpp>
#include <sstream>
#include <thread>
#include <utility>

namespace naddle::audio {
namespace {

using Microsoft::WRL::ComPtr;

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

class EventHandle final {
 public:
  EventHandle() : handle_(CreateEventW(nullptr, FALSE, FALSE, nullptr)) {}
  ~EventHandle() {
    if (handle_ != nullptr) {
      CloseHandle(handle_);
    }
  }

  EventHandle(const EventHandle&) = delete;
  EventHandle& operator=(const EventHandle&) = delete;

  [[nodiscard]] HANDLE get() const {
    return handle_;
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

[[nodiscard]] std::wstring utf8_to_wide(const std::string_view input) {
  if (input.empty() || input.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
    return {};
  }

  const int input_size = static_cast<int>(input.size());
  const int required =
      MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, input.data(), input_size, nullptr, 0);
  if (required <= 0) {
    return {};
  }
  std::wstring result(static_cast<std::size_t>(required), L'\0');
  if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, input.data(), input_size, result.data(),
                          required) <= 0) {
    return {};
  }
  return result;
}

[[nodiscard]] ERole endpoint_role(const EndpointRole role) {
  switch (role) {
    case EndpointRole::console:
      return eConsole;
    case EndpointRole::communications:
      return eCommunications;
    case EndpointRole::multimedia:
    default:
      return eMultimedia;
  }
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
  constexpr auto maximum = static_cast<UINT64>(std::numeric_limits<std::int64_t>::max());
  if (value > maximum / 100) {
    return std::chrono::nanoseconds::max();
  }
  return std::chrono::nanoseconds(static_cast<std::int64_t>(value * 100));
}

[[nodiscard]] bool device_was_invalidated(const HRESULT result) {
  return result == AUDCLNT_E_DEVICE_INVALIDATED || result == AUDCLNT_E_RESOURCES_INVALIDATED ||
         result == AUDCLNT_E_SERVICE_NOT_RUNNING;
}

}  // namespace

class DiagnosticCaptureSession::Impl final {
 public:
  Impl(DiagnosticCaptureConfig config, PacketCallback callback)
      : config_(std::move(config)), callback_(std::move(callback)) {}

  ~Impl() {
    stop();
  }

  DiagnosticCaptureStartResult start() {
    stop();

    std::unique_lock lock(mutex_);
    stop_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (stop_event_ == nullptr) {
      return DiagnosticCaptureStartResult{
          .error = "Could not create the audio capture stop event.",
      };
    }

    start_result_ = {};
    statistics_ = {};
    tracker_.reset();
    starting_ = true;
    worker_ = std::thread([this] { capture_main(); });
    state_changed_.wait(lock, [this] { return !starting_; });
    const DiagnosticCaptureStartResult result = start_result_;
    lock.unlock();

    if (!result.started) {
      if (worker_.joinable()) {
        worker_.join();
      }
      close_stop_event();
    }
    return result;
  }

  void stop() {
    HANDLE stop_event = nullptr;
    {
      std::lock_guard lock(mutex_);
      stop_event = stop_event_;
    }
    if (stop_event != nullptr) {
      SetEvent(stop_event);
    }
    if (worker_.joinable()) {
      worker_.join();
    }
    {
      std::lock_guard lock(mutex_);
      running_ = false;
      starting_ = false;
    }
    close_stop_event();
  }

  [[nodiscard]] bool running() const {
    std::lock_guard lock(mutex_);
    return running_;
  }

  [[nodiscard]] DiagnosticCaptureStatistics statistics() const {
    std::lock_guard lock(mutex_);
    DiagnosticCaptureStatistics result = statistics_;
    result.timing = tracker_.statistics();
    return result;
  }

 private:
  void close_stop_event() {
    std::lock_guard lock(mutex_);
    if (stop_event_ != nullptr) {
      CloseHandle(stop_event_);
      stop_event_ = nullptr;
    }
  }

  void signal_start(DiagnosticCaptureStartResult result) {
    {
      std::lock_guard lock(mutex_);
      start_result_ = std::move(result);
      running_ = start_result_.started;
      starting_ = false;
    }
    state_changed_.notify_all();
  }

  void fail_before_start(const std::string& message) {
    signal_start(DiagnosticCaptureStartResult{.error = message});
  }

  [[nodiscard]] ComPtr<IMMDevice> select_device(IMMDeviceEnumerator* enumerator,
                                                std::string& error) const {
    ComPtr<IMMDevice> device;
    HRESULT result = S_OK;
    if (config_.endpoint_id) {
      const std::wstring endpoint_id = utf8_to_wide(*config_.endpoint_id);
      if (endpoint_id.empty()) {
        error = "The requested endpoint ID is not valid UTF-8.";
        return device;
      }
      result = enumerator->GetDevice(endpoint_id.c_str(), &device);
    } else {
      const EDataFlow flow =
          config_.mode == DiagnosticCaptureMode::render_loopback ? eRender : eCapture;
      result =
          enumerator->GetDefaultAudioEndpoint(flow, endpoint_role(config_.default_role), &device);
    }
    if (FAILED(result)) {
      error = "Could not open the requested audio endpoint (" + format_hresult(result) + ").";
    }
    return device;
  }

  bool record_runtime_error(const HRESULT result, const std::string_view operation) {
    std::lock_guard lock(mutex_);
    statistics_.last_error = std::string(operation) + " failed (" + format_hresult(result) + ").";
    if (device_was_invalidated(result)) {
      statistics_.device_invalidated = true;
    }
    return false;
  }

  bool drain_packets(IAudioCaptureClient* capture, const std::uint32_t sample_rate) {
    for (;;) {
      UINT32 next_packet_frames = 0;
      const HRESULT size_result = capture->GetNextPacketSize(&next_packet_frames);
      if (FAILED(size_result)) {
        return record_runtime_error(size_result, "Reading the next audio packet size");
      }
      if (next_packet_frames == 0) {
        return true;
      }

      BYTE* samples = nullptr;
      UINT32 frame_count = 0;
      DWORD flags = 0;
      UINT64 device_position = 0;
      UINT64 qpc_position = 0;
      const HRESULT buffer_result =
          capture->GetBuffer(&samples, &frame_count, &flags, &device_position, &qpc_position);
      if (FAILED(buffer_result)) {
        return record_runtime_error(buffer_result, "Reading an audio packet");
      }

      // The samples pointer is intentionally never dereferenced or persisted. This session is a
      // timing/device diagnostic, not an audio recorder.
      const bool silent = (flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0;
      const bool discontinuity = (flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) != 0;
      const bool timestamp_error = (flags & AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR) != 0;
      const CapturedPacketInfo packet{
          .received_at = std::chrono::steady_clock::now(),
          .monotonic_timestamp = qpc_hundred_nanoseconds(qpc_position),
          .frame_count = frame_count,
          .device_position = device_position,
          .silent = silent,
          .discontinuity = discontinuity,
          .timestamp_error = timestamp_error,
      };

      {
        std::lock_guard lock(mutex_);
        tracker_.observe(PacketTimingObservation{
            .frame_count = frame_count,
            .sample_rate = sample_rate,
            .monotonic_timestamp = packet.monotonic_timestamp,
            .timestamp_valid = !timestamp_error,
            .discontinuity = discontinuity,
            .silent = silent,
        });
      }

      const HRESULT release_result = capture->ReleaseBuffer(frame_count);
      if (FAILED(release_result)) {
        return record_runtime_error(release_result, "Releasing an audio packet");
      }

      if (callback_) {
        try {
          callback_(packet);
        } catch (...) {
          std::lock_guard lock(mutex_);
          statistics_.last_error = "The diagnostic packet callback threw an exception.";
        }
      }
      static_cast<void>(samples);
    }
  }

  void capture_main() {
    ComApartment apartment;
    if (!apartment.available()) {
      fail_before_start("COM initialization failed in the audio capture thread.");
      return;
    }

    ComPtr<IMMDeviceEnumerator> enumerator;
    HRESULT result = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                      IID_PPV_ARGS(&enumerator));
    if (FAILED(result)) {
      fail_before_start("Could not create the Windows audio enumerator (" + format_hresult(result) +
                        ").");
      return;
    }

    std::string selection_error;
    ComPtr<IMMDevice> device = select_device(enumerator.Get(), selection_error);
    if (!device) {
      fail_before_start(selection_error);
      return;
    }

    ComPtr<IAudioClient> client;
    result = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client);
    if (FAILED(result)) {
      fail_before_start("Could not activate WASAPI for this endpoint (" + format_hresult(result) +
                        ").");
      return;
    }

    WAVEFORMATEX* allocated_format = nullptr;
    result = client->GetMixFormat(&allocated_format);
    UniqueWaveFormat format(allocated_format);
    if (FAILED(result) || format == nullptr) {
      fail_before_start("Could not read the endpoint mix format (" + format_hresult(result) + ").");
      return;
    }
    const MixFormat public_format = convert_mix_format(*format);

    DWORD stream_flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_NOPERSIST;
    if (config_.mode == DiagnosticCaptureMode::render_loopback) {
      stream_flags |= AUDCLNT_STREAMFLAGS_LOOPBACK;
    }
    constexpr REFERENCE_TIME requested_buffer_duration = 10'000'000;
    result = client->Initialize(AUDCLNT_SHAREMODE_SHARED, stream_flags, requested_buffer_duration,
                                0, format.get(), nullptr);
    if (FAILED(result)) {
      fail_before_start("Could not initialize shared WASAPI capture (" + format_hresult(result) +
                        ").");
      return;
    }

    EventHandle samples_ready;
    if (samples_ready.get() == nullptr) {
      fail_before_start("Could not create the WASAPI sample event.");
      return;
    }
    result = client->SetEventHandle(samples_ready.get());
    if (FAILED(result)) {
      fail_before_start("Could not connect the WASAPI sample event (" + format_hresult(result) +
                        ").");
      return;
    }

    ComPtr<IAudioCaptureClient> capture;
    result = client->GetService(IID_PPV_ARGS(&capture));
    if (FAILED(result)) {
      fail_before_start("Could not open the WASAPI capture client (" + format_hresult(result) +
                        ").");
      return;
    }

    result = client->Start();
    if (FAILED(result)) {
      fail_before_start("Could not start WASAPI capture (" + format_hresult(result) + ").");
      return;
    }
    signal_start(DiagnosticCaptureStartResult{.started = true, .mix_format = public_format});

    HANDLE stop_event = nullptr;
    {
      std::lock_guard lock(mutex_);
      stop_event = stop_event_;
    }
    const HANDLE events[] = {stop_event, samples_ready.get()};
    bool keep_running = true;
    while (keep_running) {
      const DWORD wait_result = WaitForMultipleObjects(2, events, FALSE, INFINITE);
      switch (wait_result) {
        case WAIT_OBJECT_0:
          keep_running = false;
          break;
        case WAIT_OBJECT_0 + 1:
          keep_running = drain_packets(capture.Get(), public_format.sample_rate);
          break;
        default:
          record_runtime_error(HRESULT_FROM_WIN32(GetLastError()), "Waiting for an audio packet");
          keep_running = false;
          break;
      }
    }

    result = client->Stop();
    if (FAILED(result) && !device_was_invalidated(result)) {
      record_runtime_error(result, "Stopping WASAPI capture");
    }
    std::lock_guard lock(mutex_);
    running_ = false;
  }

  DiagnosticCaptureConfig config_;
  PacketCallback callback_;
  mutable std::mutex mutex_;
  std::condition_variable state_changed_;
  std::thread worker_;
  HANDLE stop_event_{};
  bool starting_{};
  bool running_{};
  DiagnosticCaptureStartResult start_result_;
  DiagnosticCaptureStatistics statistics_;
  StreamTimingTracker tracker_;
};

DiagnosticCaptureSession::DiagnosticCaptureSession(DiagnosticCaptureConfig config,
                                                   PacketCallback callback)
    : impl_(std::make_unique<Impl>(std::move(config), std::move(callback))) {}

DiagnosticCaptureSession::~DiagnosticCaptureSession() = default;

DiagnosticCaptureStartResult DiagnosticCaptureSession::start() {
  return impl_->start();
}

void DiagnosticCaptureSession::stop() {
  impl_->stop();
}

bool DiagnosticCaptureSession::running() const {
  return impl_->running();
}

DiagnosticCaptureStatistics DiagnosticCaptureSession::statistics() const {
  return impl_->statistics();
}

}  // namespace naddle::audio
