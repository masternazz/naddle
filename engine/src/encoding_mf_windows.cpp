#include <Windows.h>
#include <codecapi.h>
#include <d3d11.h>
#include <dxgi1_6.h>
#include <icodecapi.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <wrl/client.h>

#include <algorithm>
#include <bit>
#include <iomanip>
#include <limits>
#include <naddle/encoding/encoder_diagnostic.hpp>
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

  [[nodiscard]] bool started() const noexcept {
    return SUCCEEDED(result_);
  }
  [[nodiscard]] HRESULT result() const noexcept {
    return result_;
  }

 private:
  HRESULT result_;
};

struct AdapterRecord {
  AdapterIdentity identity;
  LUID luid{};
  ComPtr<IDXGIAdapter1> native_adapter;
};

struct ConfigurationProbe {
  bool supported{};
  std::string detail;
};

[[nodiscard]] EncoderError make_platform_error(const EncoderErrorCode code, std::string summary,
                                               std::string action, std::string detail) {
  return {
      .code = code,
      .summary = std::move(summary),
      .action = std::move(action),
      .technical_detail = std::move(detail),
  };
}

[[nodiscard]] std::string hresult_string(const HRESULT result) {
  std::ostringstream output;
  output << "HRESULT 0x" << std::hex << std::uppercase << std::setfill('0') << std::setw(8)
         << static_cast<std::uint32_t>(result);
  return output.str();
}

[[nodiscard]] std::string wide_to_utf8(const std::wstring_view input) {
  if (input.empty()) {
    return {};
  }
  if (input.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
    return "<name too long>";
  }

  const auto input_size = static_cast<int>(input.size());
  const int required =
      WideCharToMultiByte(CP_UTF8, 0, input.data(), input_size, nullptr, 0, nullptr, nullptr);
  if (required <= 0) {
    return "<unavailable>";
  }

  std::string output(static_cast<std::size_t>(required), '\0');
  const int converted = WideCharToMultiByte(CP_UTF8, 0, input.data(), input_size, output.data(),
                                            required, nullptr, nullptr);
  return converted == required ? output : std::string("<unavailable>");
}

[[nodiscard]] std::string guid_string(const GUID& guid) {
  wchar_t buffer[40]{};
  const int length = StringFromGUID2(guid, buffer, static_cast<int>(std::size(buffer)));
  return length > 1 ? wide_to_utf8(std::wstring_view(buffer, static_cast<std::size_t>(length - 1)))
                    : std::string("<unknown CLSID>");
}

[[nodiscard]] std::string activation_string(IMFActivate& activation, const GUID& key) {
  wchar_t* allocated = nullptr;
  UINT32 length = 0;
  if (FAILED(activation.GetAllocatedString(key, &allocated, &length))) {
    return {};
  }

  const std::string result = wide_to_utf8(std::wstring_view(allocated, length));
  CoTaskMemFree(allocated);
  return result;
}

[[nodiscard]] GUID codec_subtype(const VideoCodec codec) noexcept {
  switch (codec) {
    case VideoCodec::H264:
      return MFVideoFormat_H264;
    case VideoCodec::Hevc:
      return MFVideoFormat_HEVC;
    case VideoCodec::Av1:
      return MFVideoFormat_AV1;
  }
  return GUID_NULL;
}

[[nodiscard]] HRESULT set_uint32_codec_property(ICodecAPI& codec_api, const GUID& property,
                                                const std::uint32_t value) {
  VARIANT setting{};
  setting.vt = VT_UI4;
  setting.ulVal = value;
  return codec_api.SetValue(&property, &setting);
}

[[nodiscard]] HRESULT set_bool_codec_property(ICodecAPI& codec_api, const GUID& property,
                                              const bool value) {
  VARIANT setting{};
  setting.vt = VT_BOOL;
  setting.boolVal = value ? VARIANT_TRUE : VARIANT_FALSE;
  return codec_api.SetValue(&property, &setting);
}

[[nodiscard]] HRESULT configure_codec_api(IMFTransform& transform, const EncoderSettings& settings,
                                          std::string& failed_stage) {
  ComPtr<ICodecAPI> codec_api;
  HRESULT result = transform.QueryInterface(IID_PPV_ARGS(&codec_api));
  if (FAILED(result)) {
    failed_stage = "The transform does not expose ICodecAPI";
    return result;
  }

  std::uint32_t rate_control = 0;
  switch (settings.rate_control) {
    case RateControl::ConstantBitrate:
      rate_control = eAVEncCommonRateControlMode_CBR;
      break;
    case RateControl::VariableBitrate:
      rate_control = eAVEncCommonRateControlMode_UnconstrainedVBR;
      break;
    case RateControl::Quality:
      rate_control = eAVEncCommonRateControlMode_Quality;
      break;
  }

  result = set_uint32_codec_property(*codec_api.Get(), CODECAPI_AVEncCommonRateControlMode,
                                     rate_control);
  if (FAILED(result)) {
    failed_stage = "The encoder rejected the requested rate-control mode";
    return result;
  }

  if (settings.rate_control == RateControl::Quality) {
    result =
        set_uint32_codec_property(*codec_api.Get(), CODECAPI_AVEncCommonQuality, settings.quality);
    if (FAILED(result)) {
      failed_stage = "The encoder rejected the requested quality value";
      return result;
    }
  } else {
    result = set_uint32_codec_property(*codec_api.Get(), CODECAPI_AVEncCommonMeanBitRate,
                                       static_cast<std::uint32_t>(settings.bitrate));
    if (FAILED(result)) {
      failed_stage = "The encoder rejected the requested bitrate";
      return result;
    }
  }

  if (settings.low_latency) {
    result = set_bool_codec_property(*codec_api.Get(), CODECAPI_AVLowLatencyMode, true);
    if (FAILED(result)) {
      failed_stage = "The encoder does not accept low-latency mode";
      return result;
    }
  }
  return S_OK;
}

[[nodiscard]] HRESULT set_common_video_attributes(IMFMediaType& media_type,
                                                  const EncoderSettings& settings) {
  HRESULT result =
      MFSetAttributeSize(&media_type, MF_MT_FRAME_SIZE, settings.width, settings.height);
  if (SUCCEEDED(result)) {
    result = MFSetAttributeRatio(&media_type, MF_MT_FRAME_RATE, settings.frame_rate_numerator,
                                 settings.frame_rate_denominator);
  }
  if (SUCCEEDED(result)) {
    result = MFSetAttributeRatio(&media_type, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
  }
  if (SUCCEEDED(result)) {
    result = media_type.SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
  }
  return result;
}

[[nodiscard]] ConfigurationProbe probe_configuration(IMFActivate& activation,
                                                     const EncoderSettings& settings,
                                                     IDXGIAdapter1* adapter) {
  ComPtr<IMFTransform> transform;
  HRESULT result = activation.ActivateObject(IID_PPV_ARGS(&transform));
  if (FAILED(result)) {
    return {.detail = "Activation failed: " + hresult_string(result)};
  }

  ComPtr<IMFAttributes> transform_attributes;
  if (SUCCEEDED(transform->GetAttributes(&transform_attributes))) {
    // Hardware MFTs are asynchronous and remain locked until the application opts in.
    static_cast<void>(transform_attributes->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE));
  }

  ComPtr<ID3D11Device> d3d_device;
  ComPtr<IMFDXGIDeviceManager> device_manager;
  if (adapter != nullptr) {
    D3D_FEATURE_LEVEL feature_level{};
    result = D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                               D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                               nullptr, 0, D3D11_SDK_VERSION, &d3d_device, &feature_level, nullptr);
    if (FAILED(result)) {
      transform.Reset();
      static_cast<void>(activation.ShutdownObject());
      return {.detail = "A D3D11 video device could not be created for the adapter: " +
                        hresult_string(result)};
    }

    UINT reset_token = 0;
    result = MFCreateDXGIDeviceManager(&reset_token, &device_manager);
    if (SUCCEEDED(result)) {
      result = device_manager->ResetDevice(d3d_device.Get(), reset_token);
    }
    if (SUCCEEDED(result)) {
      result = transform->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER,
                                         reinterpret_cast<ULONG_PTR>(device_manager.Get()));
    }
    if (FAILED(result) && result != E_NOTIMPL) {
      transform.Reset();
      static_cast<void>(activation.ShutdownObject());
      return {.detail = "The encoder rejected the adapter's D3D11 device manager: " +
                        hresult_string(result)};
    }
  }

  std::string failed_stage;
  result = configure_codec_api(*transform.Get(), settings, failed_stage);
  if (FAILED(result)) {
    transform.Reset();
    static_cast<void>(activation.ShutdownObject());
    return {.detail = failed_stage + ": " + hresult_string(result)};
  }

  ComPtr<IMFMediaType> output_type;
  result = MFCreateMediaType(&output_type);
  if (SUCCEEDED(result)) {
    result = output_type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
  }
  if (SUCCEEDED(result)) {
    result = output_type->SetGUID(MF_MT_SUBTYPE, codec_subtype(settings.codec));
  }
  if (SUCCEEDED(result)) {
    result = set_common_video_attributes(*output_type.Get(), settings);
  }
  if (SUCCEEDED(result)) {
    result =
        output_type->SetUINT32(MF_MT_AVG_BITRATE, static_cast<std::uint32_t>(settings.bitrate));
  }
  if (SUCCEEDED(result)) {
    result = transform->SetOutputType(0, output_type.Get(), 0);
  }
  if (FAILED(result)) {
    transform.Reset();
    static_cast<void>(activation.ShutdownObject());
    return {.detail = "The encoder rejected the output media type: " + hresult_string(result)};
  }

  ComPtr<IMFMediaType> input_type;
  result = MFCreateMediaType(&input_type);
  if (SUCCEEDED(result)) {
    result = input_type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
  }
  if (SUCCEEDED(result)) {
    result = input_type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
  }
  if (SUCCEEDED(result)) {
    result = set_common_video_attributes(*input_type.Get(), settings);
  }
  if (SUCCEEDED(result)) {
    result = input_type->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES, TRUE);
  }
  if (SUCCEEDED(result)) {
    const std::uint64_t sample_size =
        static_cast<std::uint64_t>(settings.width) * settings.height * 3ULL / 2ULL;
    result = input_type->SetUINT32(MF_MT_SAMPLE_SIZE, static_cast<std::uint32_t>(sample_size));
  }
  if (SUCCEEDED(result)) {
    result = input_type->SetUINT32(MF_MT_DEFAULT_STRIDE, settings.width);
  }
  if (SUCCEEDED(result)) {
    result = transform->SetInputType(0, input_type.Get(), 0);
  }

  transform.Reset();
  static_cast<void>(activation.ShutdownObject());
  if (FAILED(result)) {
    return {.detail =
                "The encoder rejected NV12 input at these settings: " + hresult_string(result)};
  }
  return {.supported = true};
}

[[nodiscard]] std::vector<AdapterRecord> enumerate_adapters(EncoderDiscovery& discovery) {
  std::vector<AdapterRecord> result;
  ComPtr<IDXGIFactory1> factory;
  HRESULT status = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
  if (FAILED(status)) {
    discovery.error = make_platform_error(
        EncoderErrorCode::EnumerationFailed, "DXGI could not enumerate graphics adapters.",
        "Install or repair the graphics driver, then run the diagnostic again.",
        hresult_string(status));
    return result;
  }

  for (UINT index = 0;; ++index) {
    ComPtr<IDXGIAdapter1> adapter;
    status = factory->EnumAdapters1(index, &adapter);
    if (status == DXGI_ERROR_NOT_FOUND) {
      break;
    }
    if (FAILED(status)) {
      discovery.warnings.push_back("DXGI stopped adapter enumeration: " + hresult_string(status));
      break;
    }

    DXGI_ADAPTER_DESC1 description{};
    status = adapter->GetDesc1(&description);
    if (FAILED(status)) {
      discovery.warnings.push_back("DXGI could not read an adapter description: " +
                                   hresult_string(status));
      continue;
    }

    AdapterRecord record{
        .identity =
            {
                .name = wide_to_utf8(description.Description),
                .vendor_id = description.VendorId,
                .luid = std::bit_cast<std::uint64_t>(description.AdapterLuid),
                .software = (description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0,
            },
        .luid = description.AdapterLuid,
        .native_adapter = adapter,
    };
    discovery.adapters.push_back(record.identity);
    result.push_back(std::move(record));
  }
  return result;
}

void add_activations(EncoderDiscovery& discovery, const EncoderRequest& request,
                     const AdapterRecord* adapter, const DWORD flags, IMFAttributes* attributes,
                     std::uint32_t& next_rank, std::size_t& successful_enumerations) {
  MFT_REGISTER_TYPE_INFO input_type{MFMediaType_Video, MFVideoFormat_NV12};
  MFT_REGISTER_TYPE_INFO output_type{MFMediaType_Video, codec_subtype(request.settings.codec)};
  IMFActivate** activations = nullptr;
  UINT32 activation_count = 0;
  const HRESULT result = MFTEnum2(MFT_CATEGORY_VIDEO_ENCODER, flags, &input_type, &output_type,
                                  attributes, &activations, &activation_count);
  if (FAILED(result)) {
    const std::string scope = adapter == nullptr ? "software encoder enumeration"
                                                 : adapter->identity.name + " encoder enumeration";
    discovery.warnings.push_back(scope + " failed: " + hresult_string(result));
    return;
  }
  ++successful_enumerations;

  for (UINT32 index = 0; index < activation_count; ++index) {
    IMFActivate* activation = activations[index];
    std::string name = activation_string(*activation, MFT_FRIENDLY_NAME_Attribute);
    if (name.empty()) {
      name = "Unnamed Media Foundation encoder";
    }

    GUID transform_id{};
    const bool has_transform_id =
        SUCCEEDED(activation->GetGUID(MFT_TRANSFORM_CLSID_Attribute, &transform_id));
    const std::string activation_id = has_transform_id ? guid_string(transform_id) : std::string{};
    const auto duplicate = std::ranges::any_of(discovery.candidates, [&](const auto& candidate) {
      const bool same_adapter =
          adapter == nullptr
              ? !candidate.adapter.has_value()
              : candidate.adapter.has_value() && candidate.adapter->luid == adapter->identity.luid;
      const bool same_transform = !activation_id.empty() ? candidate.activation_id == activation_id
                                                         : candidate.name == name;
      return candidate.codec == request.settings.codec && same_adapter && same_transform;
    });
    if (duplicate) {
      activation->Release();
      continue;
    }

    const ConfigurationProbe probe =
        probe_configuration(*activation, request.settings,
                            adapter == nullptr ? nullptr : adapter->native_adapter.Get());
    discovery.candidates.push_back({
        .name = std::move(name),
        .activation_id = activation_id,
        .hardware_url = activation_string(*activation, MFT_ENUM_HARDWARE_URL_Attribute),
        .codec = request.settings.codec,
        .hardware = adapter != nullptr,
        .adapter =
            adapter == nullptr ? std::nullopt : std::optional<AdapterIdentity>(adapter->identity),
        .accepts_configuration = probe.supported,
        .configuration_error = probe.detail,
        .enumeration_rank = next_rank++,
    });
    activation->Release();
  }
  CoTaskMemFree(activations);
}

}  // namespace

EncoderDiscovery discover_media_foundation_encoders(const EncoderRequest& request) {
  EncoderDiscovery discovery;
  discovery.error = validate_settings(request.settings);
  if (discovery.error.code != EncoderErrorCode::None) {
    return discovery;
  }

  ComApartment apartment;
  if (!apartment.available()) {
    discovery.error = make_platform_error(
        EncoderErrorCode::PlatformInitializationFailed, "Windows COM initialization failed.",
        "Restart Naddle; if the problem persists, run the diagnostic in a normal desktop session.",
        hresult_string(apartment.result()));
    return discovery;
  }

  MediaFoundationSession media_foundation;
  if (!media_foundation.started()) {
    discovery.error = make_platform_error(
        EncoderErrorCode::PlatformInitializationFailed, "Media Foundation could not start.",
        "Install Windows media components and restart the computer.",
        hresult_string(media_foundation.result()));
    return discovery;
  }

  const auto adapters = enumerate_adapters(discovery);
  if (discovery.error.code != EncoderErrorCode::None) {
    return discovery;
  }

  std::uint32_t next_rank = 0;
  std::size_t successful_enumerations = 0;
  for (const auto& adapter : adapters) {
    if (adapter.identity.software) {
      continue;
    }

    ComPtr<IMFAttributes> attributes;
    HRESULT result = MFCreateAttributes(&attributes, 1);
    if (SUCCEEDED(result)) {
      result =
          attributes->SetBlob(MFT_ENUM_ADAPTER_LUID, reinterpret_cast<const UINT8*>(&adapter.luid),
                              static_cast<UINT32>(sizeof(adapter.luid)));
    }
    if (FAILED(result)) {
      discovery.warnings.push_back("Could not build the adapter filter for " +
                                   adapter.identity.name + ": " + hresult_string(result));
      continue;
    }

    add_activations(discovery, request, &adapter,
                    MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER, attributes.Get(),
                    next_rank, successful_enumerations);
  }

  if (!request.require_hardware) {
    add_activations(discovery, request, nullptr,
                    MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT | MFT_ENUM_FLAG_SORTANDFILTER,
                    nullptr, next_rank, successful_enumerations);
  }

  if (successful_enumerations == 0) {
    discovery.error = make_platform_error(
        EncoderErrorCode::EnumerationFailed,
        "Media Foundation failed every encoder enumeration request.",
        "Update the GPU driver and confirm Windows media components are installed.",
        discovery.warnings.empty() ? std::string{} : discovery.warnings.back());
  }
  return discovery;
}

}  // namespace naddle::encoding
