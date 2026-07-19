#include <Windows.h>
#include <dwmapi.h>

#include <array>
#include <bit>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <naddle/game/foreground.hpp>
#include <optional>
#include <string>
#include <string_view>

namespace naddle::game {
namespace {

struct ExecutableQuery {
  std::filesystem::path path;
  std::uint32_t system_error{};
};

[[nodiscard]] std::string wide_to_utf8(const std::wstring_view input) {
  if (input.empty()) {
    return {};
  }
  const int required =
      WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, input.data(),
                          static_cast<int>(input.size()), nullptr, 0, nullptr, nullptr);
  if (required <= 0) {
    return {};
  }
  std::string output(static_cast<std::size_t>(required), '\0');
  return WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, input.data(),
                             static_cast<int>(input.size()), output.data(), required, nullptr,
                             nullptr) == required
             ? output
             : std::string{};
}

[[nodiscard]] bool ordinal_equal(const std::wstring_view left,
                                 const std::wstring_view right) noexcept {
  if (left.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()) ||
      right.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
    return false;
  }
  return CompareStringOrdinal(left.data(), static_cast<int>(left.size()), right.data(),
                              static_cast<int>(right.size()), TRUE) == CSTR_EQUAL;
}

[[nodiscard]] bool ordinal_starts_with(const std::wstring_view value,
                                       const std::wstring_view prefix) noexcept {
  return value.size() >= prefix.size() && ordinal_equal(value.substr(0, prefix.size()), prefix);
}

[[nodiscard]] ExecutableQuery executable_path(const std::uint32_t process_id) {
  const HANDLE process =
      OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(process_id));
  if (process == nullptr) {
    return {.system_error = GetLastError()};
  }

  std::wstring path(32'768, L'\0');
  DWORD size = static_cast<DWORD>(path.size());
  const BOOL queried = QueryFullProcessImageNameW(process, 0, path.data(), &size);
  const DWORD query_error = queried == FALSE ? GetLastError() : ERROR_SUCCESS;
  CloseHandle(process);
  if (queried == FALSE || size == 0) {
    return {.system_error = query_error};
  }
  path.resize(size);
  return {.path = std::filesystem::path(path)};
}

[[nodiscard]] WindowBounds window_bounds(const HWND window) {
  RECT bounds{};
  if (FAILED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &bounds, sizeof(bounds))) &&
      GetWindowRect(window, &bounds) == FALSE) {
    return {};
  }
  return {.left = bounds.left, .top = bounds.top, .right = bounds.right, .bottom = bounds.bottom};
}

[[nodiscard]] bool is_cloaked(const HWND window) {
  DWORD cloaked = 0;
  return SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) &&
         cloaked != 0;
}

[[nodiscard]] std::wstring window_class(const HWND window) {
  std::array<wchar_t, 256> name{};
  const int length = GetClassNameW(window, name.data(), static_cast<int>(name.size()));
  return length > 0 ? std::wstring(name.data(), static_cast<std::size_t>(length)) : std::wstring{};
}

[[nodiscard]] bool is_shell_surface(const HWND window, const std::wstring_view class_name) {
  if (window == GetShellWindow()) {
    return true;
  }
  constexpr std::array<std::wstring_view, 4> classes = {L"Progman", L"WorkerW", L"Shell_TrayWnd",
                                                        L"Shell_SecondaryTrayWnd"};
  for (const std::wstring_view candidate : classes) {
    if (ordinal_equal(class_name, candidate)) {
      return true;
    }
  }
  return false;
}

[[nodiscard]] bool is_naddle_process(const std::uint32_t process_id,
                                     const std::wstring_view filename) {
  if (process_id == GetCurrentProcessId()) {
    return true;
  }
  return ordinal_equal(filename, L"naddle.exe") || ordinal_starts_with(filename, L"naddle-");
}

[[nodiscard]] bool is_system_process(const std::uint32_t process_id,
                                     const std::wstring_view filename) {
  if (process_id <= 4) {
    return true;
  }
  constexpr std::array<std::wstring_view, 11> excluded = {
      L"applicationframehost.exe",
      L"csrss.exe",
      L"dwm.exe",
      L"explorer.exe",
      L"lockapp.exe",
      L"searchhost.exe",
      L"shellexperiencehost.exe",
      L"startmenuexperiencehost.exe",
      L"taskhostw.exe",
      L"textinputhost.exe",
      L"winlogon.exe",
  };
  for (const std::wstring_view candidate : excluded) {
    if (ordinal_equal(filename, candidate)) {
      return true;
    }
  }
  return false;
}

[[nodiscard]] bool is_fullscreen(const HWND window, const WindowBounds& bounds) {
  const HMONITOR monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
  MONITORINFO info{.cbSize = sizeof(info)};
  if (monitor == nullptr || GetMonitorInfoW(monitor, &info) == FALSE) {
    return false;
  }
  constexpr std::int32_t tolerance = 2;
  return bounds.left <= info.rcMonitor.left + tolerance &&
         bounds.top <= info.rcMonitor.top + tolerance &&
         bounds.right >= info.rcMonitor.right - tolerance &&
         bounds.bottom >= info.rcMonitor.bottom - tolerance;
}

}  // namespace

ForegroundInspection inspect_foreground_application() {
  const HWND window = GetForegroundWindow();
  if (window == nullptr) {
    return {.ignore_reason = ForegroundIgnoreReason::no_foreground_window};
  }

  DWORD process_id = 0;
  GetWindowThreadProcessId(window, &process_id);
  const WindowBounds bounds = window_bounds(window);
  const LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE);
  const LONG_PTR extended_style = GetWindowLongPtrW(window, GWL_EXSTYLE);
  const std::wstring class_name = window_class(window);
  const HWND owner = GetWindow(window, GW_OWNER);
  const ExecutableQuery executable = executable_path(process_id);
  const std::wstring filename = executable.path.filename().native();

  const ForegroundWindowTraits traits{
      .bounds = bounds,
      .has_window = true,
      .visible = IsWindowVisible(window) != FALSE,
      .child_window = (style & WS_CHILD) != 0 || GetAncestor(window, GA_ROOT) != window,
      .tool_window = (extended_style & WS_EX_TOOLWINDOW) != 0,
      .cloaked = is_cloaked(window),
      .has_owner = owner != nullptr,
      .app_window = (extended_style & WS_EX_APPWINDOW) != 0,
      .shell_surface = is_shell_surface(window, class_name),
      .naddle_process = is_naddle_process(process_id, filename),
      .system_process = is_system_process(process_id, filename),
      .executable_available = !executable.path.empty(),
  };
  const ForegroundIgnoreReason reason = foreground_ignore_reason(traits);
  if (reason != ForegroundIgnoreReason::none) {
    return {.ignore_reason = reason, .system_error = executable.system_error};
  }

  return {
      .application =
          ForegroundApplication{
              .executable_path = executable.path,
              .executable_filename = wide_to_utf8(filename),
              .window_bounds = bounds,
              .native_window_handle =
                  static_cast<std::uint64_t>(std::bit_cast<std::uintptr_t>(window)),
              .process_id = process_id,
              .fullscreen = is_fullscreen(window, bounds),
          },
  };
}

}  // namespace naddle::game
