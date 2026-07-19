#include <Windows.h>
#include <codecapi.h>
#include <d3d10_1.h>
#include <d3d11.h>
#include <dxgi1_6.h>
#include <icodecapi.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <limits>
#include <mutex>
#include <naddle/encoding/hardware_h264_sample.hpp>
#include <new>
#include <sstream>
#include <string_view>
#include <utility>

namespace naddle::encoding {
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
  [[nodiscard]] bool available() const noexcept {
    return SUCCEEDED(result_) || result_ == RPC_E_CHANGED_MODE;
  }
  [[nodiscard]] HRESULT result() const noexcept {
    return result_;
  }

 private:
  HRESULT result_;
};

class MediaFoundationSession final {
 public:
  MediaFoundationSession() : result_(MFStartup(MF_VERSION, MFSTARTUP_FULL)) {}
  ~MediaFoundationSession() {
    if (SUCCEEDED(result_)) {
      MFShutdown();
    }
  }
  [[nodiscard]] bool available() const noexcept {
    return SUCCEEDED(result_);
  }
  [[nodiscard]] HRESULT result() const noexcept {
    return result_;
  }

 private:
  HRESULT result_;
};

class EventWaiter final : public IMFAsyncCallback {
 public:
  HRESULT STDMETHODCALLTYPE QueryInterface(const IID& interface_id, void** object) override {
    if (object == nullptr) {
      return E_POINTER;
    }
    if (interface_id == IID_IUnknown || interface_id == __uuidof(IMFAsyncCallback)) {
      *object = static_cast<IMFAsyncCallback*>(this);
      AddRef();
      return S_OK;
    }
    *object = nullptr;
    return E_NOINTERFACE;
  }

  ULONG STDMETHODCALLTYPE AddRef() override {
    return references_.fetch_add(1) + 1;
  }

  ULONG STDMETHODCALLTYPE Release() override {
    const ULONG remaining = references_.fetch_sub(1) - 1;
    if (remaining == 0) {
      delete this;
    }
    return remaining;
  }

  HRESULT STDMETHODCALLTYPE GetParameters(DWORD*, DWORD*) override {
    return E_NOTIMPL;
  }

  HRESULT STDMETHODCALLTYPE Invoke(IMFAsyncResult* result) override {
    {
      std::scoped_lock lock(mutex_);
      result_ = result;
      completed_ = true;
    }
    condition_.notify_one();
    return S_OK;
  }

  [[nodiscard]] bool wait(const std::chrono::milliseconds timeout, ComPtr<IMFAsyncResult>& result) {
    std::unique_lock lock(mutex_);
    if (!condition_.wait_for(lock, timeout, [this] { return completed_; })) {
      return false;
    }
    result = result_;
    return true;
  }

 private:
  ~EventWaiter() = default;

  std::atomic<ULONG> references_{1};
  std::mutex mutex_;
  std::condition_variable condition_;
  ComPtr<IMFAsyncResult> result_;
  bool completed_{};
};

struct AdapterRecord {
  ComPtr<IDXGIAdapter1> adapter;
  LUID luid{};
  std::uint64_t luid_value{};
  std::string name;
};

struct EncodeAttempt {
  HardwareSampleStatus status{HardwareSampleStatus::EncodeFailed};
  std::string detail;
  std::vector<std::byte> annex_b;
  std::uint32_t submitted_frames{};
  std::uint32_t output_samples{};
};

class ActivatedTransform final {
 public:
  explicit ActivatedTransform(IMFActivate& activation) : activation_(activation) {}
  ~ActivatedTransform() {
    if (transform_ != nullptr) {
      ComPtr<IMFShutdown> shutdown;
      if (SUCCEEDED(transform_.As(&shutdown))) {
        static_cast<void>(shutdown->Shutdown());
      }
      transform_.Reset();
    }
    static_cast<void>(activation_.ShutdownObject());
  }

  [[nodiscard]] HRESULT activate() {
    return activation_.ActivateObject(IID_PPV_ARGS(&transform_));
  }
  [[nodiscard]] IMFTransform* get() const noexcept {
    return transform_.Get();
  }

 private:
  IMFActivate& activation_;
  ComPtr<IMFTransform> transform_;
};

[[nodiscard]] std::string hresult_text(const HRESULT result) {
  std::ostringstream output;
  output << "HRESULT 0x" << std::hex << std::uppercase << std::setfill('0') << std::setw(8)
         << static_cast<std::uint32_t>(result);
  return output.str();
}

[[nodiscard]] std::string wide_to_utf8(const std::wstring_view text) {
  if (text.empty()) {
    return {};
  }
  if (text.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
    return "<name too long>";
  }
  const auto input_size = static_cast<int>(text.size());
  const int output_size =
      WideCharToMultiByte(CP_UTF8, 0, text.data(), input_size, nullptr, 0, nullptr, nullptr);
  if (output_size <= 0) {
    return "<unavailable>";
  }
  std::string output(static_cast<std::size_t>(output_size), '\0');
  const int converted = WideCharToMultiByte(CP_UTF8, 0, text.data(), input_size, output.data(),
                                            output_size, nullptr, nullptr);
  return converted == output_size ? output : std::string("<unavailable>");
}

[[nodiscard]] std::string activation_name(IMFActivate& activation) {
  wchar_t* allocated = nullptr;
  UINT32 length = 0;
  if (FAILED(activation.GetAllocatedString(MFT_FRIENDLY_NAME_Attribute, &allocated, &length))) {
    return "Unnamed hardware H.264 encoder";
  }
  const std::string result = wide_to_utf8(std::wstring_view(allocated, length));
  CoTaskMemFree(allocated);
  return result;
}

[[nodiscard]] std::vector<AdapterRecord> enumerate_adapters(std::string& error) {
  std::vector<AdapterRecord> adapters;
  ComPtr<IDXGIFactory1> factory;
  HRESULT result = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
  if (FAILED(result)) {
    error = "DXGI adapter enumeration failed: " + hresult_text(result);
    return adapters;
  }

  for (UINT index = 0;; ++index) {
    ComPtr<IDXGIAdapter1> adapter;
    result = factory->EnumAdapters1(index, &adapter);
    if (result == DXGI_ERROR_NOT_FOUND) {
      break;
    }
    if (FAILED(result)) {
      error = "DXGI stopped enumerating adapters: " + hresult_text(result);
      break;
    }
    DXGI_ADAPTER_DESC1 description{};
    if (FAILED(adapter->GetDesc1(&description)) ||
        (description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0) {
      continue;
    }
    adapters.push_back({
        .adapter = std::move(adapter),
        .luid = description.AdapterLuid,
        .luid_value = std::bit_cast<std::uint64_t>(description.AdapterLuid),
        .name = wide_to_utf8(description.Description),
    });
  }
  return adapters;
}

[[nodiscard]] HRESULT set_codec_uint32(ICodecAPI& codec, const GUID& property,
                                       const std::uint32_t value) {
  VARIANT setting{};
  setting.vt = VT_UI4;
  setting.ulVal = value;
  return codec.SetValue(&property, &setting);
}

[[nodiscard]] HRESULT set_codec_bool(ICodecAPI& codec, const GUID& property, const bool value) {
  VARIANT setting{};
  setting.vt = VT_BOOL;
  setting.boolVal = value ? VARIANT_TRUE : VARIANT_FALSE;
  return codec.SetValue(&property, &setting);
}

[[nodiscard]] HRESULT set_common_type(IMFMediaType& type,
                                      const HardwareH264SampleOptions& options) {
  HRESULT result = MFSetAttributeSize(&type, MF_MT_FRAME_SIZE, options.width, options.height);
  if (SUCCEEDED(result)) {
    result = MFSetAttributeRatio(&type, MF_MT_FRAME_RATE, options.frames_per_second, 1);
  }
  if (SUCCEEDED(result)) {
    result = MFSetAttributeRatio(&type, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
  }
  if (SUCCEEDED(result)) {
    result = type.SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
  }
  return result;
}

[[nodiscard]] HRESULT configure_transform(IMFTransform& transform,
                                          const HardwareH264SampleOptions& options) {
  ComPtr<ICodecAPI> codec;
  HRESULT result = transform.QueryInterface(IID_PPV_ARGS(&codec));
  if (FAILED(result)) {
    return result;
  }
  result = set_codec_uint32(*codec.Get(), CODECAPI_AVEncCommonRateControlMode,
                            eAVEncCommonRateControlMode_UnconstrainedVBR);
  if (SUCCEEDED(result)) {
    result = set_codec_uint32(*codec.Get(), CODECAPI_AVEncCommonMeanBitRate, options.bitrate);
  }
  if (SUCCEEDED(result) && options.low_latency) {
    result = set_codec_bool(*codec.Get(), CODECAPI_AVLowLatencyMode, true);
  }
  if (FAILED(result)) {
    return result;
  }

  ComPtr<IMFMediaType> output;
  result = MFCreateMediaType(&output);
  if (SUCCEEDED(result)) {
    result = output->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
  }
  if (SUCCEEDED(result)) {
    result = output->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
  }
  if (SUCCEEDED(result)) {
    result = set_common_type(*output.Get(), options);
  }
  if (SUCCEEDED(result)) {
    result = output->SetUINT32(MF_MT_AVG_BITRATE, options.bitrate);
  }
  if (SUCCEEDED(result)) {
    result = transform.SetOutputType(0, output.Get(), 0);
  }
  if (FAILED(result)) {
    return result;
  }

  ComPtr<IMFMediaType> input;
  result = MFCreateMediaType(&input);
  if (SUCCEEDED(result)) {
    result = input->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
  }
  if (SUCCEEDED(result)) {
    result = input->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
  }
  if (SUCCEEDED(result)) {
    result = set_common_type(*input.Get(), options);
  }
  if (SUCCEEDED(result)) {
    result = input->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES, TRUE);
  }
  if (SUCCEEDED(result)) {
    const auto sample_size = options.width * options.height * 3U / 2U;
    result = input->SetUINT32(MF_MT_SAMPLE_SIZE, sample_size);
  }
  if (SUCCEEDED(result)) {
    result = input->SetUINT32(MF_MT_DEFAULT_STRIDE, options.width);
  }
  if (SUCCEEDED(result)) {
    result = input->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
  }
  if (SUCCEEDED(result)) {
    result = input->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
  }
  if (SUCCEEDED(result)) {
    result = transform.SetInputType(0, input.Get(), 0);
  }
  return result;
}

[[nodiscard]] HRESULT make_gpu_sample(ID3D11Device& device,
                                      const HardwareH264SampleOptions& options,
                                      const std::uint32_t frame_index, IMFSample** sample) {
  if (sample == nullptr) {
    return E_POINTER;
  }
  *sample = nullptr;

  const auto y_size = static_cast<std::size_t>(options.width) * options.height;
  std::vector<std::uint8_t> pixels(y_size + y_size / 2U);
  for (std::uint32_t row = 0; row < options.height; ++row) {
    for (std::uint32_t column = 0; column < options.width; ++column) {
      const auto position = static_cast<std::size_t>(row) * options.width + column;
      pixels[position] =
          static_cast<std::uint8_t>(16U + ((column + row + frame_index * 5U) % 220U));
    }
  }
  for (std::uint32_t row = 0; row < options.height / 2U; ++row) {
    for (std::uint32_t column = 0; column < options.width; column += 2U) {
      const auto position = y_size + static_cast<std::size_t>(row) * options.width + column;
      pixels[position] = static_cast<std::uint8_t>(96U + (frame_index % 32U));
      pixels[position + 1] = static_cast<std::uint8_t>(160U - (frame_index % 32U));
    }
  }

  D3D11_TEXTURE2D_DESC description{};
  description.Width = options.width;
  description.Height = options.height;
  description.MipLevels = 1;
  description.ArraySize = 1;
  description.Format = DXGI_FORMAT_NV12;
  description.SampleDesc.Count = 1;
  description.Usage = D3D11_USAGE_DEFAULT;
  // Hardware encoder MFTs consume the DXGI surface through their device manager. Keeping the
  // surface unbound avoids imposing render/decode capabilities that some video drivers reject.
  description.BindFlags = 0;
  D3D11_SUBRESOURCE_DATA initial{
      .pSysMem = pixels.data(),
      .SysMemPitch = options.width,
      .SysMemSlicePitch = static_cast<UINT>(pixels.size()),
  };

  ComPtr<ID3D11Texture2D> texture;
  HRESULT result = device.CreateTexture2D(&description, &initial, &texture);
  ComPtr<IMFMediaBuffer> buffer;
  if (SUCCEEDED(result)) {
    result = MFCreateDXGISurfaceBuffer(__uuidof(ID3D11Texture2D), texture.Get(), 0, FALSE, &buffer);
  }
  ComPtr<IMFSample> created;
  if (SUCCEEDED(result)) {
    result = MFCreateSample(&created);
  }
  if (SUCCEEDED(result)) {
    result = created->AddBuffer(buffer.Get());
  }

  constexpr LONGLONG units_per_second = 10'000'000;
  const LONGLONG duration = units_per_second / options.frames_per_second;
  if (SUCCEEDED(result)) {
    result = created->SetSampleTime(static_cast<LONGLONG>(frame_index) * duration);
  }
  if (SUCCEEDED(result)) {
    result = created->SetSampleDuration(duration);
  }
  if (SUCCEEDED(result) && frame_index == 0) {
    result = created->SetUINT32(MFSampleExtension_Discontinuity, TRUE);
  }
  if (SUCCEEDED(result)) {
    *sample = created.Detach();
  }
  return result;
}

[[nodiscard]] HRESULT wait_for_event(IMFMediaEventGenerator& generator,
                                     const std::chrono::milliseconds timeout, IMFMediaEvent** event,
                                     bool& timed_out) {
  timed_out = false;
  if (event == nullptr) {
    return E_POINTER;
  }
  *event = nullptr;

  ComPtr<EventWaiter> waiter;
  waiter.Attach(new (std::nothrow) EventWaiter());
  if (waiter == nullptr) {
    return E_OUTOFMEMORY;
  }
  HRESULT result = generator.BeginGetEvent(waiter.Get(), nullptr);
  if (FAILED(result)) {
    return result;
  }

  ComPtr<IMFAsyncResult> async_result;
  if (!waiter->wait(timeout, async_result)) {
    timed_out = true;
    return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
  }
  return generator.EndGetEvent(async_result.Get(), event);
}

[[nodiscard]] HRESULT output_sample_bytes(IMFSample& sample, std::vector<std::byte>& bytes) {
  ComPtr<IMFMediaBuffer> contiguous;
  HRESULT result = sample.ConvertToContiguousBuffer(&contiguous);
  BYTE* data = nullptr;
  DWORD current_length = 0;
  if (SUCCEEDED(result)) {
    result = contiguous->Lock(&data, nullptr, &current_length);
  }
  if (FAILED(result)) {
    return result;
  }

  const std::span<const std::byte> encoded(reinterpret_cast<const std::byte*>(data),
                                           current_length);
  const auto normalized = normalize_h264_sample_to_annex_b(encoded);
  static_cast<void>(contiguous->Unlock());
  if (!normalized.has_value()) {
    return MF_E_INVALID_STREAM_DATA;
  }
  bytes.insert(bytes.end(), normalized->begin(), normalized->end());
  return S_OK;
}

[[nodiscard]] HRESULT append_sequence_header(IMFTransform& transform,
                                             std::vector<std::byte>& bytes) {
  ComPtr<IMFMediaType> output_type;
  HRESULT result = transform.GetOutputCurrentType(0, &output_type);
  if (FAILED(result)) {
    return result;
  }
  UINT32 size = 0;
  result = output_type->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER, &size);
  if (result == MF_E_ATTRIBUTENOTFOUND || size == 0) {
    return S_OK;
  }
  if (FAILED(result)) {
    return result;
  }

  std::vector<std::byte> header(size);
  UINT32 written = 0;
  result = output_type->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER, reinterpret_cast<UINT8*>(header.data()),
                                size, &written);
  if (FAILED(result)) {
    return result;
  }
  header.resize(written);
  const auto normalized = normalize_h264_sequence_header_to_annex_b(header);
  if (!normalized.has_value()) {
    return MF_E_INVALID_STREAM_DATA;
  }
  bytes.insert(bytes.end(), normalized->begin(), normalized->end());
  return S_OK;
}

[[nodiscard]] HRESULT renegotiate_output(IMFTransform& transform, const DWORD output_stream) {
  for (DWORD index = 0;; ++index) {
    ComPtr<IMFMediaType> type;
    const HRESULT result = transform.GetOutputAvailableType(output_stream, index, &type);
    if (result == MF_E_NO_MORE_TYPES) {
      return MF_E_INVALIDMEDIATYPE;
    }
    if (FAILED(result)) {
      return result;
    }
    GUID subtype{};
    if (SUCCEEDED(type->GetGUID(MF_MT_SUBTYPE, &subtype)) && subtype == MFVideoFormat_H264) {
      const HRESULT set_result = transform.SetOutputType(output_stream, type.Get(), 0);
      if (SUCCEEDED(set_result)) {
        return set_result;
      }
    }
  }
}

[[nodiscard]] HRESULT pull_output(IMFTransform& transform, const DWORD output_stream,
                                  const MFT_OUTPUT_STREAM_INFO& stream_info,
                                  std::vector<std::byte>& bytes, bool& stream_changed,
                                  bool& produced_sample) {
  stream_changed = false;
  produced_sample = false;
  ComPtr<IMFSample> caller_sample;
  if ((stream_info.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES) == 0) {
    HRESULT result = MFCreateSample(&caller_sample);
    ComPtr<IMFMediaBuffer> buffer;
    const DWORD buffer_size = std::max<DWORD>(stream_info.cbSize, 4U * 1024U * 1024U);
    if (SUCCEEDED(result)) {
      result = MFCreateMemoryBuffer(buffer_size, &buffer);
    }
    if (SUCCEEDED(result)) {
      result = caller_sample->AddBuffer(buffer.Get());
    }
    if (FAILED(result)) {
      return result;
    }
  }

  MFT_OUTPUT_DATA_BUFFER output{
      .dwStreamID = output_stream,
      .pSample = caller_sample.Get(),
      .dwStatus = 0,
      .pEvents = nullptr,
  };
  DWORD process_status = 0;
  const HRESULT result = transform.ProcessOutput(0, 1, &output, &process_status);
  if (output.pEvents != nullptr) {
    output.pEvents->Release();
  }
  if (result == MF_E_TRANSFORM_STREAM_CHANGE ||
      (output.dwStatus & MFT_OUTPUT_DATA_BUFFER_FORMAT_CHANGE) != 0) {
    if (output.pSample != nullptr && output.pSample != caller_sample.Get()) {
      output.pSample->Release();
    }
    stream_changed = true;
    return S_OK;
  }
  if (FAILED(result)) {
    if (output.pSample != nullptr && output.pSample != caller_sample.Get()) {
      output.pSample->Release();
    }
    return result;
  }

  ComPtr<IMFSample> provided;
  IMFSample* sample = caller_sample.Get();
  if (output.pSample != nullptr && output.pSample != caller_sample.Get()) {
    provided.Attach(output.pSample);
    sample = provided.Get();
  }
  if (sample == nullptr) {
    return MF_E_TRANSFORM_NEED_MORE_INPUT;
  }
  const HRESULT byte_result = output_sample_bytes(*sample, bytes);
  produced_sample = SUCCEEDED(byte_result);
  return byte_result;
}

[[nodiscard]] EncodeAttempt run_transform(IMFActivate& activation, const AdapterRecord& adapter,
                                          const HardwareH264SampleOptions& options) {
  EncodeAttempt attempt;
  ActivatedTransform activated(activation);
  HRESULT result = activated.activate();
  if (FAILED(result)) {
    attempt.status = HardwareSampleStatus::UnsupportedConfiguration;
    attempt.detail = "Encoder activation failed: " + hresult_text(result);
    return attempt;
  }
  IMFTransform* transform = activated.get();

  ComPtr<IMFAttributes> attributes;
  result = transform->GetAttributes(&attributes);
  if (SUCCEEDED(result)) {
    result = attributes->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE);
  }
  if (FAILED(result)) {
    attempt.status = HardwareSampleStatus::UnsupportedConfiguration;
    attempt.detail = "The hardware MFT could not be unlocked: " + hresult_text(result);
    return attempt;
  }

  ComPtr<ID3D11Device> device;
  D3D_FEATURE_LEVEL feature_level{};
  result = D3D11CreateDevice(adapter.adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                             D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                             nullptr, 0, D3D11_SDK_VERSION, &device, &feature_level, nullptr);
  if (FAILED(result)) {
    attempt.detail = "D3D11 video device creation failed: " + hresult_text(result);
    return attempt;
  }
  ComPtr<ID3D10Multithread> multithread;
  if (SUCCEEDED(device.As(&multithread))) {
    multithread->SetMultithreadProtected(TRUE);
  }

  ComPtr<IMFDXGIDeviceManager> device_manager;
  UINT reset_token = 0;
  result = MFCreateDXGIDeviceManager(&reset_token, &device_manager);
  if (SUCCEEDED(result)) {
    result = device_manager->ResetDevice(device.Get(), reset_token);
  }
  if (SUCCEEDED(result)) {
    result = transform->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER,
                                       reinterpret_cast<ULONG_PTR>(device_manager.Get()));
  }
  if (FAILED(result)) {
    attempt.status = HardwareSampleStatus::UnsupportedConfiguration;
    attempt.detail = "The MFT rejected its adapter's DXGI device manager: " + hresult_text(result);
    return attempt;
  }

  result = configure_transform(*transform, options);
  if (FAILED(result)) {
    attempt.status = HardwareSampleStatus::UnsupportedConfiguration;
    attempt.detail =
        "The MFT rejected the requested H.264/NV12 configuration: " + hresult_text(result);
    return attempt;
  }

  ComPtr<IMFMediaEventGenerator> events;
  result = transform->QueryInterface(IID_PPV_ARGS(&events));
  if (FAILED(result)) {
    attempt.status = HardwareSampleStatus::UnsupportedConfiguration;
    attempt.detail = "The hardware MFT is not asynchronous: " + hresult_text(result);
    return attempt;
  }

  DWORD input_stream = 0;
  DWORD output_stream = 0;
  const HRESULT stream_ids = transform->GetStreamIDs(1, &input_stream, 1, &output_stream);
  if (FAILED(stream_ids) && stream_ids != E_NOTIMPL) {
    attempt.detail = "Encoder stream ID discovery failed: " + hresult_text(stream_ids);
    return attempt;
  }
  MFT_OUTPUT_STREAM_INFO output_info{};
  result = transform->GetOutputStreamInfo(output_stream, &output_info);
  if (FAILED(result)) {
    attempt.detail = "Encoder output stream information failed: " + hresult_text(result);
    return attempt;
  }

  result = transform->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
  if (SUCCEEDED(result)) {
    result = transform->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
  }
  if (FAILED(result)) {
    attempt.detail = "Encoder streaming start failed: " + hresult_text(result);
    return attempt;
  }

  bool drain_sent = false;
  bool drain_complete = false;
  bool header_appended = false;
  const std::uint64_t maximum_events =
      static_cast<std::uint64_t>(options.frame_count) * 12ULL + 128;
  for (std::uint64_t event_index = 0; event_index < maximum_events && !drain_complete;
       ++event_index) {
    ComPtr<IMFMediaEvent> event;
    bool timed_out = false;
    result = wait_for_event(*events.Get(), options.event_timeout, &event, timed_out);
    if (timed_out) {
      attempt.status = HardwareSampleStatus::TimedOut;
      attempt.detail = "Timed out waiting for an asynchronous encoder event.";
      return attempt;
    }
    if (FAILED(result)) {
      attempt.detail = "Waiting for an encoder event failed: " + hresult_text(result);
      return attempt;
    }

    HRESULT event_status = S_OK;
    MediaEventType event_type = MEUnknown;
    if (FAILED(event->GetStatus(&event_status)) || FAILED(event_status) ||
        FAILED(event->GetType(&event_type))) {
      attempt.detail =
          "The asynchronous encoder reported a failed event: " + hresult_text(event_status);
      return attempt;
    }

    if (event_type == METransformNeedInput) {
      if (attempt.submitted_frames >= options.frame_count || drain_sent) {
        continue;
      }
      UINT32 requested_stream = input_stream;
      static_cast<void>(event->GetUINT32(MF_EVENT_MFT_INPUT_STREAM_ID, &requested_stream));
      ComPtr<IMFSample> sample;
      result = make_gpu_sample(*device.Get(), options, attempt.submitted_frames, &sample);
      if (SUCCEEDED(result)) {
        result = transform->ProcessInput(requested_stream, sample.Get(), 0);
      }
      if (FAILED(result)) {
        attempt.detail = "Submitting a GPU NV12 frame failed: " + hresult_text(result);
        return attempt;
      }
      ++attempt.submitted_frames;

      if (attempt.submitted_frames == options.frame_count) {
        result = transform->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, input_stream);
        if (SUCCEEDED(result)) {
          result = transform->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
        }
        if (FAILED(result)) {
          attempt.detail =
              "Starting the asynchronous encoder drain failed: " + hresult_text(result);
          return attempt;
        }
        drain_sent = true;
      }
    } else if (event_type == METransformHaveOutput) {
      bool stream_changed = false;
      bool produced_sample = false;
      result = pull_output(*transform, output_stream, output_info, attempt.annex_b, stream_changed,
                           produced_sample);
      if (stream_changed) {
        result = renegotiate_output(*transform, output_stream);
        if (SUCCEEDED(result)) {
          result = transform->GetOutputStreamInfo(output_stream, &output_info);
        }
      }
      if (FAILED(result)) {
        attempt.detail = "Retrieving asynchronous H.264 output failed: " + hresult_text(result);
        return attempt;
      }
      if (produced_sample) {
        ++attempt.output_samples;
        if (!header_appended) {
          std::vector<std::byte> header;
          if (SUCCEEDED(append_sequence_header(*transform, header)) && !header.empty()) {
            header.insert(header.end(), attempt.annex_b.begin(), attempt.annex_b.end());
            attempt.annex_b = std::move(header);
          }
          header_appended = true;
        }
      }
    } else if (event_type == METransformDrainComplete) {
      drain_complete = true;
    } else if (event_type == MEError) {
      attempt.detail = "The asynchronous hardware encoder emitted MEError.";
      return attempt;
    }
  }

  static_cast<void>(transform->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0));
  if (!drain_complete) {
    attempt.status = HardwareSampleStatus::TimedOut;
    attempt.detail = "The hardware encoder did not complete its bounded drain sequence.";
    return attempt;
  }
  if (attempt.submitted_frames != options.frame_count || attempt.output_samples == 0 ||
      attempt.annex_b.empty()) {
    attempt.detail = "The encoder drained without producing the expected H.264 samples.";
    return attempt;
  }
  attempt.status = HardwareSampleStatus::Succeeded;
  return attempt;
}

[[nodiscard]] HardwareH264SampleResult result_from_attempt(const EncodeAttempt& attempt,
                                                           const AdapterRecord& adapter,
                                                           const std::string& encoder_name,
                                                           const std::filesystem::path& path) {
  return {
      .status = attempt.status,
      .detail = attempt.detail,
      .encoder_name = encoder_name,
      .adapter_name = adapter.name,
      .adapter_luid = adapter.luid_value,
      .submitted_frames = attempt.submitted_frames,
      .output_samples = attempt.output_samples,
      .encoded_bytes = attempt.annex_b.size(),
      .output_path = path,
  };
}

}  // namespace

HardwareH264SampleResult encode_hardware_h264_sample(const HardwareH264SampleOptions& options) {
  HardwareH264SampleResult result;
  result.output_path = options.output_path;
  result.detail = validate_hardware_h264_sample_options(options);
  if (!result.detail.empty()) {
    result.status = HardwareSampleStatus::InvalidOptions;
    return result;
  }

  std::error_code filesystem_error;
  if (std::filesystem::exists(options.output_path, filesystem_error)) {
    result.status = HardwareSampleStatus::InvalidOptions;
    result.detail = "The output path already exists; the proof never overwrites files.";
    return result;
  }
  if (filesystem_error) {
    result.status = HardwareSampleStatus::InvalidOptions;
    result.detail = "The output path could not be inspected: " + filesystem_error.message();
    return result;
  }

  ComApartment apartment;
  if (!apartment.available()) {
    result.detail = "COM initialization failed: " + hresult_text(apartment.result());
    return result;
  }
  MediaFoundationSession media_foundation;
  if (!media_foundation.available()) {
    result.detail = "Media Foundation startup failed: " + hresult_text(media_foundation.result());
    return result;
  }

  std::string adapter_error;
  auto adapters = enumerate_adapters(adapter_error);
  if (!adapter_error.empty() && adapters.empty()) {
    result.detail = adapter_error;
    return result;
  }
  if (options.adapter_luid.has_value()) {
    std::erase_if(adapters, [&options](const auto& adapter) {
      return adapter.luid_value != *options.adapter_luid;
    });
  }
  if (adapters.empty()) {
    result.status = HardwareSampleStatus::HardwareUnavailable;
    result.detail = options.adapter_luid.has_value()
                        ? "The requested DXGI adapter LUID is unavailable."
                        : "No physical DXGI adapter is available.";
    return result;
  }

  bool found_hardware_encoder = false;
  std::optional<HardwareH264SampleResult> last_failure;
  for (const auto& adapter : adapters) {
    ComPtr<IMFAttributes> attributes;
    HRESULT enumeration_result = MFCreateAttributes(&attributes, 1);
    if (SUCCEEDED(enumeration_result)) {
      enumeration_result =
          attributes->SetBlob(MFT_ENUM_ADAPTER_LUID, reinterpret_cast<const UINT8*>(&adapter.luid),
                              static_cast<UINT32>(sizeof(adapter.luid)));
    }
    if (FAILED(enumeration_result)) {
      result.detail =
          "Creating an adapter-specific MFT filter failed: " + hresult_text(enumeration_result);
      continue;
    }

    MFT_REGISTER_TYPE_INFO input_type{MFMediaType_Video, MFVideoFormat_NV12};
    MFT_REGISTER_TYPE_INFO output_type{MFMediaType_Video, MFVideoFormat_H264};
    IMFActivate** activations = nullptr;
    UINT32 activation_count = 0;
    enumeration_result =
        MFTEnum2(MFT_CATEGORY_VIDEO_ENCODER, MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER,
                 &input_type, &output_type, attributes.Get(), &activations, &activation_count);
    if (FAILED(enumeration_result)) {
      result.detail = "Hardware H.264 MFT enumeration failed for " + adapter.name + ": " +
                      hresult_text(enumeration_result);
      continue;
    }
    found_hardware_encoder = found_hardware_encoder || activation_count != 0;

    for (UINT32 index = 0; index < activation_count; ++index) {
      const std::string encoder_name = activation_name(*activations[index]);
      const EncodeAttempt attempt = run_transform(*activations[index], adapter, options);
      auto candidate_result =
          result_from_attempt(attempt, adapter, encoder_name, options.output_path);
      if (attempt.status == HardwareSampleStatus::Succeeded) {
        candidate_result.inspection = inspect_annex_b_h264(attempt.annex_b);
        if (!candidate_result.inspection.valid) {
          candidate_result.status = HardwareSampleStatus::OutputValidationFailed;
          candidate_result.detail = candidate_result.inspection.detail;
        } else {
          std::ofstream output(options.output_path, std::ios::binary | std::ios::out);
          if (!output ||
              attempt.annex_b.size() >
                  static_cast<std::size_t>(std::numeric_limits<std::streamsize>::max())) {
            candidate_result.status = HardwareSampleStatus::FileWriteFailed;
            candidate_result.detail = "The Annex-B output file could not be created.";
          } else {
            output.write(reinterpret_cast<const char*>(attempt.annex_b.data()),
                         static_cast<std::streamsize>(attempt.annex_b.size()));
            output.close();
            if (!output) {
              candidate_result.status = HardwareSampleStatus::FileWriteFailed;
              candidate_result.detail = "Writing the Annex-B output file failed.";
              std::error_code ignored;
              static_cast<void>(std::filesystem::remove(options.output_path, ignored));
            } else {
              candidate_result.status = HardwareSampleStatus::Succeeded;
              candidate_result.detail = "Hardware H.264 sample encoding succeeded.";
            }
          }
        }
      }

      activations[index]->Release();
      activations[index] = nullptr;
      if (candidate_result.status == HardwareSampleStatus::Succeeded) {
        for (UINT32 remaining = index + 1; remaining < activation_count; ++remaining) {
          activations[remaining]->Release();
        }
        CoTaskMemFree(activations);
        return candidate_result;
      }
      last_failure = std::move(candidate_result);
    }
    CoTaskMemFree(activations);
  }

  if (!found_hardware_encoder) {
    result.status = HardwareSampleStatus::HardwareUnavailable;
    result.detail = "No adapter-filtered hardware H.264 Media Foundation encoder is available.";
    return result;
  }
  if (last_failure.has_value()) {
    return *last_failure;
  }
  result.status = HardwareSampleStatus::EncodeFailed;
  if (result.detail.empty()) {
    result.detail = "Hardware encoder enumeration did not yield an executable candidate.";
  }
  return result;
}

}  // namespace naddle::encoding
