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
#include <iomanip>
#include <limits>
#include <mutex>
#include <naddle/encoding/h264_stream_encoder.hpp>
#include <naddle/encoding/hardware_h264_sample.hpp>
#include <naddle/media/h264.hpp>
#include <new>
#include <optional>
#include <span>
#include <sstream>
#include <string_view>
#include <utility>

namespace naddle::encoding {
namespace {

using Microsoft::WRL::ComPtr;

constexpr LONGLONG ticks_per_second = 10'000'000;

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
  MediaFoundationSession(const MediaFoundationSession&) = delete;
  MediaFoundationSession& operator=(const MediaFoundationSession&) = delete;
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
    return "Unnamed H.264 encoder";
  }
  const std::string result = wide_to_utf8(std::wstring_view(allocated, length));
  CoTaskMemFree(allocated);
  return result;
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

[[nodiscard]] HRESULT set_common_type(IMFMediaType& type, const H264StreamEncoderOptions& options) {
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
                                          const H264StreamEncoderOptions& options) {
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
  // A bounded GOP is best-effort: some encoders reject the property, which must not fail the
  // session, so the result is deliberately ignored.
  if (SUCCEEDED(result) && options.keyframe_interval != 0) {
    static_cast<void>(
        set_codec_uint32(*codec.Get(), CODECAPI_AVEncMPVGOPSize, options.keyframe_interval));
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

[[nodiscard]] std::optional<std::vector<std::byte>> read_sequence_header(IMFTransform& transform) {
  ComPtr<IMFMediaType> output_type;
  if (FAILED(transform.GetOutputCurrentType(0, &output_type))) {
    return std::nullopt;
  }
  UINT32 size = 0;
  if (FAILED(output_type->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER, &size)) || size == 0) {
    return std::nullopt;
  }
  std::vector<std::byte> header(size);
  UINT32 written = 0;
  if (FAILED(output_type->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER,
                                  reinterpret_cast<UINT8*>(header.data()), size, &written))) {
    return std::nullopt;
  }
  header.resize(written);
  return normalize_h264_sequence_header_to_annex_b(header);
}

}  // namespace

std::string validate_h264_stream_encoder_options(const H264StreamEncoderOptions& options) {
  if (options.preference != StreamEncoderPreference::PreferHardware &&
      options.preference != StreamEncoderPreference::RequireHardware &&
      options.preference != StreamEncoderPreference::RequireSoftware) {
    return "The stream encoder preference must be prefer-hardware, require-hardware, or "
           "require-software.";
  }
  if (options.device == nullptr) {
    return "The stream encoder requires the D3D11 device that owns the input textures.";
  }
  if (options.width == 0 || options.height == 0) {
    return "The stream encoder output dimensions must be non-zero.";
  }
  if (options.width % 2 != 0 || options.height % 2 != 0) {
    return "NV12 encoding requires even output dimensions.";
  }
  if (options.width > 7680 || options.height > 4320) {
    return "The stream encoder caps output dimensions at 8K.";
  }
  if (options.frames_per_second == 0 || options.frames_per_second > 480) {
    return "The stream encoder frame rate must be between 1 and 480.";
  }
  if (options.bitrate < 100'000 || options.bitrate > 500'000'000) {
    return "The stream encoder bitrate must be between 100 kbps and 500 Mbps.";
  }
  if (options.event_timeout <= std::chrono::milliseconds::zero()) {
    return "The stream encoder event timeout must be positive.";
  }
  return {};
}

std::string_view to_string(const StreamEncoderState state) noexcept {
  switch (state) {
    case StreamEncoderState::Stopped:
      return "stopped";
    case StreamEncoderState::Running:
      return "running";
    case StreamEncoderState::Drained:
      return "drained";
    case StreamEncoderState::Failed:
      return "failed";
  }
  return "unknown";
}

std::string_view to_string(const StreamEncoderPreference preference) noexcept {
  switch (preference) {
    case StreamEncoderPreference::PreferHardware:
      return "prefer-hardware";
    case StreamEncoderPreference::RequireHardware:
      return "require-hardware";
    case StreamEncoderPreference::RequireSoftware:
      return "require-software";
  }
  return "unknown";
}

bool pack_nv12_planes(const std::span<const std::byte> mapped, const std::size_t row_pitch,
                      const std::uint32_t width, const std::uint32_t height,
                      const std::span<std::byte> packed) noexcept {
  if (width == 0 || height == 0 || width % 2 != 0 || height % 2 != 0 || row_pitch < width) {
    return false;
  }
  const std::size_t luma_rows = height;
  const std::size_t chroma_rows = height / 2U;
  const std::size_t total_rows = luma_rows + chroma_rows;
  // The final chroma row only needs width bytes; earlier rows must span the full pitch.
  if (mapped.size() < row_pitch * (total_rows - 1) + width) {
    return false;
  }
  if (packed.size() != static_cast<std::size_t>(width) * total_rows) {
    return false;
  }
  std::byte* destination = packed.data();
  const std::byte* luma = mapped.data();
  for (std::size_t row = 0; row < luma_rows; ++row) {
    std::copy_n(luma + row * row_pitch, width, destination);
    destination += width;
  }
  const std::byte* chroma = mapped.data() + row_pitch * luma_rows;
  for (std::size_t row = 0; row < chroma_rows; ++row) {
    std::copy_n(chroma + row * row_pitch, width, destination);
    destination += width;
  }
  return true;
}

class H264StreamEncoder::Impl final {
 public:
  explicit Impl(H264StreamEncoderOptions options) : options_(std::move(options)) {}

  ~Impl() { stop(); }

  [[nodiscard]] bool start() {
    if (state_ == StreamEncoderState::Running) {
      return true;
    }
    if (state_ != StreamEncoderState::Stopped) {
      return fail("The stream encoder cannot restart after " + std::string(to_string(state_)) +
                  ".");
    }

    const std::string validation = validate_h264_stream_encoder_options(options_);
    if (!validation.empty()) {
      return fail(validation);
    }

    apartment_.emplace();
    if (!apartment_->available()) {
      return fail("COM initialization failed: " + hresult_text(apartment_->result()));
    }
    media_foundation_.emplace();
    if (!media_foundation_->available()) {
      return fail("Media Foundation startup failed: " +
                  hresult_text(media_foundation_->result()));
    }

    ComPtr<ID3D10Multithread> multithread;
    if (SUCCEEDED(options_.device.As(&multithread))) {
      multithread->SetMultithreadProtected(TRUE);
    }

    LUID adapter_luid{};
    if (!resolve_adapter_identity(adapter_luid)) {
      return false;
    }
    if (!create_video_processor_objects()) {
      return false;
    }

    if (options_.preference == StreamEncoderPreference::RequireSoftware) {
      if (!activate_software_encoder()) {
        return false;
      }
    } else if (create_device_manager() && activate_hardware_encoder(adapter_luid)) {
      hardware_ = true;
    } else if (options_.preference == StreamEncoderPreference::RequireHardware) {
      return false;
    } else {
      const std::string hardware_failure = last_error_;
      if (!activate_software_encoder()) {
        return fail("Hardware encoding is unavailable (" + hardware_failure +
                    ") and the software fallback failed: " + last_error_);
      }
    }

    state_ = StreamEncoderState::Running;
    return true;
  }

  [[nodiscard]] bool encode(ID3D11Texture2D& bgra_texture,
                            const std::chrono::nanoseconds capture_timestamp) {
    if (state_ != StreamEncoderState::Running) {
      return fail("The stream encoder is not running.");
    }

    ComPtr<ID3D11Texture2D> nv12;
    if (!convert_to_nv12(bgra_texture, nv12)) {
      return false;
    }

    if (!first_timestamp_.has_value()) {
      first_timestamp_ = capture_timestamp;
    }
    const auto elapsed = capture_timestamp - *first_timestamp_;
    LONGLONG sample_ticks = std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count() /
                            100;
    if (last_sample_ticks_.has_value() && sample_ticks <= *last_sample_ticks_) {
      sample_ticks = *last_sample_ticks_ + 1;
    }

    ComPtr<IMFSample> sample;
    if (hardware_) {
      if (!create_gpu_sample(*nv12.Get(), sample_ticks, sample)) {
        return false;
      }
      if (pending_input_requests_ == 0 && !pump(true, false)) {
        return false;
      }
      --pending_input_requests_;
      const HRESULT result = transform_->ProcessInput(input_stream_, sample.Get(), 0);
      if (FAILED(result)) {
        return fail("Submitting an NV12 frame to the hardware encoder failed: " +
                    hresult_text(result));
      }
    } else {
      if (!create_system_memory_sample(*nv12.Get(), sample_ticks, sample)) {
        return false;
      }
      if (!submit_software_sample(*sample.Get())) {
        return false;
      }
    }
    last_sample_ticks_ = sample_ticks;
    ++submitted_frames_;
    return true;
  }

  [[nodiscard]] bool drain() {
    if (state_ != StreamEncoderState::Running) {
      return fail("The stream encoder is not running.");
    }
    HRESULT result = transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, input_stream_);
    if (SUCCEEDED(result)) {
      result = transform_->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
    }
    if (FAILED(result)) {
      return fail("Starting the encoder drain failed: " + hresult_text(result));
    }
    if (hardware_) {
      if (!pump(false, true)) {
        return false;
      }
    } else if (!collect_software_output()) {
      return false;
    }
    static_cast<void>(transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0));
    state_ = StreamEncoderState::Drained;
    return true;
  }

  void stop() noexcept {
    if (transform_ != nullptr) {
      if (state_ == StreamEncoderState::Running) {
        static_cast<void>(transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0));
      }
      ComPtr<IMFShutdown> shutdown;
      if (SUCCEEDED(transform_.As(&shutdown))) {
        static_cast<void>(shutdown->Shutdown());
      }
      transform_.Reset();
    }
    if (activation_ != nullptr) {
      static_cast<void>(activation_->ShutdownObject());
      activation_.Reset();
    }
    events_.Reset();
    device_manager_.Reset();
    staging_texture_.Reset();
    processor_.Reset();
    processor_enumerator_.Reset();
    video_context_.Reset();
    video_device_.Reset();
    media_foundation_.reset();
    apartment_.reset();
    if (state_ == StreamEncoderState::Running) {
      state_ = StreamEncoderState::Stopped;
    }
  }

  [[nodiscard]] std::vector<EncodedVideoAccessUnit> take_output() {
    return std::exchange(output_, {});
  }

  [[nodiscard]] StreamEncoderStats stats() const {
    return {
        .state = state_,
        .submitted_frames = submitted_frames_,
        .output_access_units = output_access_units_,
        .encoded_bytes = encoded_bytes_,
        .hardware = hardware_,
        .encoder_name = encoder_name_,
        .adapter_name = adapter_name_,
    };
  }

  [[nodiscard]] std::string last_error() const {
    return last_error_;
  }

 private:
  [[nodiscard]] bool fail(std::string detail) {
    last_error_ = std::move(detail);
    if (state_ == StreamEncoderState::Running) {
      state_ = StreamEncoderState::Failed;
    }
    return false;
  }

  [[nodiscard]] bool resolve_adapter_identity(LUID& adapter_luid) {
    ComPtr<IDXGIDevice> dxgi_device;
    HRESULT result = options_.device.As(&dxgi_device);
    ComPtr<IDXGIAdapter> adapter;
    if (SUCCEEDED(result)) {
      result = dxgi_device->GetAdapter(&adapter);
    }
    DXGI_ADAPTER_DESC description{};
    if (SUCCEEDED(result)) {
      result = adapter->GetDesc(&description);
    }
    if (FAILED(result)) {
      return fail("Resolving the input device's DXGI adapter failed: " + hresult_text(result));
    }
    adapter_luid = description.AdapterLuid;
    adapter_name_ = wide_to_utf8(description.Description);
    return true;
  }

  [[nodiscard]] bool create_video_processor_objects() {
    HRESULT result = options_.device.As(&video_device_);
    if (FAILED(result)) {
      return fail("The input device lacks D3D11 video support: " + hresult_text(result));
    }
    ComPtr<ID3D11DeviceContext> context;
    options_.device->GetImmediateContext(&context);
    result = context.As(&video_context_);
    if (FAILED(result)) {
      return fail("The device context lacks D3D11 video support: " + hresult_text(result));
    }
    return true;
  }

  [[nodiscard]] bool create_device_manager() {
    UINT reset_token = 0;
    HRESULT result = MFCreateDXGIDeviceManager(&reset_token, &device_manager_);
    if (SUCCEEDED(result)) {
      result = device_manager_->ResetDevice(options_.device.Get(), reset_token);
    }
    if (FAILED(result)) {
      return fail("Creating the encoder's DXGI device manager failed: " + hresult_text(result));
    }
    return true;
  }

  [[nodiscard]] bool activate_hardware_encoder(const LUID adapter_luid) {
    ComPtr<IMFAttributes> attributes;
    HRESULT result = MFCreateAttributes(&attributes, 1);
    if (SUCCEEDED(result)) {
      result =
          attributes->SetBlob(MFT_ENUM_ADAPTER_LUID, reinterpret_cast<const UINT8*>(&adapter_luid),
                              static_cast<UINT32>(sizeof(adapter_luid)));
    }
    if (FAILED(result)) {
      return fail("Creating an adapter-specific MFT filter failed: " + hresult_text(result));
    }

    MFT_REGISTER_TYPE_INFO input_type{MFMediaType_Video, MFVideoFormat_NV12};
    MFT_REGISTER_TYPE_INFO output_type{MFMediaType_Video, MFVideoFormat_H264};
    IMFActivate** activations = nullptr;
    UINT32 activation_count = 0;
    result =
        MFTEnum2(MFT_CATEGORY_VIDEO_ENCODER, MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER,
                 &input_type, &output_type, attributes.Get(), &activations, &activation_count);
    if (FAILED(result)) {
      return fail("Hardware H.264 MFT enumeration failed: " + hresult_text(result));
    }
    if (activation_count == 0) {
      CoTaskMemFree(activations);
      return fail("No hardware H.264 Media Foundation encoder exists on adapter " + adapter_name_ +
                  ".");
    }
    return select_activation(activations, activation_count, true);
  }

  [[nodiscard]] bool activate_software_encoder() {
    MFT_REGISTER_TYPE_INFO input_type{MFMediaType_Video, MFVideoFormat_NV12};
    MFT_REGISTER_TYPE_INFO output_type{MFMediaType_Video, MFVideoFormat_H264};
    IMFActivate** activations = nullptr;
    UINT32 activation_count = 0;
    const HRESULT result = MFTEnum2(MFT_CATEGORY_VIDEO_ENCODER,
                                    MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_SORTANDFILTER,
                                    &input_type, &output_type, nullptr, &activations,
                                    &activation_count);
    if (FAILED(result)) {
      return fail("Software H.264 MFT enumeration failed: " + hresult_text(result));
    }
    if (activation_count == 0) {
      CoTaskMemFree(activations);
      return fail("No software H.264 Media Foundation encoder exists on this system.");
    }
    return select_activation(activations, activation_count, false);
  }

  // Takes ownership of the activation array and its references, keeping the first activation that
  // accepts the session.
  [[nodiscard]] bool select_activation(IMFActivate** activations, const UINT32 activation_count,
                                       const bool hardware) {
    std::string first_failure;
    for (UINT32 index = 0; index < activation_count; ++index) {
      std::string attempt_error;
      if (try_activation(*activations[index], hardware, attempt_error)) {
        encoder_name_ = activation_name(*activations[index]);
        activation_.Attach(activations[index]);
        for (UINT32 remaining = index + 1; remaining < activation_count; ++remaining) {
          activations[remaining]->Release();
        }
        CoTaskMemFree(activations);
        return true;
      }
      if (first_failure.empty()) {
        first_failure = activation_name(*activations[index]) + ": " + attempt_error;
      }
      activations[index]->Release();
    }
    CoTaskMemFree(activations);
    return fail(std::string("Every ") + (hardware ? "hardware" : "software") +
                " H.264 encoder rejected the session. First failure: " + first_failure);
  }

  [[nodiscard]] bool try_activation(IMFActivate& activation, const bool hardware,
                                    std::string& error) {
    ComPtr<IMFTransform> transform;
    HRESULT result = activation.ActivateObject(IID_PPV_ARGS(&transform));
    if (FAILED(result)) {
      error = "activation failed: " + hresult_text(result);
      return false;
    }

    const auto reject = [&](std::string detail) {
      error = std::move(detail);
      ComPtr<IMFShutdown> shutdown;
      if (SUCCEEDED(transform.As(&shutdown))) {
        static_cast<void>(shutdown->Shutdown());
      }
      static_cast<void>(activation.ShutdownObject());
      return false;
    };

    if (hardware) {
      ComPtr<IMFAttributes> transform_attributes;
      result = transform->GetAttributes(&transform_attributes);
      if (SUCCEEDED(result)) {
        result = transform_attributes->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE);
      }
      if (FAILED(result)) {
        return reject("the MFT could not be unlocked: " + hresult_text(result));
      }

      result = transform->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER,
                                         reinterpret_cast<ULONG_PTR>(device_manager_.Get()));
      if (FAILED(result)) {
        return reject("the MFT rejected the DXGI device manager: " + hresult_text(result));
      }
    }
    result = configure_transform(*transform.Get(), options_);
    if (FAILED(result)) {
      return reject("the MFT rejected the H.264/NV12 configuration: " + hresult_text(result));
    }
    if (hardware) {
      result = transform->QueryInterface(IID_PPV_ARGS(&events_));
      if (FAILED(result)) {
        return reject("the MFT is not asynchronous: " + hresult_text(result));
      }
    }

    input_stream_ = 0;
    output_stream_ = 0;
    const HRESULT stream_ids = transform->GetStreamIDs(1, &input_stream_, 1, &output_stream_);
    if (FAILED(stream_ids) && stream_ids != E_NOTIMPL) {
      return reject("stream ID discovery failed: " + hresult_text(stream_ids));
    }
    result = transform->GetOutputStreamInfo(output_stream_, &output_info_);
    if (FAILED(result)) {
      return reject("output stream information failed: " + hresult_text(result));
    }

    result = transform->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    if (SUCCEEDED(result)) {
      result = transform->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
    }
    if (FAILED(result)) {
      return reject("streaming start failed: " + hresult_text(result));
    }

    transform_ = std::move(transform);
    return true;
  }

  [[nodiscard]] bool ensure_processor(const std::uint32_t input_width,
                                      const std::uint32_t input_height) {
    if (processor_ != nullptr && input_width == processor_input_width_ &&
        input_height == processor_input_height_) {
      return true;
    }
    processor_.Reset();
    processor_enumerator_.Reset();

    D3D11_VIDEO_PROCESSOR_CONTENT_DESC content{};
    content.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
    content.InputWidth = input_width;
    content.InputHeight = input_height;
    content.OutputWidth = options_.width;
    content.OutputHeight = options_.height;
    content.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;

    HRESULT result = video_device_->CreateVideoProcessorEnumerator(&content,
                                                                   &processor_enumerator_);
    if (SUCCEEDED(result)) {
      result = video_device_->CreateVideoProcessor(processor_enumerator_.Get(), 0, &processor_);
    }
    if (FAILED(result)) {
      return fail("Creating the BGRA-to-NV12 video processor failed: " + hresult_text(result));
    }

    D3D11_VIDEO_PROCESSOR_COLOR_SPACE input_space{};
    input_space.Usage = 0;
    input_space.RGB_Range = 0;
    input_space.Nominal_Range = D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255;
    video_context_->VideoProcessorSetStreamColorSpace(processor_.Get(), 0, &input_space);

    D3D11_VIDEO_PROCESSOR_COLOR_SPACE output_space{};
    output_space.Usage = 0;
    output_space.YCbCr_Matrix = 1;
    output_space.Nominal_Range = D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_16_235;
    video_context_->VideoProcessorSetOutputColorSpace(processor_.Get(), &output_space);

    const RECT source{0, 0, static_cast<LONG>(input_width), static_cast<LONG>(input_height)};
    const RECT destination{0, 0, static_cast<LONG>(options_.width),
                           static_cast<LONG>(options_.height)};
    video_context_->VideoProcessorSetStreamSourceRect(processor_.Get(), 0, TRUE, &source);
    video_context_->VideoProcessorSetStreamDestRect(processor_.Get(), 0, TRUE, &destination);

    processor_input_width_ = input_width;
    processor_input_height_ = input_height;
    return true;
  }

  [[nodiscard]] bool convert_to_nv12(ID3D11Texture2D& bgra_texture,
                                     ComPtr<ID3D11Texture2D>& nv12) {
    D3D11_TEXTURE2D_DESC input_description{};
    bgra_texture.GetDesc(&input_description);
    if (input_description.Format != DXGI_FORMAT_B8G8R8A8_UNORM) {
      return fail("The stream encoder only accepts BGRA8 input textures.");
    }
    if (!ensure_processor(input_description.Width, input_description.Height)) {
      return false;
    }

    D3D11_TEXTURE2D_DESC nv12_description{};
    nv12_description.Width = options_.width;
    nv12_description.Height = options_.height;
    nv12_description.MipLevels = 1;
    nv12_description.ArraySize = 1;
    nv12_description.Format = DXGI_FORMAT_NV12;
    nv12_description.SampleDesc.Count = 1;
    nv12_description.Usage = D3D11_USAGE_DEFAULT;
    nv12_description.BindFlags = D3D11_BIND_RENDER_TARGET;

    HRESULT result = options_.device->CreateTexture2D(&nv12_description, nullptr, &nv12);
    if (FAILED(result)) {
      return fail("Creating an NV12 conversion target failed: " + hresult_text(result));
    }

    D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC input_view_description{};
    input_view_description.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
    input_view_description.Texture2D.MipSlice = 0;
    ComPtr<ID3D11VideoProcessorInputView> input_view;
    result = video_device_->CreateVideoProcessorInputView(
        &bgra_texture, processor_enumerator_.Get(), &input_view_description, &input_view);
    if (FAILED(result)) {
      return fail("Creating the BGRA input view failed: " + hresult_text(result));
    }

    D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC output_view_description{};
    output_view_description.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
    output_view_description.Texture2D.MipSlice = 0;
    ComPtr<ID3D11VideoProcessorOutputView> output_view;
    result = video_device_->CreateVideoProcessorOutputView(
        nv12.Get(), processor_enumerator_.Get(), &output_view_description, &output_view);
    if (FAILED(result)) {
      return fail("Creating the NV12 output view failed: " + hresult_text(result));
    }

    D3D11_VIDEO_PROCESSOR_STREAM stream{};
    stream.Enable = TRUE;
    stream.pInputSurface = input_view.Get();
    result = video_context_->VideoProcessorBlt(processor_.Get(), output_view.Get(), 0, 1, &stream);
    if (FAILED(result)) {
      return fail("The BGRA-to-NV12 conversion blit failed: " + hresult_text(result));
    }
    return true;
  }

  [[nodiscard]] HRESULT wrap_buffer_in_sample(IMFMediaBuffer& buffer, const LONGLONG sample_ticks,
                                              ComPtr<IMFSample>& sample) const {
    HRESULT result = MFCreateSample(&sample);
    if (SUCCEEDED(result)) {
      result = sample->AddBuffer(&buffer);
    }
    if (SUCCEEDED(result)) {
      result = sample->SetSampleTime(sample_ticks);
    }
    if (SUCCEEDED(result)) {
      result = sample->SetSampleDuration(ticks_per_second / options_.frames_per_second);
    }
    if (SUCCEEDED(result) && submitted_frames_ == 0) {
      result = sample->SetUINT32(MFSampleExtension_Discontinuity, TRUE);
    }
    return result;
  }

  [[nodiscard]] bool create_gpu_sample(ID3D11Texture2D& nv12, const LONGLONG sample_ticks,
                                       ComPtr<IMFSample>& sample) {
    ComPtr<IMFMediaBuffer> buffer;
    HRESULT result = MFCreateDXGISurfaceBuffer(__uuidof(ID3D11Texture2D), &nv12, 0, FALSE, &buffer);
    if (SUCCEEDED(result)) {
      result = wrap_buffer_in_sample(*buffer.Get(), sample_ticks, sample);
    }
    if (FAILED(result)) {
      return fail("Wrapping the NV12 frame in a Media Foundation sample failed: " +
                  hresult_text(result));
    }
    return true;
  }

  [[nodiscard]] bool ensure_staging_texture() {
    if (staging_texture_ != nullptr) {
      return true;
    }
    D3D11_TEXTURE2D_DESC description{};
    description.Width = options_.width;
    description.Height = options_.height;
    description.MipLevels = 1;
    description.ArraySize = 1;
    description.Format = DXGI_FORMAT_NV12;
    description.SampleDesc.Count = 1;
    description.Usage = D3D11_USAGE_STAGING;
    description.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    const HRESULT result =
        options_.device->CreateTexture2D(&description, nullptr, &staging_texture_);
    if (FAILED(result)) {
      return fail("Creating the NV12 staging readback texture failed: " + hresult_text(result));
    }
    return true;
  }

  // Reads the converted NV12 frame back to the CPU through the staging texture and packs its
  // pitched planes into a tightly packed system-memory Media Foundation buffer.
  [[nodiscard]] bool create_system_memory_sample(ID3D11Texture2D& nv12,
                                                 const LONGLONG sample_ticks,
                                                 ComPtr<IMFSample>& sample) {
    if (!ensure_staging_texture()) {
      return false;
    }
    ComPtr<ID3D11DeviceContext> context;
    options_.device->GetImmediateContext(&context);
    context->CopyResource(staging_texture_.Get(), &nv12);

    D3D11_MAPPED_SUBRESOURCE mapped{};
    HRESULT result = context->Map(staging_texture_.Get(), 0, D3D11_MAP_READ, 0, &mapped);
    if (FAILED(result)) {
      return fail("Mapping the NV12 staging texture failed: " + hresult_text(result));
    }

    const std::size_t packed_size =
        static_cast<std::size_t>(options_.width) * options_.height * 3U / 2U;
    ComPtr<IMFMediaBuffer> buffer;
    result = MFCreateMemoryBuffer(static_cast<DWORD>(packed_size), &buffer);
    BYTE* destination = nullptr;
    if (SUCCEEDED(result)) {
      result = buffer->Lock(&destination, nullptr, nullptr);
    }
    if (FAILED(result)) {
      context->Unmap(staging_texture_.Get(), 0);
      return fail("Preparing a system-memory NV12 buffer failed: " + hresult_text(result));
    }

    const std::size_t mapped_size = static_cast<std::size_t>(mapped.RowPitch) *
                                    (static_cast<std::size_t>(options_.height) +
                                     options_.height / 2U);
    const bool packed = pack_nv12_planes(
        std::span<const std::byte>(static_cast<const std::byte*>(mapped.pData), mapped_size),
        mapped.RowPitch, options_.width, options_.height,
        std::span<std::byte>(reinterpret_cast<std::byte*>(destination), packed_size));
    static_cast<void>(buffer->Unlock());
    context->Unmap(staging_texture_.Get(), 0);
    if (!packed) {
      return fail("Packing the mapped NV12 planes into a system-memory buffer failed.");
    }

    result = buffer->SetCurrentLength(static_cast<DWORD>(packed_size));
    if (SUCCEEDED(result)) {
      result = wrap_buffer_in_sample(*buffer.Get(), sample_ticks, sample);
    }
    if (FAILED(result)) {
      return fail("Wrapping the NV12 frame in a Media Foundation sample failed: " +
                  hresult_text(result));
    }
    return true;
  }

  // Synchronous ProcessInput for the software MFT. When the transform is holding output it can
  // refuse input with MF_E_NOTACCEPTING; collecting pending output unblocks it.
  [[nodiscard]] bool submit_software_sample(IMFSample& sample) {
    HRESULT result = transform_->ProcessInput(input_stream_, &sample, 0);
    if (result == MF_E_NOTACCEPTING) {
      if (!collect_software_output()) {
        return false;
      }
      result = transform_->ProcessInput(input_stream_, &sample, 0);
    }
    if (FAILED(result)) {
      return fail("Submitting an NV12 frame to the software encoder failed: " +
                  hresult_text(result));
    }
    return collect_software_output();
  }

  // Pulls synchronous encoder output until the transform asks for more input. After a drain
  // command this collects every remaining access unit.
  [[nodiscard]] bool collect_software_output() {
    constexpr std::uint64_t maximum_outputs = 4096;
    for (std::uint64_t output_index = 0; output_index < maximum_outputs; ++output_index) {
      bool wants_more_input = false;
      if (!collect_output(wants_more_input)) {
        return false;
      }
      if (wants_more_input) {
        return true;
      }
    }
    return fail("The software encoder output loop exceeded its bounded budget.");
  }

  // Pumps transform events. With until_need_input, returns once an input slot is available; with
  // until_drain_complete, returns once the drain finishes. Output is collected along the way.
  [[nodiscard]] bool pump(const bool until_need_input, const bool until_drain_complete) {
    constexpr std::uint64_t maximum_events = 4096;
    for (std::uint64_t event_index = 0; event_index < maximum_events; ++event_index) {
      ComPtr<EventWaiter> waiter;
      waiter.Attach(new (std::nothrow) EventWaiter());
      if (waiter == nullptr) {
        return fail("Allocating an encoder event waiter failed.");
      }
      HRESULT result = events_->BeginGetEvent(waiter.Get(), nullptr);
      if (FAILED(result)) {
        return fail("Waiting for an encoder event failed: " + hresult_text(result));
      }
      ComPtr<IMFAsyncResult> async_result;
      if (!waiter->wait(options_.event_timeout, async_result)) {
        return fail("Timed out waiting for an asynchronous encoder event.");
      }
      ComPtr<IMFMediaEvent> event;
      result = events_->EndGetEvent(async_result.Get(), &event);
      if (FAILED(result)) {
        return fail("Completing an encoder event failed: " + hresult_text(result));
      }

      HRESULT event_status = S_OK;
      MediaEventType event_type = MEUnknown;
      if (FAILED(event->GetStatus(&event_status)) || FAILED(event_status) ||
          FAILED(event->GetType(&event_type))) {
        return fail("The asynchronous encoder reported a failed event: " +
                    hresult_text(event_status));
      }

      if (event_type == METransformNeedInput) {
        ++pending_input_requests_;
        if (until_need_input) {
          return true;
        }
      } else if (event_type == METransformHaveOutput) {
        bool wants_more_input = false;
        if (!collect_output(wants_more_input)) {
          return false;
        }
      } else if (event_type == METransformDrainComplete) {
        if (until_drain_complete) {
          return true;
        }
        return fail("The encoder drained unexpectedly.");
      } else if (event_type == MEError) {
        return fail("The asynchronous hardware encoder emitted MEError.");
      }
    }
    return fail("The encoder event pump exceeded its bounded event budget.");
  }

  // Retrieves at most one encoded sample. Sets wants_more_input when the transform reports
  // MF_E_TRANSFORM_NEED_MORE_INPUT; output-type renegotiation and produced samples leave it false.
  [[nodiscard]] bool collect_output(bool& wants_more_input) {
    wants_more_input = false;
    ComPtr<IMFSample> caller_sample;
    if ((output_info_.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES) == 0) {
      HRESULT result = MFCreateSample(&caller_sample);
      ComPtr<IMFMediaBuffer> buffer;
      const DWORD buffer_size = std::max<DWORD>(output_info_.cbSize, 4U * 1024U * 1024U);
      if (SUCCEEDED(result)) {
        result = MFCreateMemoryBuffer(buffer_size, &buffer);
      }
      if (SUCCEEDED(result)) {
        result = caller_sample->AddBuffer(buffer.Get());
      }
      if (FAILED(result)) {
        return fail("Preparing an encoder output sample failed: " + hresult_text(result));
      }
    }

    MFT_OUTPUT_DATA_BUFFER output{
        .dwStreamID = output_stream_,
        .pSample = caller_sample.Get(),
        .dwStatus = 0,
        .pEvents = nullptr,
    };
    DWORD process_status = 0;
    const HRESULT result = transform_->ProcessOutput(0, 1, &output, &process_status);
    if (output.pEvents != nullptr) {
      output.pEvents->Release();
    }
    ComPtr<IMFSample> provided;
    if (output.pSample != nullptr && output.pSample != caller_sample.Get()) {
      provided.Attach(output.pSample);
    }
    if (result == MF_E_TRANSFORM_STREAM_CHANGE ||
        (output.dwStatus & MFT_OUTPUT_DATA_BUFFER_FORMAT_CHANGE) != 0) {
      HRESULT renegotiated = renegotiate_output(*transform_.Get(), output_stream_);
      if (SUCCEEDED(renegotiated)) {
        renegotiated = transform_->GetOutputStreamInfo(output_stream_, &output_info_);
      }
      if (FAILED(renegotiated)) {
        return fail("Renegotiating the encoder output type failed: " + hresult_text(renegotiated));
      }
      return true;
    }
    if (result == MF_E_TRANSFORM_NEED_MORE_INPUT) {
      wants_more_input = true;
      return true;
    }
    if (FAILED(result)) {
      return fail("Retrieving encoded H.264 output failed: " + hresult_text(result));
    }

    IMFSample* sample = provided != nullptr ? provided.Get() : caller_sample.Get();
    if (sample == nullptr) {
      return true;
    }
    return append_access_unit(*sample);
  }

  [[nodiscard]] bool append_access_unit(IMFSample& sample) {
    ComPtr<IMFMediaBuffer> contiguous;
    HRESULT result = sample.ConvertToContiguousBuffer(&contiguous);
    BYTE* data = nullptr;
    DWORD length = 0;
    if (SUCCEEDED(result)) {
      result = contiguous->Lock(&data, nullptr, &length);
    }
    if (FAILED(result)) {
      return fail("Reading an encoder output buffer failed: " + hresult_text(result));
    }
    auto annex_b = normalize_h264_sample_to_annex_b(
        std::span<const std::byte>(reinterpret_cast<const std::byte*>(data), length));
    static_cast<void>(contiguous->Unlock());
    if (!annex_b.has_value()) {
      return fail("The encoder emitted a malformed H.264 sample.");
    }

    auto parsed = media::parse_annex_b_access_unit(*annex_b);
    if (parsed.succeeded() && output_access_units_ == 0 &&
        (parsed.access_unit.sequence_parameter_sets.empty() ||
         parsed.access_unit.picture_parameter_sets.empty())) {
      const auto header = read_sequence_header(*transform_.Get());
      if (header.has_value() && !header->empty()) {
        annex_b->insert(annex_b->begin(), header->begin(), header->end());
        parsed = media::parse_annex_b_access_unit(*annex_b);
      }
    }
    if (!parsed.succeeded()) {
      return fail("The encoder emitted an unparseable access unit: " + parsed.error);
    }

    LONGLONG sample_ticks = 0;
    if (FAILED(sample.GetSampleTime(&sample_ticks))) {
      sample_ticks = last_output_ticks_.value_or(-1) + 1;
    }
    if (!first_output_ticks_.has_value()) {
      first_output_ticks_ = sample_ticks;
    }
    LONGLONG rebased_ticks = sample_ticks - *first_output_ticks_;
    if (last_output_ticks_.has_value() && rebased_ticks <= *last_output_ticks_) {
      rebased_ticks = *last_output_ticks_ + 1;
    }
    LONGLONG duration_ticks = 0;
    if (FAILED(sample.GetSampleDuration(&duration_ticks)) || duration_ticks <= 0) {
      duration_ticks = ticks_per_second / options_.frames_per_second;
    }

    encoded_bytes_ += annex_b->size();
    ++output_access_units_;
    last_output_ticks_ = rebased_ticks;
    output_.push_back({
        .timestamp = std::chrono::nanoseconds{rebased_ticks * 100},
        .duration = std::chrono::nanoseconds{duration_ticks * 100},
        .keyframe = parsed.access_unit.contains_idr,
        .annex_b = std::move(*annex_b),
    });
    return true;
  }

  H264StreamEncoderOptions options_;
  StreamEncoderState state_{StreamEncoderState::Stopped};
  std::string last_error_;

  std::optional<ComApartment> apartment_;
  std::optional<MediaFoundationSession> media_foundation_;
  ComPtr<IMFDXGIDeviceManager> device_manager_;
  ComPtr<IMFActivate> activation_;
  ComPtr<IMFTransform> transform_;
  ComPtr<IMFMediaEventGenerator> events_;
  ComPtr<ID3D11VideoDevice> video_device_;
  ComPtr<ID3D11VideoContext> video_context_;
  ComPtr<ID3D11VideoProcessorEnumerator> processor_enumerator_;
  ComPtr<ID3D11VideoProcessor> processor_;
  ComPtr<ID3D11Texture2D> staging_texture_;
  std::uint32_t processor_input_width_{};
  std::uint32_t processor_input_height_{};
  bool hardware_{};

  DWORD input_stream_{};
  DWORD output_stream_{};
  MFT_OUTPUT_STREAM_INFO output_info_{};
  std::uint64_t pending_input_requests_{};
  std::uint64_t submitted_frames_{};
  std::uint64_t output_access_units_{};
  std::uint64_t encoded_bytes_{};
  std::optional<std::chrono::nanoseconds> first_timestamp_;
  std::optional<LONGLONG> last_sample_ticks_;
  std::optional<LONGLONG> first_output_ticks_;
  std::optional<LONGLONG> last_output_ticks_;
  std::string encoder_name_;
  std::string adapter_name_;
  std::vector<EncodedVideoAccessUnit> output_;
};

H264StreamEncoder::H264StreamEncoder(H264StreamEncoderOptions options)
    : impl_(std::make_unique<Impl>(std::move(options))) {}

H264StreamEncoder::~H264StreamEncoder() = default;

bool H264StreamEncoder::start() {
  return impl_->start();
}

bool H264StreamEncoder::encode(ID3D11Texture2D& bgra_texture,
                               const std::chrono::nanoseconds capture_timestamp) {
  return impl_->encode(bgra_texture, capture_timestamp);
}

bool H264StreamEncoder::drain() {
  return impl_->drain();
}

void H264StreamEncoder::stop() noexcept {
  impl_->stop();
}

std::vector<EncodedVideoAccessUnit> H264StreamEncoder::take_output() {
  return impl_->take_output();
}

StreamEncoderStats H264StreamEncoder::stats() const {
  return impl_->stats();
}

std::string H264StreamEncoder::last_error() const {
  return impl_->last_error();
}

}  // namespace naddle::encoding
