#include <Windows.h>
#include <dwmapi.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <filesystem>
#include <naddle/capture/detail/source_rules.hpp>
#include <naddle/capture/source_enumerator.hpp>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace naddle::capture {
namespace {

using Microsoft::WRL::ComPtr;

struct DisplayMetadata {
  std::wstring friendly_name;
  std::wstring monitor_path;
};

[[nodiscard]] std::string wide_to_utf8(const std::wstring_view input) {
  if (input.empty()) {
    return {};
  }

  const int required =
      WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, input.data(),
                          static_cast<int>(input.size()), nullptr, 0, nullptr, nullptr);
  if (required <= 0) {
    return "<unavailable>";
  }

  std::string output(static_cast<std::size_t>(required), '\0');
  const int converted = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, input.data(),
                                            static_cast<int>(input.size()), output.data(), required,
                                            nullptr, nullptr);
  return converted == required ? output : "<unavailable>";
}

[[nodiscard]] std::wstring window_text(const HWND window) {
  const int length = GetWindowTextLengthW(window);
  if (length <= 0) {
    return {};
  }

  std::wstring title(static_cast<std::size_t>(length) + 1, L'\0');
  const int copied = GetWindowTextW(window, title.data(), static_cast<int>(title.size()));
  if (copied <= 0) {
    return {};
  }
  title.resize(static_cast<std::size_t>(copied));
  return title;
}

[[nodiscard]] std::wstring window_class_name(const HWND window) {
  std::array<wchar_t, 256> name{};
  const int length = GetClassNameW(window, name.data(), static_cast<int>(name.size()));
  return length > 0 ? std::wstring(name.data(), static_cast<std::size_t>(length)) : std::wstring{};
}

[[nodiscard]] std::string process_name(const std::uint32_t process_id) {
  const HANDLE process =
      OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(process_id));
  if (process == nullptr) {
    return {};
  }

  std::wstring path(32'768, L'\0');
  DWORD size = static_cast<DWORD>(path.size());
  const BOOL queried = QueryFullProcessImageNameW(process, 0, path.data(), &size);
  CloseHandle(process);
  if (queried == FALSE || size == 0) {
    return {};
  }

  path.resize(size);
  return wide_to_utf8(std::filesystem::path(path).filename().wstring());
}

[[nodiscard]] Rectangle window_bounds(const HWND window) {
  RECT bounds{};
  if (FAILED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &bounds, sizeof(bounds))) &&
      GetWindowRect(window, &bounds) == FALSE) {
    return {};
  }

  return Rectangle{
      .left = bounds.left,
      .top = bounds.top,
      .right = bounds.right,
      .bottom = bounds.bottom,
  };
}

[[nodiscard]] bool is_cloaked(const HWND window) {
  DWORD cloaked = 0;
  return SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) &&
         cloaked != 0;
}

[[nodiscard]] bool is_shell_surface(const HWND window, const HWND shell_window,
                                    const std::wstring_view class_name) {
  if (window == shell_window) {
    return true;
  }

  constexpr std::array<std::wstring_view, 4> shell_classes = {
      L"Progman", L"WorkerW", L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"};
  return std::ranges::find(shell_classes, class_name) != shell_classes.end();
}

struct WindowEnumerationContext {
  WindowEnumeration* result{};
  HWND shell_window{};
};

BOOL CALLBACK collect_window(const HWND window, const LPARAM parameter) {
  auto* context = std::bit_cast<WindowEnumerationContext*>(parameter);
  const std::wstring title = window_text(window);
  const std::string title_utf8 = wide_to_utf8(title);
  const std::wstring class_name = window_class_name(window);
  const LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE);
  const LONG_PTR extended_style = GetWindowLongPtrW(window, GWL_EXSTYLE);
  const HWND owner = GetWindow(window, GW_OWNER);
  const Rectangle bounds = window_bounds(window);

  const detail::WindowTraits traits{
      .title = title_utf8,
      .bounds = bounds,
      .visible = IsWindowVisible(window) != FALSE,
      .child_window = (style & WS_CHILD) != 0,
      .tool_window = (extended_style & WS_EX_TOOLWINDOW) != 0,
      .app_window = (extended_style & WS_EX_APPWINDOW) != 0,
      .has_owner = owner != nullptr,
      .cloaked = is_cloaked(window),
      .shell_window = is_shell_surface(window, context->shell_window, class_name),
  };
  if (!detail::is_window_eligible(traits)) {
    return TRUE;
  }

  DWORD process_id = 0;
  GetWindowThreadProcessId(window, &process_id);
  const auto native_handle = static_cast<std::uint64_t>(std::bit_cast<std::uintptr_t>(window));
  context->result->sources.push_back(WindowSource{
      .id = detail::make_window_id(native_handle),
      .title = title_utf8,
      .process_name = process_name(process_id),
      .class_name = wide_to_utf8(class_name),
      .bounds = bounds,
      .native_handle = native_handle,
      .process_id = process_id,
      .minimized = IsIconic(window) != FALSE,
  });
  return TRUE;
}

[[nodiscard]] std::unordered_map<std::wstring, DisplayMetadata> query_display_metadata(
    std::vector<std::string>& warnings) {
  UINT32 path_count = 0;
  UINT32 mode_count = 0;
  LONG status = GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &path_count, &mode_count);
  if (status != ERROR_SUCCESS) {
    warnings.emplace_back("Windows display configuration metadata is unavailable.");
    return {};
  }
  std::vector<DISPLAYCONFIG_PATH_INFO> paths(path_count);
  std::vector<DISPLAYCONFIG_MODE_INFO> modes(mode_count);
  for (int attempt = 0; attempt < 3; ++attempt) {
    status = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &path_count, paths.data(), &mode_count,
                                modes.data(), nullptr);
    if (status != ERROR_INSUFFICIENT_BUFFER) {
      break;
    }
    status = GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &path_count, &mode_count);
    if (status != ERROR_SUCCESS) {
      break;
    }
    paths.resize(path_count);
    modes.resize(mode_count);
  }

  if (status != ERROR_SUCCESS) {
    warnings.emplace_back("Active display paths changed while they were being enumerated.");
    return {};
  }
  paths.resize(path_count);

  std::unordered_map<std::wstring, DisplayMetadata> metadata;
  for (const DISPLAYCONFIG_PATH_INFO& path : paths) {
    DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
    source.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
    source.header.size = sizeof(source);
    source.header.adapterId = path.sourceInfo.adapterId;
    source.header.id = path.sourceInfo.id;
    if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS) {
      continue;
    }

    DISPLAYCONFIG_TARGET_DEVICE_NAME target{};
    target.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
    target.header.size = sizeof(target);
    target.header.adapterId = path.targetInfo.adapterId;
    target.header.id = path.targetInfo.id;
    if (DisplayConfigGetDeviceInfo(&target.header) != ERROR_SUCCESS) {
      continue;
    }

    metadata.insert_or_assign(source.viewGdiDeviceName,
                              DisplayMetadata{
                                  .friendly_name = target.monitorFriendlyDeviceName,
                                  .monitor_path = target.monitorDevicePath,
                              });
  }
  return metadata;
}

[[nodiscard]] std::string make_display_id(const std::wstring_view device_name,
                                          const DisplayMetadata* metadata, bool& used_fallback) {
  if (metadata != nullptr && !metadata->monitor_path.empty()) {
    used_fallback = false;
    return "display:" + wide_to_utf8(metadata->monitor_path);
  }

  used_fallback = true;
  return "display:gdi:" + wide_to_utf8(device_name);
}

[[nodiscard]] DisplayRotation display_rotation(const DXGI_MODE_ROTATION rotation) noexcept {
  switch (rotation) {
    case DXGI_MODE_ROTATION_IDENTITY:
      return DisplayRotation::identity;
    case DXGI_MODE_ROTATION_ROTATE90:
      return DisplayRotation::rotate_90;
    case DXGI_MODE_ROTATION_ROTATE180:
      return DisplayRotation::rotate_180;
    case DXGI_MODE_ROTATION_ROTATE270:
      return DisplayRotation::rotate_270;
    default:
      return DisplayRotation::unspecified;
  }
}

void add_adapter_outputs(const ComPtr<IDXGIAdapter1>& adapter, const std::uint32_t adapter_index,
                         const std::unordered_map<std::wstring, DisplayMetadata>& metadata,
                         DisplayEnumeration& result) {
  DXGI_ADAPTER_DESC1 adapter_description{};
  const std::string adapter_name = SUCCEEDED(adapter->GetDesc1(&adapter_description))
                                       ? wide_to_utf8(adapter_description.Description)
                                       : "Unknown adapter";

  for (UINT output_index = 0;; ++output_index) {
    ComPtr<IDXGIOutput> output;
    const HRESULT enum_result = adapter->EnumOutputs(output_index, &output);
    if (enum_result == DXGI_ERROR_NOT_FOUND) {
      break;
    }
    if (FAILED(enum_result)) {
      result.warnings.emplace_back("DXGI failed while enumerating display outputs.");
      break;
    }

    DXGI_OUTPUT_DESC output_description{};
    if (FAILED(output->GetDesc(&output_description))) {
      result.warnings.emplace_back("A DXGI display description is unavailable.");
      continue;
    }
    if (output_description.AttachedToDesktop == FALSE) {
      continue;
    }

    const std::wstring device_name = output_description.DeviceName;
    const auto metadata_iterator = metadata.find(device_name);
    const DisplayMetadata* display_metadata =
        metadata_iterator == metadata.end() ? nullptr : &metadata_iterator->second;

    DEVMODEW mode{};
    mode.dmSize = static_cast<WORD>(sizeof(mode));
    const bool has_mode =
        EnumDisplaySettingsExW(device_name.c_str(), ENUM_CURRENT_SETTINGS, &mode, 0) != FALSE;
    bool used_fallback = false;
    const RECT& bounds = output_description.DesktopCoordinates;
    const HMONITOR primary = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    result.sources.push_back(DisplaySource{
        .id = make_display_id(device_name, display_metadata, used_fallback),
        .device_name = wide_to_utf8(device_name),
        .display_name = display_metadata == nullptr ? wide_to_utf8(device_name)
                                                    : wide_to_utf8(display_metadata->friendly_name),
        .adapter_name = adapter_name,
        .bounds =
            Rectangle{
                .left = bounds.left,
                .top = bounds.top,
                .right = bounds.right,
                .bottom = bounds.bottom,
            },
        .pixel_width = has_mode ? mode.dmPelsWidth : 0,
        .pixel_height = has_mode ? mode.dmPelsHeight : 0,
        .refresh_rate_numerator = has_mode ? mode.dmDisplayFrequency : 0,
        .refresh_rate_denominator = 1,
        .adapter_index = adapter_index,
        .output_index = output_index,
        .rotation = display_rotation(output_description.Rotation),
        .primary = output_description.Monitor == primary,
        .hardware_id_fallback = used_fallback,
        .native_handle =
            static_cast<std::uint64_t>(std::bit_cast<std::uintptr_t>(output_description.Monitor)),
    });
  }
}

}  // namespace

DisplayEnumeration enumerate_displays() {
  DisplayEnumeration result;
  const auto metadata = query_display_metadata(result.warnings);

  ComPtr<IDXGIFactory1> factory;
  if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
    result.warnings.emplace_back("DXGI display enumeration failed to initialize.");
    return result;
  }

  for (UINT adapter_index = 0;; ++adapter_index) {
    ComPtr<IDXGIAdapter1> adapter;
    const HRESULT enum_result = factory->EnumAdapters1(adapter_index, &adapter);
    if (enum_result == DXGI_ERROR_NOT_FOUND) {
      break;
    }
    if (FAILED(enum_result)) {
      result.warnings.emplace_back("DXGI failed while enumerating graphics adapters.");
      break;
    }
    add_adapter_outputs(adapter, adapter_index, metadata, result);
  }

  std::ranges::sort(result.sources, [](const DisplaySource& left, const DisplaySource& right) {
    if (left.primary != right.primary) {
      return left.primary;
    }
    if (left.bounds.top != right.bounds.top) {
      return left.bounds.top < right.bounds.top;
    }
    if (left.bounds.left != right.bounds.left) {
      return left.bounds.left < right.bounds.left;
    }
    return left.id < right.id;
  });
  return result;
}

WindowEnumeration enumerate_windows() {
  WindowEnumeration result;
  WindowEnumerationContext context{
      .result = &result,
      .shell_window = GetShellWindow(),
  };
  if (EnumWindows(collect_window, std::bit_cast<LPARAM>(&context)) == FALSE) {
    result.warnings.emplace_back("Top-level window enumeration did not complete.");
  }
  return result;
}

}  // namespace naddle::capture
