#include <Windows.h>
#include <audioclient.h>
#include <audioclientactivationparams.h>
#include <ksmedia.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
#include <wrl/implements.h>

#include <condition_variable>
#include <cstring>
#include <iomanip>
#include <limits>
#include <mutex>
#include <naddle/audio/pcm_capture.hpp>
#include <optional>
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

// A 24-in-32 container maps to signed_32_le because each stored sample still occupies four bytes.
[[nodiscard]] std::optional<media::PcmSampleFormat> sample_format_for(const MixFormat& format) {
  if (format.encoding == SampleEncoding::ieee_float && format.bits_per_sample == 32) {
    return media::PcmSampleFormat::float_32_le;
  }
  if (format.encoding == SampleEncoding::pcm_integer) {
    switch (format.bits_per_sample) {
      case 16:
        return media::PcmSampleFormat::signed_16_le;
      case 24:
        return media::PcmSampleFormat::signed_24_le;
      case 32:
        return media::PcmSampleFormat::signed_32_le;
      default:
        return std::nullopt;
    }
  }
  return std::nullopt;
}

[[nodiscard]] std::chrono::nanoseconds qpc_hundred_nanoseconds(const UINT64 value) {
  constexpr auto maximum = static_cast<UINT64>(std::numeric_limits<std::int64_t>::max());
  if (value > maximum / 100) {
    return std::chrono::nanoseconds::max();
  }
  return std::chrono::nanoseconds(static_cast<std::int64_t>(value * 100));
}

[[nodiscard]] bool is_process_mode(const PcmCaptureMode mode) {
  return mode == PcmCaptureMode::process_include || mode == PcmCaptureMode::process_exclude;
}

// Application Loopback does not expose a mix format, so the caller states the format it wants. This
// matches the export format, which keeps the mixdown path conversion-free for process tracks.
[[nodiscard]] WAVEFORMATEX process_loopback_format() {
  WAVEFORMATEX format{};
  format.wFormatTag = WAVE_FORMAT_PCM;
  format.nChannels = 2;
  format.nSamplesPerSec = 48'000;
  format.wBitsPerSample = 16;
  format.nBlockAlign = static_cast<WORD>(format.nChannels * format.wBitsPerSample / 8);
  format.nAvgBytesPerSec = format.nSamplesPerSec * format.nBlockAlign;
  format.cbSize = 0;
  return format;
}

// Receives the result of ActivateAudioInterfaceAsync, which completes on a system thread.
class ActivateCompletion final
    : public Microsoft::WRL::RuntimeClass<
          Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
          Microsoft::WRL::FtmBase, IActivateAudioInterfaceCompletionHandler> {
 public:
  ActivateCompletion() : completed_(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}
  ~ActivateCompletion() override {
    if (completed_ != nullptr) {
      CloseHandle(completed_);
    }
  }

  [[nodiscard]] HANDLE event() const {
    return completed_;
  }

  HRESULT STDMETHODCALLTYPE
  ActivateCompleted(IActivateAudioInterfaceAsyncOperation* operation) override {
    HRESULT activation_result = E_UNEXPECTED;
    ComPtr<IUnknown> activated;
    HRESULT result = operation->GetActivateResult(&activation_result, &activated);
    if (SUCCEEDED(result)) {
      result = activation_result;
    }
    {
      std::lock_guard lock(mutex_);
      result_ = result;
      activated_ = std::move(activated);
    }
    SetEvent(completed_);
    return S_OK;
  }

  [[nodiscard]] HRESULT audio_client(ComPtr<IAudioClient>& client) const {
    std::lock_guard lock(mutex_);
    if (FAILED(result_)) {
      return result_;
    }
    if (!activated_) {
      return E_UNEXPECTED;
    }
    return activated_.As(&client);
  }

 private:
  HANDLE completed_{};
  mutable std::mutex mutex_;
  HRESULT result_{E_PENDING};
  ComPtr<IUnknown> activated_;
};

[[nodiscard]] bool device_was_invalidated(const HRESULT result) {
  return result == AUDCLNT_E_DEVICE_INVALIDATED || result == AUDCLNT_E_RESOURCES_INVALIDATED ||
         result == AUDCLNT_E_SERVICE_NOT_RUNNING;
}

}  // namespace

class PcmCaptureSession::Impl final {
 public:
  explicit Impl(PcmCaptureConfig config) : config_(std::move(config)) {}

  ~Impl() {
    stop();
  }

  PcmCaptureStartResult start() {
    stop();

    std::unique_lock lock(mutex_);
    stop_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (stop_event_ == nullptr) {
      return PcmCaptureStartResult{
          .error = "Could not create the PCM capture stop event.",
      };
    }

    start_result_ = {};
    statistics_ = {};
    packets_.clear();
    buffered_bytes_ = 0;
    starting_ = true;
    worker_ = std::thread([this] { capture_main(); });
    state_changed_.wait(lock, [this] { return !starting_; });
    const PcmCaptureStartResult result = start_result_;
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

  [[nodiscard]] std::vector<PcmCapturedPacket> take_packets() {
    std::lock_guard lock(mutex_);
    std::vector<PcmCapturedPacket> taken = std::move(packets_);
    packets_.clear();
    buffered_bytes_ = 0;
    return taken;
  }

  [[nodiscard]] PcmCaptureStatistics statistics() const {
    std::lock_guard lock(mutex_);
    return statistics_;
  }

 private:
  void close_stop_event() {
    std::lock_guard lock(mutex_);
    if (stop_event_ != nullptr) {
      CloseHandle(stop_event_);
      stop_event_ = nullptr;
    }
  }

  void signal_start(PcmCaptureStartResult result) {
    {
      std::lock_guard lock(mutex_);
      start_result_ = std::move(result);
      running_ = start_result_.started;
      starting_ = false;
    }
    state_changed_.notify_all();
  }

  void fail_before_start(const std::string& message) {
    signal_start(PcmCaptureStartResult{.error = message});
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
      const EDataFlow flow = config_.mode == PcmCaptureMode::render_loopback ? eRender : eCapture;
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

  bool drain_packets(IAudioCaptureClient* capture, const std::size_t frame_bytes) {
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

      const bool silent = (flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0;
      const bool discontinuity = (flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) != 0;
      const bool timestamp_error = (flags & AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR) != 0;
      PcmCapturedPacket packet{
          .monotonic_timestamp = qpc_hundred_nanoseconds(qpc_position),
          .frame_count = frame_count,
          .silent = silent,
          .discontinuity = discontinuity,
          .timestamp_error = timestamp_error,
      };
      const std::size_t packet_bytes = static_cast<std::size_t>(frame_count) * frame_bytes;
      // A silent buffer may contain stale data, so the packet is delivered as explicit zeros.
      packet.samples.resize(packet_bytes);
      if (!silent && samples != nullptr && packet_bytes != 0) {
        std::memcpy(packet.samples.data(), samples, packet_bytes);
      }

      const HRESULT release_result = capture->ReleaseBuffer(frame_count);
      if (FAILED(release_result)) {
        return record_runtime_error(release_result, "Releasing an audio packet");
      }

      if (frame_count != 0) {
        std::lock_guard lock(mutex_);
        ++statistics_.packet_count;
        statistics_.frame_count += frame_count;
        if (silent) {
          ++statistics_.silent_packet_count;
        }
        if (discontinuity) {
          ++statistics_.discontinuity_count;
        }
        if (buffered_bytes_ + packet_bytes > config_.maximum_buffered_bytes) {
          ++statistics_.dropped_packet_count;
        } else {
          buffered_bytes_ += packet_bytes;
          packets_.push_back(std::move(packet));
        }
      }
    }
  }

  // Activates Application Loopback for the configured process tree and returns its audio client.
  [[nodiscard]] ComPtr<IAudioClient> activate_process_loopback(std::string& error) const {
    ComPtr<IAudioClient> client;
    if (config_.target_process_id == 0) {
      error = "Process audio capture requires a target process ID.";
      return client;
    }
    const auto completion = Microsoft::WRL::Make<ActivateCompletion>();
    if (!completion || completion->event() == nullptr) {
      error = "Could not create the Application Loopback completion event.";
      return client;
    }

    AUDIOCLIENT_ACTIVATION_PARAMS activation{};
    activation.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
    activation.ProcessLoopbackParams.TargetProcessId = config_.target_process_id;
    activation.ProcessLoopbackParams.ProcessLoopbackMode =
        config_.mode == PcmCaptureMode::process_include
            ? PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE
            : PROCESS_LOOPBACK_MODE_EXCLUDE_TARGET_PROCESS_TREE;
    PROPVARIANT parameters{};
    parameters.vt = VT_BLOB;
    parameters.blob.cbSize = sizeof(activation);
    parameters.blob.pBlobData = reinterpret_cast<BYTE*>(&activation);

    ComPtr<IActivateAudioInterfaceAsyncOperation> operation;
    HRESULT result =
        ActivateAudioInterfaceAsync(VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK, __uuidof(IAudioClient),
                                    &parameters, completion.Get(), &operation);
    if (FAILED(result)) {
      error = "Starting Application Loopback activation failed (" + format_hresult(result) + ").";
      return client;
    }
    if (WaitForSingleObject(completion->event(), 5'000) != WAIT_OBJECT_0) {
      error = "Application Loopback activation timed out.";
      return client;
    }
    result = completion->audio_client(client);
    if (FAILED(result)) {
      error = "Application Loopback activation failed (" + format_hresult(result) + ").";
      client.Reset();
    }
    return client;
  }

  void capture_main() {
    ComApartment apartment;
    if (!apartment.available()) {
      fail_before_start("COM initialization failed in the PCM capture thread.");
      return;
    }

    ComPtr<IAudioClient> client;
    UniqueWaveFormat format;
    WAVEFORMATEX process_format{};
    HRESULT result = S_OK;

    if (is_process_mode(config_.mode)) {
      std::string activation_error;
      client = activate_process_loopback(activation_error);
      if (!client) {
        fail_before_start(activation_error);
        return;
      }
      process_format = process_loopback_format();
    } else {
      ComPtr<IMMDeviceEnumerator> enumerator;
      result = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                IID_PPV_ARGS(&enumerator));
      if (FAILED(result)) {
        fail_before_start("Could not create the Windows audio enumerator (" +
                          format_hresult(result) + ").");
        return;
      }

      std::string selection_error;
      ComPtr<IMMDevice> device = select_device(enumerator.Get(), selection_error);
      if (!device) {
        fail_before_start(selection_error);
        return;
      }

      result = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client);
      if (FAILED(result)) {
        fail_before_start("Could not activate WASAPI for this endpoint (" + format_hresult(result) +
                          ").");
        return;
      }

      WAVEFORMATEX* allocated_format = nullptr;
      result = client->GetMixFormat(&allocated_format);
      format.reset(allocated_format);
      if (FAILED(result) || format == nullptr) {
        fail_before_start("Could not read the endpoint mix format (" + format_hresult(result) +
                          ").");
        return;
      }
    }

    // Application Loopback has no mix format, so the requested format describes the stream.
    const WAVEFORMATEX* active_format = format != nullptr ? format.get() : &process_format;
    const MixFormat public_format = convert_mix_format(*active_format);
    const std::optional<media::PcmSampleFormat> sample_format = sample_format_for(public_format);
    if (!sample_format) {
      fail_before_start("The endpoint mix format is not a supported PCM sample format.");
      return;
    }
    const std::size_t frame_bytes = active_format->nBlockAlign;
    if (frame_bytes !=
        media::pcm_bytes_per_sample(*sample_format) * public_format.channel_count) {
      fail_before_start("The endpoint block alignment contradicts its declared sample format.");
      return;
    }

    // The Application Loopback virtual device accepts only the loopback and event flags; NOPERSIST
    // is an endpoint-session concept and is rejected there.
    DWORD stream_flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK;
    if (is_process_mode(config_.mode)) {
      stream_flags |= AUDCLNT_STREAMFLAGS_LOOPBACK;
    } else {
      stream_flags |= AUDCLNT_STREAMFLAGS_NOPERSIST;
      if (config_.mode == PcmCaptureMode::render_loopback) {
        stream_flags |= AUDCLNT_STREAMFLAGS_LOOPBACK;
      }
    }
    constexpr REFERENCE_TIME requested_buffer_duration = 10'000'000;
    result = client->Initialize(AUDCLNT_SHAREMODE_SHARED, stream_flags, requested_buffer_duration,
                                0, active_format, nullptr);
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
    signal_start(PcmCaptureStartResult{
        .started = true,
        .mix_format = public_format,
        .sample_format = *sample_format,
    });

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
          keep_running = drain_packets(capture.Get(), frame_bytes);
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

  PcmCaptureConfig config_;
  mutable std::mutex mutex_;
  std::condition_variable state_changed_;
  std::thread worker_;
  HANDLE stop_event_{};
  bool starting_{};
  bool running_{};
  PcmCaptureStartResult start_result_;
  PcmCaptureStatistics statistics_;
  std::vector<PcmCapturedPacket> packets_;
  std::size_t buffered_bytes_{};
};

PcmCaptureSession::PcmCaptureSession(PcmCaptureConfig config)
    : impl_(std::make_unique<Impl>(std::move(config))) {}

PcmCaptureSession::~PcmCaptureSession() = default;

PcmCaptureStartResult PcmCaptureSession::start() {
  return impl_->start();
}

void PcmCaptureSession::stop() {
  impl_->stop();
}

bool PcmCaptureSession::running() const {
  return impl_->running();
}

std::vector<PcmCapturedPacket> PcmCaptureSession::take_packets() {
  return impl_->take_packets();
}

PcmCaptureStatistics PcmCaptureSession::statistics() const {
  return impl_->statistics();
}

}  // namespace naddle::audio
