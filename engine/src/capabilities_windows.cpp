#include <Windows.h>
#include <audioclient.h>
#include <dxgi1_6.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <iomanip>
#include <naddle/system/capabilities.hpp>
#include <sstream>
#include <string_view>

namespace naddle {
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
  HRESULT result_;
};

class MediaFoundationSession final {
 public:
  MediaFoundationSession() : started_(SUCCEEDED(MFStartup(MF_VERSION))) {}

  ~MediaFoundationSession() {
    if (started_) {
      MFShutdown();
    }
  }

  MediaFoundationSession(const MediaFoundationSession&) = delete;
  MediaFoundationSession& operator=(const MediaFoundationSession&) = delete;

  [[nodiscard]] bool started() const {
    return started_;
  }

 private:
  bool started_{};
};

[[nodiscard]] std::string wide_to_utf8(std::wstring_view input) {
  if (input.empty()) {
    return {};
  }

  const int required = WideCharToMultiByte(CP_UTF8, 0, input.data(), static_cast<int>(input.size()),
                                           nullptr, 0, nullptr, nullptr);
  if (required <= 0) {
    return "<unavailable>";
  }

  std::string output(static_cast<std::size_t>(required), '\0');
  WideCharToMultiByte(CP_UTF8, 0, input.data(), static_cast<int>(input.size()), output.data(),
                      required, nullptr, nullptr);
  return output;
}

void scan_graphics_adapters(SystemCapabilities& capabilities) {
  ComPtr<IDXGIFactory1> factory;
  if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
    capabilities.warnings.emplace_back("DXGI adapter enumeration failed.");
    return;
  }

  for (UINT index = 0;; ++index) {
    ComPtr<IDXGIAdapter1> adapter;
    const HRESULT result = factory->EnumAdapters1(index, &adapter);
    if (result == DXGI_ERROR_NOT_FOUND) {
      break;
    }
    if (FAILED(result)) {
      capabilities.warnings.emplace_back("DXGI returned an adapter error.");
      break;
    }

    DXGI_ADAPTER_DESC1 description{};
    if (FAILED(adapter->GetDesc1(&description))) {
      capabilities.warnings.emplace_back("An adapter description was unavailable.");
      continue;
    }

    capabilities.graphics_adapters.push_back(GraphicsAdapter{
        .name = wide_to_utf8(description.Description),
        .vendor = vendor_name(description.VendorId),
        .vendor_id = description.VendorId,
        .dedicated_video_memory = description.DedicatedVideoMemory,
        .shared_system_memory = description.SharedSystemMemory,
        .software = (description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0,
    });
  }
}

void scan_encoder_type(SystemCapabilities& capabilities, const GUID& subtype,
                       std::string_view codec) {
  MFT_REGISTER_TYPE_INFO input_type{MFMediaType_Video, MFVideoFormat_NV12};
  MFT_REGISTER_TYPE_INFO output_type{MFMediaType_Video, subtype};
  IMFActivate** activations = nullptr;
  UINT32 activation_count = 0;

  const HRESULT result =
      MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER, MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER,
                &input_type, &output_type, &activations, &activation_count);

  if (FAILED(result)) {
    capabilities.warnings.emplace_back(std::string(codec) + " encoder enumeration failed.");
    return;
  }

  for (UINT32 index = 0; index < activation_count; ++index) {
    WCHAR* allocated_name = nullptr;
    UINT32 name_length = 0;
    std::string name = "Unnamed hardware encoder";

    if (SUCCEEDED(activations[index]->GetAllocatedString(MFT_FRIENDLY_NAME_Attribute,
                                                         &allocated_name, &name_length))) {
      name = wide_to_utf8(std::wstring_view(allocated_name, name_length));
      CoTaskMemFree(allocated_name);
    }

    // The same encoder is often registered more than once, for example per adapter or as both a
    // synchronous and asynchronous transform. Report each name once per codec.
    const bool already_listed =
        std::ranges::any_of(capabilities.video_encoders, [&](const VideoEncoder& existing) {
          return existing.codec == codec && existing.name == name;
        });
    if (!already_listed) {
      capabilities.video_encoders.push_back(VideoEncoder{
          .name = std::move(name),
          .codec = std::string(codec),
          .hardware = true,
      });
    }

    activations[index]->Release();
  }

  CoTaskMemFree(activations);
}

void scan_video_encoders(SystemCapabilities& capabilities) {
  MediaFoundationSession media_foundation;
  if (!media_foundation.started()) {
    capabilities.warnings.emplace_back("Media Foundation failed to start.");
    return;
  }

  scan_encoder_type(capabilities, MFVideoFormat_H264, "H.264");
  scan_encoder_type(capabilities, MFVideoFormat_HEVC, "HEVC");
  scan_encoder_type(capabilities, MFVideoFormat_AV1, "AV1");
}

[[nodiscard]] std::uint32_t active_endpoint_count(EDataFlow direction) {
  ComPtr<IMMDeviceEnumerator> enumerator;
  if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                              IID_PPV_ARGS(&enumerator)))) {
    return 0;
  }

  ComPtr<IMMDeviceCollection> devices;
  if (FAILED(enumerator->EnumAudioEndpoints(direction, DEVICE_STATE_ACTIVE, &devices))) {
    return 0;
  }

  UINT count = 0;
  return SUCCEEDED(devices->GetCount(&count)) ? count : 0;
}

void scan_audio_endpoints(SystemCapabilities& capabilities) {
  capabilities.audio.active_outputs = active_endpoint_count(eRender);
  capabilities.audio.active_inputs = active_endpoint_count(eCapture);
}

}  // namespace

SystemCapabilities scan_system_capabilities() {
  SystemCapabilities capabilities;
  ComApartment apartment;

  if (!apartment.available()) {
    capabilities.warnings.emplace_back("Windows COM initialization failed.");
    return capabilities;
  }

  scan_graphics_adapters(capabilities);
  scan_video_encoders(capabilities);
  scan_audio_endpoints(capabilities);
  return capabilities;
}

std::string vendor_name(const std::uint32_t vendor_id) {
  switch (vendor_id) {
    case 0x10DE:
      return "NVIDIA";
    case 0x1002:
    case 0x1022:
      return "AMD";
    case 0x8086:
      return "Intel";
    case 0x1414:
      return "Microsoft";
    default:
      return "Unknown";
  }
}

std::string format_bytes(const std::uint64_t bytes) {
  constexpr std::array<std::string_view, 5> units = {"B", "KiB", "MiB", "GiB", "TiB"};
  double value = static_cast<double>(bytes);
  std::size_t unit_index = 0;
  while (value >= 1024.0 && unit_index + 1 < units.size()) {
    value /= 1024.0;
    ++unit_index;
  }

  std::ostringstream output;
  output << std::fixed << std::setprecision(unit_index == 0 ? 0 : 2) << value << ' '
         << units[unit_index];
  return output.str();
}

}  // namespace naddle
