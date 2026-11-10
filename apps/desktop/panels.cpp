#include "panels.hpp"
#include "theme.hpp"

#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cwctype>
#include <filesystem>
#include <map>
#include <optional>
#include <naddle/config/configuration_store.hpp>
#include <naddle/config/profiles.hpp>
#include <naddle/config/settings.hpp>
#include <naddle/core/version.hpp>
#include <naddle/capture/source_enumerator.hpp>
#include <naddle/library/catalog.hpp>
#include <naddle/library/catalog_store.hpp>
#include <naddle/media/clip_editor.hpp>
#include <naddle/media/matroska_validator.hpp>
#include <naddle/media/mp4_export.hpp>
#include <naddle/media/thumbnail.hpp>
#include <naddle/service/ipc.hpp>
#include <naddle/service/protocol.hpp>
#include <naddle/system/capabilities.hpp>
#include <naddle/update/release.hpp>
#include <naddle/voice/capability.hpp>
#include <string>
#include <utility>
#include <vector>

namespace naddle::desktop {
namespace {

constexpr int id_fps = 1001;
constexpr int id_bitrate = 1002;
constexpr int id_encoder = 1003;
constexpr int id_system_audio = 1004;
constexpr int id_microphone = 1005;
constexpr int id_segment = 1006;
constexpr int id_resolution = 1007;
constexpr int id_voice_process = 1008;
constexpr int id_save = 1010;
constexpr int id_profile = 1011;
constexpr int id_capture_mode = 1012;
constexpr int id_capture_target = 1013;
constexpr int id_privacy = 1014;
constexpr int id_library_budget = 1015;
constexpr int id_free_space_reserve = 1016;
constexpr int id_excluded_apps = 1017;
constexpr int id_codec = 1018;
constexpr int id_cpu_warning = 1019;
constexpr int id_storage_directory = 1020;
constexpr int id_browse_storage = 1021;
constexpr int id_profiles = 1022;

constexpr int id_profile_list = 4001;
constexpr int id_profile_name = 4002;
constexpr int id_profile_match = 4003;
constexpr int id_profile_executable = 4004;
constexpr int id_profile_add = 4005;
constexpr int id_profile_save = 4006;
constexpr int id_profile_remove = 4007;
constexpr int id_profile_copy_settings = 4008;
constexpr int id_profile_snapshot = 4009;

constexpr int id_update_check = 3001;
constexpr int id_update_status = 3002;
constexpr int id_update_download = 3003;
constexpr int id_update_install = 3004;
constexpr int id_update_rollback = 3005;

constexpr int id_list = 2001;
constexpr int id_refresh = 2010;
constexpr int id_open_folder = 2011;
constexpr int id_export = 2012;
constexpr int id_trim = 2013;
constexpr int id_delete = 2014;
constexpr int id_play = 2015;
constexpr int id_preview = 2016;
constexpr int id_trim_in = 2017;
constexpr int id_trim_out = 2018;
constexpr int id_system_on = 2030;
constexpr int id_system_gain = 2031;
constexpr int id_microphone_on = 2032;
constexpr int id_microphone_gain = 2033;
constexpr int id_voice_on = 2034;
constexpr int id_voice_gain = 2035;
constexpr int id_status = 2020;

HWND g_settings_window = nullptr;
HWND g_profiles_window = nullptr;
HWND g_library_window = nullptr;
HWND g_updates_window = nullptr;
std::string g_update_version;
std::string g_update_url;
std::string g_update_staged;
HFONT g_font = nullptr;
std::vector<std::string> g_capture_target_ids;

[[nodiscard]] std::filesystem::path naddle_directory() {
  std::filesystem::path directory;
  wchar_t* profile = nullptr;
  std::size_t length = 0;
  if (_wdupenv_s(&profile, &length, L"USERPROFILE") == 0 && profile != nullptr) {
    directory = std::filesystem::path(profile) / L"Videos" / L"Naddle";
    free(profile);
  }
  if (directory.empty()) {
    directory = std::filesystem::temp_directory_path() / "Naddle";
  }
  return directory;
}

[[nodiscard]] std::filesystem::path configuration_path() {
  return naddle_directory() / "config.naddle";
}

enum class ApplySettingsResult { applied, recorder_unavailable, rejected };

// Revisions belong to the persistent settings document rather than a Studio process. Use a high,
// monotonic range so reopening Studio cannot collide with its previous IPC requests or the host's
// startup revision.
[[nodiscard]] ApplySettingsResult apply_saved_settings_to_host() {
  static std::atomic_uint64_t next_request_id{0x8000'0000'0000'0001ULL};
  const std::uint64_t request_id = next_request_id.fetch_add(1);
  const std::uint64_t revision = 0x4000'0000'0000'0000ULL + GetTickCount64();
  const service::RecorderPipeClient client;
  const auto result = client.request(service::make_apply_settings(request_id, revision));
  if (result.error == service::IpcError::server_not_found) {
    return ApplySettingsResult::recorder_unavailable;
  }
  if (!result.response.has_value()) {
    return ApplySettingsResult::rejected;
  }
  const auto command = service::parse_command_result(*result.response);
  return command.has_value() && command->code == service::CommandCode::success
             ? ApplySettingsResult::applied
             : ApplySettingsResult::rejected;
}

[[nodiscard]] std::filesystem::path clips_directory() {
  const config::ConfigurationStore store(configuration_path());
  const auto configured = store.load().document.settings.replay.storage_directory;
  const auto directory = configured.empty() ? naddle_directory() / "clips" : configured;
  std::error_code error;
  std::filesystem::create_directories(directory, error);
  return directory;
}

[[nodiscard]] std::wstring widen(const std::string& text) {
  if (text.empty()) {
    return {};
  }
  const int required = MultiByteToWideChar(CP_UTF8, 0, text.data(),
                                           static_cast<int>(text.size()), nullptr, 0);
  std::wstring output(static_cast<std::size_t>(std::max(required, 0)), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), output.data(),
                      required);
  return output;
}

[[nodiscard]] std::string narrow(const std::wstring& text) {
  if (text.empty()) {
    return {};
  }
  const int required = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                           nullptr, 0, nullptr, nullptr);
  std::string output(static_cast<std::size_t>(std::max(required, 0)), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), output.data(),
                      required, nullptr, nullptr);
  return output;
}

[[nodiscard]] std::wstring read_text(const HWND control) {
  const int length = GetWindowTextLengthW(control);
  std::wstring text(static_cast<std::size_t>(std::max(length, 0)), L'\0');
  GetWindowTextW(control, text.data(), length + 1);
  return text;
}

// All panel coordinates are written in 96-DPI units and scaled to the window's actual DPI. Without
// this the panels laid out at fixed pixel sizes and clipped their own controls on scaled displays.
[[nodiscard]] int scaled(const HWND window, const int value) {
  return MulDiv(value, static_cast<int>(GetDpiForWindow(window)), 96);
}

void ensure_font(const HWND window) {
  if (g_font != nullptr) {
    DeleteObject(g_font);
  }
  g_font = CreateFontW(-scaled(window, 12), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                       DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                       DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
}

HWND make_label(const HWND parent, const wchar_t* text, const int x, const int y, const int width) {
  const HWND control = CreateWindowExW(
      0, L"STATIC", text, WS_CHILD | WS_VISIBLE | SS_CENTERIMAGE, scaled(parent, x),
      scaled(parent, y), scaled(parent, width), scaled(parent, 24), parent, nullptr,
      GetModuleHandleW(nullptr), nullptr);
  SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
  return control;
}

HWND make_control(const HWND parent, const wchar_t* klass, const wchar_t* text, const DWORD style,
                  const int x, const int y, const int width, const int height, const int id) {
  // Push buttons are owner-drawn so they can follow a dark theme; checkboxes keep their native
  // glyph and are coloured through WM_CTLCOLORSTATIC instead. The button type lives in the low
  // nibble as a value, not as independent flags, so it must be compared rather than masked.
  DWORD effective = style;
  if (klass == std::wstring_view(L"BUTTON")) {
    const DWORD type = style & BS_TYPEMASK;
    if (type == BS_PUSHBUTTON || type == BS_DEFPUSHBUTTON) {
      effective = (style & ~static_cast<DWORD>(BS_TYPEMASK)) | BS_OWNERDRAW;
    }
  }
  const HWND control = CreateWindowExW(
      klass == std::wstring_view(L"EDIT") ? WS_EX_CLIENTEDGE : 0, klass, text,
      WS_CHILD | WS_VISIBLE | effective, scaled(parent, x), scaled(parent, y), scaled(parent, width),
      scaled(parent, height), parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
      GetModuleHandleW(nullptr), nullptr);
  SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
  apply_control_theme(control);
  return control;
}

// Sizes a panel so its scaled content fits, accounting for the frame at the window's DPI.
void size_panel_to_content(const HWND window, const int content_width, const int content_height) {
  RECT rect{0, 0, scaled(window, content_width), scaled(window, content_height)};
  AdjustWindowRectExForDpi(&rect, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, FALSE, 0,
                           GetDpiForWindow(window));
  SetWindowPos(window, nullptr, 0, 0, rect.right - rect.left, rect.bottom - rect.top,
               SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

[[nodiscard]] std::filesystem::path updater_path() {
  std::wstring executable(32768, L'\0');
  const DWORD length = GetModuleFileNameW(nullptr, executable.data(),
                                          static_cast<DWORD>(executable.size()));
  if (length == 0 || length == executable.size()) {
    return {};
  }
  executable.resize(length);
  return std::filesystem::path(executable).replace_filename(L"naddle-updater.exe");
}

// The updater is invoked only after an explicit button click. Capture its small JSON response so
// the Studio can show the outcome without opening a command window or changing any files.
[[nodiscard]] std::optional<std::string> run_updater_command(const std::wstring_view arguments) {
  const auto updater = updater_path();
  if (updater.empty() || !std::filesystem::is_regular_file(updater)) {
    return std::nullopt;
  }

  SECURITY_ATTRIBUTES attributes{.nLength = sizeof(SECURITY_ATTRIBUTES), .bInheritHandle = TRUE};
  HANDLE read_pipe = nullptr;
  HANDLE write_pipe = nullptr;
  if (CreatePipe(&read_pipe, &write_pipe, &attributes, 0) == FALSE ||
      SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0) == FALSE) {
    if (read_pipe != nullptr) CloseHandle(read_pipe);
    if (write_pipe != nullptr) CloseHandle(write_pipe);
    return std::nullopt;
  }

  std::wstring command = L"\"" + updater.wstring() + L"\" " + std::wstring(arguments);
  STARTUPINFOW startup{.cb = sizeof(STARTUPINFOW), .dwFlags = STARTF_USESHOWWINDOW | STARTF_USESTDHANDLES,
                       .wShowWindow = SW_HIDE, .hStdOutput = write_pipe, .hStdError = write_pipe};
  PROCESS_INFORMATION process{};
  const BOOL started = CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE,
                                      CREATE_NO_WINDOW, nullptr, updater.parent_path().c_str(),
                                      &startup, &process);
  CloseHandle(write_pipe);
  if (started == FALSE) {
    CloseHandle(read_pipe);
    return std::nullopt;
  }

  const DWORD wait_result = WaitForSingleObject(process.hProcess, 10000);
  if (wait_result == WAIT_TIMEOUT) {
    TerminateProcess(process.hProcess, EXIT_FAILURE);
  }
  if (wait_result != WAIT_OBJECT_0) {
    CloseHandle(read_pipe);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return std::nullopt;
  }

  std::string output;
  char buffer[512];
  DWORD read = 0;
  while (ReadFile(read_pipe, buffer, sizeof(buffer), &read, nullptr) != FALSE && read != 0) {
    output.append(buffer, read);
  }
  DWORD exit_code = EXIT_FAILURE;
  GetExitCodeProcess(process.hProcess, &exit_code);
  CloseHandle(read_pipe);
  CloseHandle(process.hThread);
  CloseHandle(process.hProcess);
  if (exit_code != EXIT_SUCCESS) {
    return std::nullopt;
  }
  return output;
}

[[nodiscard]] std::string json_field(const std::string_view input, const std::string_view key) {
  const std::string needle = "\"" + std::string(key) + "\":\"";
  const auto start = input.find(needle);
  if (start == std::string_view::npos) {
    return {};
  }
  const auto value = start + needle.size();
  const auto end = input.find('"', value);
  return end == std::string_view::npos ? std::string{} : std::string(input.substr(value, end - value));
}

[[nodiscard]] bool json_true(const std::string_view input, const std::string_view key) {
  return input.find("\"" + std::string(key) + "\":true") != std::string_view::npos;
}

// ---- Updates window ----------------------------------------------------------------------------

void build_updates_controls(const HWND window) {
  ensure_font(window);
  make_label(window, L"Updates are checked only when you press this button.", 20, 18, 440);
  make_label(window, L"Naddle never downloads or installs an update automatically.", 20, 46, 440);
  make_label(window, L"Packages are unsigned; Windows may show a warning.", 20, 74, 440);
  make_control(window, L"BUTTON", L"Check GitHub Releases", BS_DEFPUSHBUTTON, 20, 112, 440, 32,
               id_update_check);
  const HWND download = make_control(window, L"BUTTON", L"Download selected update", BS_PUSHBUTTON, 20,
                                     152, 440, 32, id_update_download);
  EnableWindow(download, FALSE);
  const HWND install = make_control(window, L"BUTTON", L"Install downloaded update", BS_PUSHBUTTON, 20,
                                    192, 440, 32, id_update_install);
  EnableWindow(install, FALSE);
  make_control(window, L"BUTTON", L"Rollback last installed update", BS_PUSHBUTTON, 20, 232, 440, 32,
               id_update_rollback);
  make_control(window, L"STATIC", L"No check has been run in this Studio session.", SS_LEFT, 20, 278,
               440, 56, id_update_status);
  size_panel_to_content(window, 480, 354);
}

void check_for_update(const HWND window) {
  const HWND status = GetDlgItem(window, id_update_status);
  SetWindowTextW(status, L"Checking GitHub Releases…");
  EnableWindow(GetDlgItem(window, id_update_check), FALSE);
  const auto response = run_updater_command(L"--check");
  EnableWindow(GetDlgItem(window, id_update_check), TRUE);
  if (!response.has_value()) {
    g_update_version.clear();
    g_update_url.clear();
    g_update_staged.clear();
    EnableWindow(GetDlgItem(window, id_update_download), FALSE);
    EnableWindow(GetDlgItem(window, id_update_install), FALSE);
    SetWindowTextW(status, L"Could not check GitHub Releases. Your installed Naddle was not changed.");
    return;
  }
  if (!json_true(*response, "available")) {
    g_update_version.clear();
    g_update_url.clear();
    g_update_staged.clear();
    EnableWindow(GetDlgItem(window, id_update_download), FALSE);
    EnableWindow(GetDlgItem(window, id_update_install), FALSE);
    const std::string warning = json_field(*response, "warning");
    SetWindowTextW(status, widen(warning.empty() ? "No usable release package is published yet." : warning).c_str());
    return;
  }
  g_update_version = json_field(*response, "version");
  g_update_url = json_field(*response, "asset_url");
  EnableWindow(GetDlgItem(window, id_update_download), !g_update_url.empty());
  EnableWindow(GetDlgItem(window, id_update_install), FALSE);
  std::wstring message = L"Version " + widen(g_update_version) +
                         L" is available. It has not been downloaded or installed. "
                         L"Downloading, upgrading, and downgrading will each require your confirmation.";
  SetWindowTextW(status, message.c_str());
}

void download_selected_update(const HWND window) {
  if (g_update_url.empty()) return;
  const std::wstring confirmation = L"Download Naddle " + widen(g_update_version) +
                                    L" from GitHub Releases?\n\nThis downloads an unsigned ZIP only. "
                                    L"It will not install, upgrade, downgrade, or stop recording.";
  if (MessageBoxW(window, confirmation.c_str(), L"Confirm download", MB_OKCANCEL | MB_ICONWARNING) != IDOK) {
    return;
  }
  const HWND status = GetDlgItem(window, id_update_status);
  SetWindowTextW(status, L"Downloading the selected update…");
  EnableWindow(GetDlgItem(window, id_update_download), FALSE);
  const std::wstring arguments = L"--download \"" + widen(g_update_url) + L"\" --confirm";
  const auto response = run_updater_command(arguments);
  EnableWindow(GetDlgItem(window, id_update_download), TRUE);
  if (!response.has_value()) {
    SetWindowTextW(status, L"Download failed. Your installed Naddle was not changed.");
    return;
  }
  g_update_staged = json_field(*response, "staged");
  EnableWindow(GetDlgItem(window, id_update_install), !g_update_staged.empty());
  SetWindowTextW(status, L"The ZIP was downloaded and staged. It has not been installed or applied.");
}

void install_staged_update(const HWND window) {
  if (g_update_staged.empty()) return;
  const auto direction = update::select_direction(naddle::version, g_update_version);
  const wchar_t* action = direction == update::UpdateDirection::downgrade ? L"Downgrade" : L"Upgrade";
  const std::wstring message = std::wstring(action) + L" Naddle from " + widen(std::string(naddle::version)) +
                               L" to " + widen(g_update_version) +
                               L"?\n\nThe Recorder Host will stop only after you confirm. Naddle will snapshot its application files for rollback. Clips and settings are not changed.";
  if (MessageBoxW(window, message.c_str(), std::wstring(L"Confirm ").append(action).c_str(),
                  MB_OKCANCEL | MB_ICONWARNING) != IDOK) return;
  const auto response = run_updater_command(L"--install \"" + widen(g_update_staged) + L"\" --confirm");
  SetWindowTextW(GetDlgItem(window, id_update_status), response.has_value()
      ? L"Update installed. Use Rollback to restore the previous application files."
      : L"Install failed. Naddle attempted to restore its previous application files.");
}

void rollback_update(const HWND window) {
  if (MessageBoxW(window, L"Restore the previous Naddle application files?\n\nThe Recorder Host will stop only after you confirm. Clips and settings are not changed.",
                  L"Confirm rollback", MB_OKCANCEL | MB_ICONWARNING) != IDOK) return;
  const auto response = run_updater_command(L"--rollback --confirm");
  SetWindowTextW(GetDlgItem(window, id_update_status), response.has_value()
      ? L"Rollback completed. The previous application files were restored."
      : L"Rollback could not be completed. Your clips and settings were not changed.");
}

LRESULT CALLBACK updates_procedure(const HWND window, const UINT message, const WPARAM wparam,
                                   const LPARAM lparam) {
  switch (message) {
    case WM_CREATE:
      build_updates_controls(window);
      return 0;
    case WM_COMMAND:
      if (LOWORD(wparam) == id_update_check && HIWORD(wparam) == BN_CLICKED) {
        check_for_update(window);
      } else if (LOWORD(wparam) == id_update_download && HIWORD(wparam) == BN_CLICKED) {
        download_selected_update(window);
      } else if (LOWORD(wparam) == id_update_install && HIWORD(wparam) == BN_CLICKED) {
        install_staged_update(window);
      } else if (LOWORD(wparam) == id_update_rollback && HIWORD(wparam) == BN_CLICKED) {
        rollback_update(window);
      }
      return 0;
    case WM_CTLCOLORDLG:
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
      if (const HBRUSH brush = handle_control_colour(message, wparam); brush != nullptr) {
        return reinterpret_cast<LRESULT>(brush);
      }
      return DefWindowProcW(window, message, wparam, lparam);
    case WM_DRAWITEM:
      if (const auto* item = reinterpret_cast<const DRAWITEMSTRUCT*>(lparam); item != nullptr) {
        draw_themed_button(*item);
      }
      return TRUE;
    case WM_CLOSE:
      DestroyWindow(window);
      return 0;
    case WM_DESTROY:
      g_updates_window = nullptr;
      g_update_version.clear();
      g_update_url.clear();
      g_update_staged.clear();
      return 0;
    default:
      return DefWindowProcW(window, message, wparam, lparam);
  }
}

// ---- Settings window ---------------------------------------------------------------------------

[[nodiscard]] CaptureMode selected_capture_mode(const HWND window) {
  const auto selection = SendMessageW(GetDlgItem(window, id_capture_mode), CB_GETCURSEL, 0, 0);
  switch (selection) {
    case 1:
      return CaptureMode::window;
    case 2:
      return CaptureMode::display;
    default:
      return CaptureMode::automatic_game;
  }
}

void populate_capture_targets(const HWND window, const CaptureMode mode,
                              const std::string_view selected_id = {}) {
  const HWND target = GetDlgItem(window, id_capture_target);
  SendMessageW(target, CB_RESETCONTENT, 0, 0);
  g_capture_target_ids.clear();
  if (mode == CaptureMode::automatic_game) {
    SendMessageW(target, CB_ADDSTRING, 0,
                 reinterpret_cast<LPARAM>(L"Chooses the eligible foreground game"));
    SendMessageW(target, CB_SETCURSEL, 0, 0);
    EnableWindow(target, FALSE);
    return;
  }

  EnableWindow(target, TRUE);
  const auto add_target = [&](const std::string& id, std::wstring label) {
    const int index = static_cast<int>(g_capture_target_ids.size());
    g_capture_target_ids.push_back(id);
    SendMessageW(target, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
    if (id == selected_id) {
      SendMessageW(target, CB_SETCURSEL, static_cast<WPARAM>(index), 0);
    }
  };
  if (mode == CaptureMode::window) {
    for (const capture::WindowSource& source : capture::enumerate_windows().sources) {
      add_target(source.id, widen(source.process_name) + L" — " + widen(source.title));
    }
  } else {
    for (const capture::DisplaySource& source : capture::enumerate_displays().sources) {
      std::wstring label = widen(source.display_name) + L" (" +
                           std::to_wstring(source.pixel_width) + L" x " +
                           std::to_wstring(source.pixel_height) + L")";
      if (source.primary) {
        label += L" — primary";
      }
      add_target(source.id, std::move(label));
    }
  }
  if (SendMessageW(target, CB_GETCURSEL, 0, 0) == CB_ERR && !g_capture_target_ids.empty()) {
    SendMessageW(target, CB_SETCURSEL, 0, 0);
  }
}

[[nodiscard]] std::vector<std::string> parse_exclusions(const std::wstring& text) {
  std::vector<std::string> names;
  std::size_t start = 0;
  while (start <= text.size()) {
    const std::size_t comma = text.find(L',', start);
    std::wstring name = text.substr(start, comma == std::wstring::npos ? std::wstring::npos
                                                                         : comma - start);
    const auto first = std::find_if_not(name.begin(), name.end(), [](const wchar_t character) {
      return std::iswspace(character) != 0;
    });
    const auto last = std::find_if_not(name.rbegin(), name.rend(), [](const wchar_t character) {
      return std::iswspace(character) != 0;
    }).base();
    if (first < last) {
      names.push_back(narrow(std::wstring(first, last)));
    }
    if (comma == std::wstring::npos) {
      break;
    }
    start = comma + 1;
  }
  return names;
}

[[nodiscard]] std::wstring join_exclusions(const std::vector<std::string>& names) {
  std::wstring result;
  for (const std::string& name : names) {
    if (!result.empty()) {
      result += L", ";
    }
    result += widen(name);
  }
  return result;
}

void load_settings_into_controls(const HWND window) {
  const config::ConfigurationStore store(configuration_path());
  const auto document = store.load().document;
  const AppSettings& settings = document.settings;

  SetWindowTextW(GetDlgItem(window, id_fps),
                 std::to_wstring(settings.video.frames_per_second).c_str());
  SetWindowTextW(GetDlgItem(window, id_bitrate),
                 std::to_wstring(settings.video.bitrate_bits_per_second / 1'000'000).c_str());
  SetWindowTextW(GetDlgItem(window, id_segment),
                 std::to_wstring(settings.replay.segment_duration_seconds).c_str());
  const HWND encoder = GetDlgItem(window, id_encoder);
  const int selection = static_cast<int>(settings.video.encoder);
  SendMessageW(encoder, CB_SETCURSEL, static_cast<WPARAM>(selection), 0);
  SendMessageW(GetDlgItem(window, id_codec), CB_SETCURSEL,
               static_cast<WPARAM>(settings.video.codec), 0);
  SendMessageW(GetDlgItem(window, id_system_audio), BM_SETCHECK,
               settings.audio.game_track ? BST_CHECKED : BST_UNCHECKED, 0);
  SendMessageW(GetDlgItem(window, id_microphone), BM_SETCHECK,
               settings.audio.microphone_track ? BST_CHECKED : BST_UNCHECKED, 0);
  SendMessageW(GetDlgItem(window, id_profile), CB_SETCURSEL,
               static_cast<WPARAM>(settings.resource_profile == ResourceProfile::full), 0);
  SendMessageW(GetDlgItem(window, id_capture_mode), CB_SETCURSEL,
               static_cast<WPARAM>(settings.capture_mode), 0);
  SendMessageW(GetDlgItem(window, id_privacy), CB_SETCURSEL,
               static_cast<WPARAM>(settings.focus_privacy_mode), 0);
  SetWindowTextW(GetDlgItem(window, id_library_budget),
                 std::to_wstring(settings.library_budget_bytes / (1024ULL * 1024ULL * 1024ULL)).c_str());
  SetWindowTextW(GetDlgItem(window, id_free_space_reserve),
                 std::to_wstring(settings.replay.minimum_free_space_bytes /
                                 (1024ULL * 1024ULL * 1024ULL)).c_str());
  SetWindowTextW(GetDlgItem(window, id_excluded_apps), join_exclusions(settings.excluded_executables).c_str());
  SetWindowTextW(GetDlgItem(window, id_storage_directory),
                 (settings.replay.storage_directory.empty() ? naddle_directory() / "clips"
                                                            : settings.replay.storage_directory)
                     .wstring().c_str());

  // The resolution list is a ceiling; an unrecognised custom size falls back to the native entry.
  int resolution_index = 0;
  if (settings.video.width == 1920 && settings.video.height == 1080) {
    resolution_index = 1;
  } else if (settings.video.width == 2560 && settings.video.height == 1440) {
    resolution_index = 2;
  } else if (settings.video.width == 3840 && settings.video.height == 2160) {
    resolution_index = 3;
  }
  SendMessageW(GetDlgItem(window, id_resolution), CB_SETCURSEL,
               static_cast<WPARAM>(resolution_index), 0);
  SetWindowTextW(GetDlgItem(window, id_voice_process),
                 widen(settings.audio.voice_chat_process).c_str());
  populate_capture_targets(window, settings.capture_mode, settings.capture_target_id);
  SetWindowTextW(GetDlgItem(window, id_cpu_warning),
                 settings.video.encoder == EncoderPreference::cpu
                     ? L"CPU encoding is selected: higher CPU use and dropped frames are possible."
                     : L"");
}

void save_settings_from_controls(const HWND window) {
  const config::ConfigurationStore store(configuration_path());
  config::ConfigurationDocument document = store.load().document;

  const auto to_uint = [](const std::wstring& text, const std::uint32_t fallback) {
    wchar_t* end = nullptr;
    const unsigned long value = std::wcstoul(text.c_str(), &end, 10);
    return value == 0 ? fallback : static_cast<std::uint32_t>(value);
  };
  const auto to_gib = [](const std::wstring& text, const std::uint64_t fallback) {
    wchar_t* end = nullptr;
    const unsigned long long value = std::wcstoull(text.c_str(), &end, 10);
    return value == 0 ? fallback : static_cast<std::uint64_t>(value) * 1024ULL * 1024ULL * 1024ULL;
  };

  document.settings.video.frames_per_second =
      to_uint(read_text(GetDlgItem(window, id_fps)), 60);
  document.settings.video.bitrate_bits_per_second =
      to_uint(read_text(GetDlgItem(window, id_bitrate)), 20) * 1'000'000;
  document.settings.replay.segment_duration_seconds =
      to_uint(read_text(GetDlgItem(window, id_segment)), 2);
  const auto encoder = SendMessageW(GetDlgItem(window, id_encoder), CB_GETCURSEL, 0, 0);
  if (encoder != CB_ERR) {
    document.settings.video.encoder = static_cast<EncoderPreference>(encoder);
  }
  const auto codec = SendMessageW(GetDlgItem(window, id_codec), CB_GETCURSEL, 0, 0);
  if (codec != CB_ERR) {
    document.settings.video.codec = static_cast<CodecPreference>(codec);
  }
  document.settings.audio.game_track =
      SendMessageW(GetDlgItem(window, id_system_audio), BM_GETCHECK, 0, 0) == BST_CHECKED;
  document.settings.audio.microphone_track =
      SendMessageW(GetDlgItem(window, id_microphone), BM_GETCHECK, 0, 0) == BST_CHECKED;
  document.settings.resource_profile =
      SendMessageW(GetDlgItem(window, id_profile), CB_GETCURSEL, 0, 0) == 1
          ? ResourceProfile::full
          : ResourceProfile::lite;
  document.settings.capture_mode = selected_capture_mode(window);
  const auto privacy = SendMessageW(GetDlgItem(window, id_privacy), CB_GETCURSEL, 0, 0);
  document.settings.focus_privacy_mode =
      privacy == 1 ? FocusPrivacyMode::pause_capture
                   : privacy == 2 ? FocusPrivacyMode::continue_capture
                                  : FocusPrivacyMode::black_video_keep_microphone;
  document.settings.library_budget_bytes = to_gib(read_text(GetDlgItem(window, id_library_budget)),
                                                  20ULL * 1024ULL * 1024ULL * 1024ULL);
  document.settings.replay.minimum_free_space_bytes =
      to_gib(read_text(GetDlgItem(window, id_free_space_reserve)), 2ULL * 1024ULL * 1024ULL * 1024ULL);
  document.settings.excluded_executables = parse_exclusions(read_text(GetDlgItem(window, id_excluded_apps)));
  const std::filesystem::path requested_storage = read_text(GetDlgItem(window, id_storage_directory));
  std::error_code storage_error;
  if (requested_storage.empty() || !requested_storage.is_absolute() ||
      !std::filesystem::create_directories(requested_storage, storage_error) && storage_error) {
    MessageBoxW(window, L"Choose an existing or writable absolute folder for clips.", L"Naddle Settings",
                MB_OK | MB_ICONWARNING);
    return;
  }
  document.settings.replay.storage_directory = requested_storage;
  document.settings.capture_target_id.clear();
  if (document.settings.capture_mode != CaptureMode::automatic_game) {
    const auto selected = SendMessageW(GetDlgItem(window, id_capture_target), CB_GETCURSEL, 0, 0);
    if (selected != CB_ERR && static_cast<std::size_t>(selected) < g_capture_target_ids.size()) {
      document.settings.capture_target_id = g_capture_target_ids[static_cast<std::size_t>(selected)];
    }
  }

  switch (SendMessageW(GetDlgItem(window, id_resolution), CB_GETCURSEL, 0, 0)) {
    case 1:
      document.settings.video.width = 1920;
      document.settings.video.height = 1080;
      break;
    case 2:
      document.settings.video.width = 2560;
      document.settings.video.height = 1440;
      break;
    case 3:
      document.settings.video.width = 3840;
      document.settings.video.height = 2160;
      break;
    default:
      document.settings.video.width = 0;  // Native.
      document.settings.video.height = 0;
      break;
  }

  document.settings.audio.voice_chat_process =
      narrow(read_text(GetDlgItem(window, id_voice_process)));
  document.settings.audio.voice_chat_track =
      !document.settings.audio.voice_chat_process.empty();

  const auto issues = config::validate_configuration(document);
  if (has_validation_errors(issues)) {
    MessageBoxW(window, L"Those values are not valid. Please check the fields and try again.",
                L"Naddle Settings", MB_OK | MB_ICONWARNING);
    return;
  }
  if (!store.save(document).saved) {
    MessageBoxW(window, L"The settings could not be saved.", L"Naddle Settings",
                MB_OK | MB_ICONERROR);
    return;
  }
  switch (apply_saved_settings_to_host()) {
    case ApplySettingsResult::applied:
      MessageBoxW(window, L"Settings saved. The recorder is restarting its replay buffer now.",
                  L"Naddle Settings", MB_OK | MB_ICONINFORMATION);
      break;
    case ApplySettingsResult::recorder_unavailable:
      MessageBoxW(window,
                  L"Settings saved. They will apply when the Naddle recorder starts.",
                  L"Naddle Settings", MB_OK | MB_ICONINFORMATION);
      break;
    case ApplySettingsResult::rejected:
      MessageBoxW(window,
                  L"Settings were saved, but the running recorder could not apply them. "
                  L"Open the Host tray menu and check its status.",
                  L"Naddle Settings", MB_OK | MB_ICONWARNING);
      break;
  }
}

void build_settings_controls(const HWND window) {
  ensure_font(window);
  constexpr int label_x = 20;
  constexpr int label_width = 190;
  constexpr int field_x = 220;
  constexpr int field_width = 200;
  constexpr int row_height = 34;
  int y = 20;

  make_label(window, L"Recorder profile", label_x, y, label_width);
  const HWND profile = make_control(window, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL,
                                    field_x, y, field_width, 100, id_profile);
  SendMessageW(profile, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Lite (recommended)"));
  SendMessageW(profile, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Full"));
  y += row_height;

  make_label(window, L"Capture target", label_x, y, label_width);
  const HWND capture_mode = make_control(window, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL,
                                         field_x, y, field_width, 120, id_capture_mode);
  for (const wchar_t* name : {L"Auto Game", L"Specific window", L"Specific display"}) {
    SendMessageW(capture_mode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
  }
  y += row_height;

  make_label(window, L"Selected target", label_x, y, label_width);
  make_control(window, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, field_x, y, field_width,
               240, id_capture_target);
  y += row_height;

  make_label(window, L"Focus-loss privacy", label_x, y, label_width);
  const HWND privacy = make_control(window, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL,
                                    field_x, y, field_width, 120, id_privacy);
  SendMessageW(privacy, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Black video, keep microphone"));
  SendMessageW(privacy, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Pause replay capture"));
  SendMessageW(privacy, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Continue capture"));
  y += row_height + 6;

  make_label(window, L"Resolution", label_x, y, label_width);
  const HWND resolution = make_control(window, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL,
                                       field_x, y, field_width, 200, id_resolution);
  for (const wchar_t* name : {L"Native (no limit)", L"1920 x 1080", L"2560 x 1440", L"3840 x 2160"}) {
    SendMessageW(resolution, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
  }
  y += row_height;

  make_label(window, L"Frames per second", label_x, y, label_width);
  make_control(window, L"EDIT", L"", ES_NUMBER, field_x, y, field_width, 26, id_fps);
  y += row_height;

  make_label(window, L"Bitrate (Mbps)", label_x, y, label_width);
  make_control(window, L"EDIT", L"", ES_NUMBER, field_x, y, field_width, 26, id_bitrate);
  y += row_height;

  make_label(window, L"Segment length (s)", label_x, y, label_width);
  make_control(window, L"EDIT", L"", ES_NUMBER, field_x, y, field_width, 26, id_segment);
  y += row_height;

  make_label(window, L"Encoder", label_x, y, label_width);
  const HWND encoder = make_control(window, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL,
                                    field_x, y, field_width, 200, id_encoder);
  // Vendor entries are annotated with whether this machine actually has that hardware, so a choice
  // that would silently fall back at record time is visible before it is made.
  const auto capabilities = scan_system_capabilities();
  const auto vendor_present = [&capabilities](const std::string_view vendor) {
    return std::ranges::any_of(capabilities.graphics_adapters, [&](const GraphicsAdapter& adapter) {
      std::string name = adapter.vendor;
      std::ranges::transform(name, name.begin(), [](const unsigned char character) {
        return static_cast<char>(std::tolower(character));
      });
      return name.find(vendor) != std::string::npos;
    });
  };
  const std::pair<const wchar_t*, std::string_view> vendors[] = {
      {L"NVIDIA", "nvidia"}, {L"AMD", "amd"}, {L"Intel", "intel"}};
  SendMessageW(encoder, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Automatic (recommended)"));
  for (const auto& [label, key] : vendors) {
    std::wstring entry = label;
    entry += vendor_present(key) ? L"" : L"  (not on this PC)";
    SendMessageW(encoder, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(entry.c_str()));
  }
  SendMessageW(encoder, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"CPU (software)"));
  y += row_height + 6;

  make_label(window, L"Codec", label_x, y, label_width);
  const HWND codec = make_control(window, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL,
                                  field_x, y, field_width, 100, id_codec);
  for (const wchar_t* name : {L"H.264", L"HEVC", L"AV1"}) {
    SendMessageW(codec, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
  }
  y += row_height;
  make_control(window, L"STATIC", L"", 0, label_x, y, 400, 34, id_cpu_warning);
  y += 40;

  make_control(window, L"BUTTON", L"Capture system audio", BS_AUTOCHECKBOX, label_x, y, 400, 24,
               id_system_audio);
  y += 30;
  make_control(window, L"BUTTON", L"Capture microphone", BS_AUTOCHECKBOX, label_x, y, 400, 24,
               id_microphone);
  y += 34;

  make_label(window, L"Voice chat app", label_x, y, label_width);
  make_control(window, L"EDIT", L"", 0, field_x, y, field_width, 26, id_voice_process);
  y += 26;
  make_label(window, L"Captured on its own track, e.g. Discord.exe", label_x, y, 400);
  y += 34;

  make_label(window, L"Library limit (GiB)", label_x, y, label_width);
  make_control(window, L"EDIT", L"", ES_NUMBER, field_x, y, field_width, 26, id_library_budget);
  y += row_height;
  make_label(window, L"Free-space reserve (GiB)", label_x, y, label_width);
  make_control(window, L"EDIT", L"", ES_NUMBER, field_x, y, field_width, 26, id_free_space_reserve);
  y += row_height;
  make_label(window, L"Clip save folder", label_x, y, label_width);
  make_control(window, L"EDIT", L"", 0, field_x, y, field_width - 72, 26, id_storage_directory);
  make_control(window, L"BUTTON", L"Browse", BS_PUSHBUTTON, field_x + field_width - 66, y, 66, 26,
               id_browse_storage);
  y += row_height;
  make_label(window, L"Never Auto Game capture", label_x, y, label_width);
  make_control(window, L"EDIT", L"", 0, field_x, y, field_width, 26, id_excluded_apps);
  y += 26;
  make_label(window, L"Comma-separated executable names, e.g. browser.exe", label_x, y, 400);
  y += 34;

  make_control(window, L"BUTTON", L"Profiles...", BS_PUSHBUTTON, label_x, y, label_width, 32,
               id_profiles);
  make_control(window, L"BUTTON", L"Save", BS_DEFPUSHBUTTON, field_x, y, field_width, 32, id_save);

  // A read-only future feature surface: inspecting capability never enables a listener or changes
  // settings. Keep it alongside the existing controls so the Save/Profile buttons stay in place.
  constexpr int voice_x = 460;
  constexpr int voice_width = 320;
  make_label(window, L"Voice Clip - future / opt-in", voice_x, 20, voice_width);
  make_label(window, L"Off by default - not listening", voice_x, 50, voice_width);
  make_label(window, L"Local-only; no audio or transcripts saved.", voice_x, 80, voice_width);
  make_label(window, L"Capability status", voice_x, 120, voice_width);
  const auto voice_status = widen(voice::format_voice_capability(voice::probe_voice_capability()));
  make_control(window, L"STATIC", voice_status.c_str(), SS_LEFT, voice_x, 150, voice_width, 180, 0);
  make_control(window, L"STATIC", L"Voice Clip is not implemented. A future listener would require "
               L"separate consent. This status does not enable microphone capture.",
               SS_LEFT, voice_x, 340, voice_width, 100, 0);
  size_panel_to_content(window, 800, y + 32 + 20);
  load_settings_into_controls(window);
}

LRESULT CALLBACK settings_procedure(const HWND window, const UINT message, const WPARAM wparam,
                                    const LPARAM lparam) {
  switch (message) {
    case WM_CREATE:
      build_settings_controls(window);
      return 0;
    case WM_COMMAND:
      if (LOWORD(wparam) == id_save && HIWORD(wparam) == BN_CLICKED) {
        save_settings_from_controls(window);
      } else if (LOWORD(wparam) == id_profiles && HIWORD(wparam) == BN_CLICKED) {
        show_profiles_window(GetModuleHandleW(nullptr));
      } else if (LOWORD(wparam) == id_browse_storage && HIWORD(wparam) == BN_CLICKED) {
        BROWSEINFOW browse{.hwndOwner = window,
                            .lpszTitle = L"Choose where Naddle saves new clips",
                            .ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE};
        if (const PIDLIST_ABSOLUTE selected = SHBrowseForFolderW(&browse); selected != nullptr) {
          wchar_t path[MAX_PATH]{};
          if (SHGetPathFromIDListW(selected, path) != FALSE) {
            SetWindowTextW(GetDlgItem(window, id_storage_directory), path);
          }
          CoTaskMemFree(selected);
        }
      } else if (LOWORD(wparam) == id_capture_mode && HIWORD(wparam) == CBN_SELCHANGE) {
        populate_capture_targets(window, selected_capture_mode(window));
      } else if (LOWORD(wparam) == id_encoder && HIWORD(wparam) == CBN_SELCHANGE) {
        const auto selected = SendMessageW(GetDlgItem(window, id_encoder), CB_GETCURSEL, 0, 0);
        SetWindowTextW(GetDlgItem(window, id_cpu_warning),
                       selected == static_cast<LRESULT>(EncoderPreference::cpu)
                           ? L"CPU encoding is selected: higher CPU use and dropped frames are possible."
                           : L"");
      }
      return 0;
    case WM_CTLCOLORDLG:
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
    case WM_CTLCOLORBTN:
      if (const HBRUSH brush = handle_control_colour(message, wparam); brush != nullptr) {
        return reinterpret_cast<LRESULT>(brush);
      }
      return DefWindowProcW(window, message, wparam, lparam);
    case WM_DRAWITEM:
      if (const auto* item = reinterpret_cast<const DRAWITEMSTRUCT*>(lparam); item != nullptr) {
        draw_themed_button(*item);
      }
      return TRUE;
    case WM_CLOSE:
      DestroyWindow(window);
      return 0;
    case WM_DESTROY:
      g_settings_window = nullptr;
      return 0;
    default:
      return DefWindowProcW(window, message, wparam, lparam);
  }
}

// ---- Per-game profiles window ------------------------------------------------------------------

std::vector<config::GameProfile> g_profiles;
std::optional<std::size_t> g_selected_profile;
AppSettings g_profile_snapshot;

void show_profile_snapshot(const HWND window) {
  const auto& settings = g_profile_snapshot;
  const std::wstring summary =
      L"Saved settings snapshot: " + widen(std::string(to_string(settings.capture_mode))) +
      L"; privacy: " + widen(std::string(to_string(settings.focus_privacy_mode))) +
      L"\r\n" + std::to_wstring(settings.video.frames_per_second) + L" FPS; library budget: " +
      std::to_wstring(settings.library_budget_bytes) + L" bytes" +
      L"\r\nGame audio: " + (settings.audio.game_track ? L"on" : L"off") +
      L"; microphone: " + (settings.audio.microphone_track ? L"on" : L"off") +
      L"; voice chat: " + (settings.audio.voice_chat_track ? L"on" : L"off");
  SetWindowTextW(GetDlgItem(window, id_profile_snapshot), summary.c_str());
}

void edit_profile(const HWND window, const std::optional<std::size_t> selected,
                  const AppSettings& global_settings) {
  g_selected_profile = selected;
  const config::GameProfile draft{.settings = global_settings};
  const auto& profile = selected ? g_profiles[*selected] : draft;
  g_profile_snapshot = profile.settings;
  SetWindowTextW(GetDlgItem(window, id_profile_name), widen(profile.name).c_str());
  SendMessageW(GetDlgItem(window, id_profile_match), CB_SETCURSEL,
               profile.match_kind == config::ProfileMatchKind::exact_path ? 1 : 0, 0);
  SetWindowTextW(GetDlgItem(window, id_profile_executable), profile.executable.c_str());
  EnableWindow(GetDlgItem(window, id_profile_remove), selected.has_value());
  show_profile_snapshot(window);
}

void populate_profiles(const HWND window) {
  const HWND list = GetDlgItem(window, id_profile_list);
  SendMessageW(list, LB_RESETCONTENT, 0, 0);
  for (const auto& profile : g_profiles) {
    const std::wstring label = widen(profile.name) + L" — " + profile.executable.wstring();
    SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
  }
  if (g_selected_profile) {
    SendMessageW(list, LB_SETCURSEL, static_cast<WPARAM>(*g_selected_profile), 0);
  }
}

[[nodiscard]] std::optional<config::ConfigurationDocument> load_profile_document(const HWND window) {
  const auto loaded = config::ConfigurationStore(configuration_path()).load();
  if (!loaded.can_apply()) {
    const auto message = L"The configuration could not be loaded. " +
                         (loaded.error ? widen(loaded.error->message) : std::wstring{});
    MessageBoxW(window, message.c_str(), L"Naddle Profiles", MB_OK | MB_ICONERROR);
    return std::nullopt;
  }
  return loaded.document;
}

// Read the latest document for each write so a profile edit never reverts global settings or hotkeys.
void save_profile(const HWND window, const bool remove) {
  const auto loaded = load_profile_document(window);
  if (!loaded || (remove && !g_selected_profile)) {
    return;
  }
  auto document = *loaded;
  std::size_t index = document.profiles.size();
  if (g_selected_profile) {
    const auto& original = g_profiles[*g_selected_profile];
    const auto found = std::ranges::find_if(document.profiles, [&](const config::GameProfile& profile) {
      return profile.name == original.name && profile.match_kind == original.match_kind &&
             profile.executable == original.executable;
    });
    if (found == document.profiles.end()) {
      MessageBoxW(window, L"This profile changed elsewhere. Close and reopen Profiles to reload it.",
                  L"Naddle Profiles", MB_OK | MB_ICONWARNING);
      return;
    }
    index = static_cast<std::size_t>(found - document.profiles.begin());
  }
  if (remove) {
    document.profiles.erase(document.profiles.begin() + static_cast<std::ptrdiff_t>(index));
  } else {
    config::GameProfile profile{
        .name = narrow(read_text(GetDlgItem(window, id_profile_name))),
        .match_kind = SendMessageW(GetDlgItem(window, id_profile_match), CB_GETCURSEL, 0, 0) == 1
                          ? config::ProfileMatchKind::exact_path
                          : config::ProfileMatchKind::filename,
        .executable = read_text(GetDlgItem(window, id_profile_executable)),
        .settings = g_profile_snapshot};
    if (index == document.profiles.size()) {
      document.profiles.push_back(std::move(profile));
    } else {
      document.profiles[index] = std::move(profile);
    }
  }

  const auto issues = config::validate_profiles(document.profiles);
  const auto error = std::ranges::find_if(issues, [](const ValidationIssue& issue) {
    return issue.severity == IssueSeverity::error;
  });
  if (error != issues.end()) {
    const auto message = widen(error->field + ": " + error->message);
    MessageBoxW(window, message.c_str(), L"Naddle Profiles", MB_OK | MB_ICONWARNING);
    return;
  }
  const auto saved = config::ConfigurationStore(configuration_path()).save(document);
  if (!saved.saved) {
    const auto message = L"The profiles could not be saved. " +
                         (saved.error ? widen(saved.error->message) : std::wstring{});
    MessageBoxW(window, message.c_str(), L"Naddle Profiles", MB_OK | MB_ICONERROR);
    return;
  }
  g_profiles = document.profiles;
  edit_profile(window, remove ? std::nullopt : std::optional<std::size_t>{index}, document.settings);
  populate_profiles(window);
  switch (apply_saved_settings_to_host()) {
    case ApplySettingsResult::applied:
      MessageBoxW(window, L"Profiles saved. The recorder has reloaded the configuration.",
                  L"Naddle Profiles", MB_OK | MB_ICONINFORMATION);
      break;
    case ApplySettingsResult::recorder_unavailable:
      MessageBoxW(window, L"Profiles saved. They will apply when the Naddle recorder starts.",
                  L"Naddle Profiles", MB_OK | MB_ICONINFORMATION);
      break;
    case ApplySettingsResult::rejected:
      MessageBoxW(window, L"Profiles saved, but the running recorder could not apply them. "
                          L"Open the Host tray menu and check its status.",
                  L"Naddle Profiles", MB_OK | MB_ICONWARNING);
      break;
  }
}

LRESULT CALLBACK profiles_procedure(const HWND window, const UINT message, const WPARAM wparam,
                                    const LPARAM lparam) {
  switch (message) {
    case WM_CREATE: {
      if (g_font == nullptr) ensure_font(window);
      make_label(window, L"Per-game profiles", 20, 16, 400);
      make_control(window, L"LISTBOX", L"", LBS_NOTIFY | WS_VSCROLL | WS_BORDER,
                   20, 46, 550, 126, id_profile_list);
      make_label(window, L"Display name", 20, 188, 140);
      make_control(window, L"EDIT", L"", 0, 170, 188, 400, 26, id_profile_name);
      make_label(window, L"Match", 20, 224, 140);
      const auto match = make_control(window, L"COMBOBOX", L"", CBS_DROPDOWNLIST,
                                      170, 224, 400, 100, id_profile_match);
      SendMessageW(match, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Executable filename"));
      SendMessageW(match, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Exact executable path"));
      make_label(window, L"Executable", 20, 260, 140);
      make_control(window, L"EDIT", L"", ES_AUTOHSCROLL, 170, 260, 400, 26, id_profile_executable);
      make_control(window, L"STATIC", L"", 0, 20, 302, 550, 76, id_profile_snapshot);
      make_control(window, L"STATIC",
                   L"Add copies saved global settings. To change a snapshot, save Settings, then copy them here.",
                   0, 20, 382, 550, 40, 0);
      make_control(window, L"BUTTON", L"Copy saved global settings", BS_PUSHBUTTON,
                   20, 430, 270, 30, id_profile_copy_settings);
      make_control(window, L"BUTTON", L"Add", BS_PUSHBUTTON, 20, 476, 120, 32, id_profile_add);
      make_control(window, L"BUTTON", L"Save", BS_DEFPUSHBUTTON, 310, 476, 120, 32, id_profile_save);
      make_control(window, L"BUTTON", L"Remove", BS_PUSHBUTTON, 450, 476, 120, 32, id_profile_remove);
      size_panel_to_content(window, 590, 528);
      const auto document = load_profile_document(window);
      g_profiles = document ? document->profiles : std::vector<config::GameProfile>{};
      edit_profile(window, g_profiles.empty() ? std::nullopt : std::optional<std::size_t>{0},
                   document ? document->settings : AppSettings{});
      populate_profiles(window);
      return 0;
    }
    case WM_COMMAND:
      if (LOWORD(wparam) == id_profile_list && HIWORD(wparam) == LBN_SELCHANGE) {
        const auto selected = SendMessageW(GetDlgItem(window, id_profile_list), LB_GETCURSEL, 0, 0);
        if (selected != LB_ERR && static_cast<std::size_t>(selected) < g_profiles.size()) {
          edit_profile(window, static_cast<std::size_t>(selected), {});
        }
      } else if (HIWORD(wparam) == BN_CLICKED) {
        switch (LOWORD(wparam)) {
          case id_profile_add:
            if (const auto document = load_profile_document(window)) {
              edit_profile(window, std::nullopt, document->settings);
              SendMessageW(GetDlgItem(window, id_profile_list), LB_SETCURSEL, static_cast<WPARAM>(-1), 0);
              SetFocus(GetDlgItem(window, id_profile_name));
            }
            break;
          case id_profile_copy_settings:
            if (const auto document = load_profile_document(window)) {
              g_profile_snapshot = document->settings;
              show_profile_snapshot(window);
            }
            break;
          case id_profile_save:
            save_profile(window, false);
            break;
          case id_profile_remove:
            save_profile(window, true);
            break;
        }
      }
      return 0;
    case WM_CTLCOLORDLG:
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
    case WM_CTLCOLORBTN:
      if (const HBRUSH brush = handle_control_colour(message, wparam); brush != nullptr) {
        return reinterpret_cast<LRESULT>(brush);
      }
      return DefWindowProcW(window, message, wparam, lparam);
    case WM_DRAWITEM:
      if (const auto* item = reinterpret_cast<const DRAWITEMSTRUCT*>(lparam); item != nullptr) {
        draw_themed_button(*item);
      }
      return TRUE;
    case WM_CLOSE:
      DestroyWindow(window);
      return 0;
    case WM_DESTROY:
      g_profiles_window = nullptr;
      g_profiles.clear();
      g_selected_profile.reset();
      return 0;
    default:
      return DefWindowProcW(window, message, wparam, lparam);
  }
}

// ---- Library window ----------------------------------------------------------------------------

std::vector<std::filesystem::path> g_library_clips;

void refresh_library(const HWND window) {
  const HWND list = GetDlgItem(window, id_list);
  SendMessageW(list, LB_RESETCONTENT, 0, 0);
  g_library_clips.clear();

  const auto directory = clips_directory();
  std::error_code error;
  for (const auto& entry : std::filesystem::recursive_directory_iterator(directory, error)) {
    if (entry.is_regular_file(error) && entry.path().extension() == ".mkv") {
      g_library_clips.push_back(entry.path());
    }
  }
  std::ranges::sort(g_library_clips);

  // The catalog carries the detected game, which the filename alone does not always convey.
  const library::CatalogStore store(naddle_directory() / "catalog.naddle");
  std::map<std::wstring, std::wstring> games;
  if (const auto loaded = store.load_or_create(); loaded.snapshot.has_value()) {
    for (const library::ClipRecord& record : loaded.snapshot->clips) {
      games.emplace(record.media_path.filename().wstring(), widen(record.game_name));
    }
  }

  for (const std::filesystem::path& clip : g_library_clips) {
    const auto report = media::validate_matroska_segment(clip);
    const auto size_mb =
        static_cast<double>(std::filesystem::file_size(clip, error)) / 1'048'576.0;
    const auto game = games.find(clip.filename().wstring());
    wchar_t line[400];
    swprintf_s(line, L"%s   %s   %llu s, %.1f MB, %zuV+%zuA",
               clip.filename().wstring().c_str(),
               game == games.end() ? L"" : game->second.c_str(),
               static_cast<unsigned long long>(report.duration_ns / 1'000'000'000ULL), size_mb,
               report.video_track_count, report.audio_track_count);
    SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(line));
  }
  SetWindowTextW(GetDlgItem(window, id_status),
                 (std::to_wstring(g_library_clips.size()) + L" clip(s)").c_str());
}

[[nodiscard]] bool selected_clip(const HWND window, std::filesystem::path& clip) {
  const auto index = SendMessageW(GetDlgItem(window, id_list), LB_GETCURSEL, 0, 0);
  if (index == LB_ERR || static_cast<std::size_t>(index) >= g_library_clips.size()) {
    SetWindowTextW(GetDlgItem(window, id_status), L"Select a clip first.");
    return false;
  }
  clip = g_library_clips[static_cast<std::size_t>(index)];
  return true;
}

void set_status(const HWND window, const std::wstring& text) {
  SetWindowTextW(GetDlgItem(window, id_status), text.c_str());
}

// Builds the export mix from the track checkboxes and gain fields. Leaving everything at its
// default exports the clip's existing compatibility mix untouched.
[[nodiscard]] std::vector<media::AudioTrackMix> requested_track_mix(const HWND window) {
  std::vector<media::AudioTrackMix> mix;
  const std::pair<const char*, std::pair<int, int>> tracks[] = {
      {"System", {id_system_on, id_system_gain}},
      {"Microphone", {id_microphone_on, id_microphone_gain}},
      {"Voice Chat", {id_voice_on, id_voice_gain}},
  };
  for (const auto& [name, controls] : tracks) {
    const bool enabled =
        SendMessageW(GetDlgItem(window, controls.first), BM_GETCHECK, 0, 0) == BST_CHECKED;
    double gain = 0.0;
    const std::wstring text = read_text(GetDlgItem(window, controls.second));
    if (!text.empty()) {
      wchar_t* end = nullptr;
      const double parsed = std::wcstod(text.c_str(), &end);
      if (end != text.c_str()) {
        gain = parsed;
      }
    }
    if (!enabled || gain != 0.0) {
      mix.push_back({.track_name = name, .muted = !enabled, .gain_db = gain});
    }
  }
  return mix;
}

void export_selected(const HWND window) {
  std::filesystem::path clip;
  if (!selected_clip(window, clip)) {
    return;
  }
  const auto mix = requested_track_mix(window);
  set_status(window, mix.empty() ? L"Exporting to MP4..."
                                 : L"Exporting to MP4 with adjusted audio...");
  auto output = clip;
  output.replace_extension(L".mp4");
  const auto result = media::export_clip_to_mp4(clip, output, {.audio_mix = mix});
  set_status(window, result.succeeded
                         ? L"Exported " + output.filename().wstring()
                         : L"Export failed: " + widen(result.detail));
}

// Reads a seconds value from an edit box, returning nullopt when it is blank or not a number.
[[nodiscard]] std::optional<double> read_seconds(const HWND window, const int id) {
  const std::wstring text = read_text(GetDlgItem(window, id));
  if (text.empty()) {
    return std::nullopt;
  }
  wchar_t* end = nullptr;
  const double value = std::wcstod(text.c_str(), &end);
  if (end == text.c_str() || value < 0) {
    return std::nullopt;
  }
  return value;
}

void trim_selected(const HWND window) {
  std::filesystem::path clip;
  if (!selected_clip(window, clip)) {
    return;
  }
  const auto report = media::validate_matroska_segment(clip);
  const auto full = std::chrono::nanoseconds{static_cast<std::int64_t>(report.duration_ns)};
  const auto seconds_to_ns = [](const double seconds) {
    return std::chrono::nanoseconds{static_cast<std::int64_t>(seconds * 1'000'000'000.0)};
  };
  const auto start = read_seconds(window, id_trim_in).value_or(0.0);
  const auto end_seconds = read_seconds(window, id_trim_out);
  const auto trim_out = end_seconds.has_value() ? seconds_to_ns(*end_seconds) : full;
  if (seconds_to_ns(start) >= trim_out) {
    set_status(window, L"The trim start must come before the end.");
    return;
  }

  auto output = clip;
  output.replace_filename(clip.stem().wstring() + L"-trim.mkv");
  set_status(window, L"Trimming...");
  const auto result = media::trim_clip(
      {.input = clip, .output = output, .trim_in = seconds_to_ns(start), .trim_out = trim_out});
  set_status(window, result.succeeded ? L"Trimmed to " + output.filename().wstring()
                                      : L"Trim failed: " + widen(result.detail));
  refresh_library(window);
}

HBITMAP g_preview_bitmap = nullptr;

// Loads a JPEG into a device-independent bitmap the preview control can display.
[[nodiscard]] HBITMAP load_preview_bitmap(const std::filesystem::path& path) {
  Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
  if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                              IID_PPV_ARGS(&factory)))) {
    return nullptr;
  }
  Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
  if (FAILED(factory->CreateDecoderFromFilename(path.wstring().c_str(), nullptr, GENERIC_READ,
                                                WICDecodeMetadataCacheOnLoad, &decoder))) {
    return nullptr;
  }
  Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
  Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
  if (FAILED(decoder->GetFrame(0, &frame)) || FAILED(factory->CreateFormatConverter(&converter)) ||
      FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA,
                                   WICBitmapDitherTypeNone, nullptr, 0.0,
                                   WICBitmapPaletteTypeCustom))) {
    return nullptr;
  }
  UINT width = 0;
  UINT height = 0;
  if (FAILED(converter->GetSize(&width, &height)) || width == 0 || height == 0) {
    return nullptr;
  }

  BITMAPINFO info{};
  info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  info.bmiHeader.biWidth = static_cast<LONG>(width);
  info.bmiHeader.biHeight = -static_cast<LONG>(height);  // Top-down.
  info.bmiHeader.biPlanes = 1;
  info.bmiHeader.biBitCount = 32;
  info.bmiHeader.biCompression = BI_RGB;
  void* pixels = nullptr;
  const HBITMAP bitmap =
      CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
  if (bitmap == nullptr || pixels == nullptr) {
    return nullptr;
  }
  if (FAILED(converter->CopyPixels(nullptr, width * 4, width * height * 4,
                                   static_cast<BYTE*>(pixels)))) {
    DeleteObject(bitmap);
    return nullptr;
  }
  return bitmap;
}

// Shows the selected clip's thumbnail, generating it on demand when it does not exist yet.
void update_preview(const HWND window) {
  std::filesystem::path clip;
  const auto index = SendMessageW(GetDlgItem(window, id_list), LB_GETCURSEL, 0, 0);
  if (index == LB_ERR || static_cast<std::size_t>(index) >= g_library_clips.size()) {
    return;
  }
  clip = g_library_clips[static_cast<std::size_t>(index)];

  auto image = clip;
  image.replace_extension(L".jpg");
  std::error_code error;
  if (!std::filesystem::exists(image, error)) {
    const auto result = media::extract_thumbnail({.input = clip, .output = image});
    if (!result.succeeded) {
      SetWindowTextW(GetDlgItem(window, id_status), L"No preview available for this clip.");
      return;
    }
  }
  const HBITMAP bitmap = load_preview_bitmap(image);
  if (bitmap == nullptr) {
    return;
  }
  const HWND preview = GetDlgItem(window, id_preview);
  const auto previous = reinterpret_cast<HBITMAP>(
      SendMessageW(preview, STM_SETIMAGE, IMAGE_BITMAP, reinterpret_cast<LPARAM>(bitmap)));
  if (previous != nullptr) {
    DeleteObject(previous);
  }
  if (g_preview_bitmap != nullptr && g_preview_bitmap != previous) {
    // The control owns the displayed bitmap; drop our stale reference.
    g_preview_bitmap = nullptr;
  }
  g_preview_bitmap = bitmap;
}

void play_selected(const HWND window) {
  std::filesystem::path clip;
  if (!selected_clip(window, clip)) {
    return;
  }
  ShellExecuteW(window, L"open", clip.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void delete_selected(const HWND window) {
  std::filesystem::path clip;
  if (!selected_clip(window, clip)) {
    return;
  }
  const auto trash = clips_directory() / "trash";
  std::error_code error;
  std::filesystem::create_directories(trash, error);
  std::filesystem::rename(clip, trash / clip.filename(), error);
  set_status(window, error ? L"Could not move the clip to trash."
                           : L"Moved to trash: " + clip.filename().wstring());
  refresh_library(window);
}

void build_library_controls(const HWND window) {
  ensure_font(window);
  make_control(window, L"LISTBOX", L"", LBS_NOTIFY | WS_VSCROLL | WS_BORDER, 16, 16, 460, 320,
               id_list);
  make_control(window, L"STATIC", L"", SS_BITMAP | SS_CENTERIMAGE | WS_BORDER, 492, 16, 260, 146,
               id_preview);

  int y = 172;
  make_control(window, L"BUTTON", L"Play", BS_PUSHBUTTON, 492, y, 126, 30, id_play);
  make_control(window, L"BUTTON", L"Export MP4", BS_PUSHBUTTON, 626, y, 126, 30, id_export);
  y += 36;
  make_control(window, L"BUTTON", L"Refresh", BS_PUSHBUTTON, 492, y, 126, 30, id_refresh);
  make_control(window, L"BUTTON", L"Delete", BS_PUSHBUTTON, 626, y, 126, 30, id_delete);
  y += 36;
  make_control(window, L"BUTTON", L"Open Folder", BS_PUSHBUTTON, 492, y, 260, 30, id_open_folder);
  y += 42;

  // Real trim points, rather than the previous hard-coded "keep the second half".
  make_label(window, L"Trim from", 492, y, 80);
  make_control(window, L"EDIT", L"0", 0, 576, y, 60, 26, id_trim_in);
  make_label(window, L"to", 644, y, 24);
  make_control(window, L"EDIT", L"", 0, 668, y, 60, 26, id_trim_out);
  y += 32;
  make_label(window, L"seconds; blank end means to the end", 492, y, 260);
  y += 30;
  make_control(window, L"BUTTON", L"Trim to New Clip", BS_PUSHBUTTON, 492, y, 260, 30, id_trim);
  y += 42;

  // Per-track audio for export: untick to mute a source, or set a decibel adjustment.
  make_label(window, L"Export audio     dB", 492, y, 260);
  y += 26;
  const std::pair<const wchar_t*, std::pair<int, int>> tracks[] = {
      {L"System", {id_system_on, id_system_gain}},
      {L"Microphone", {id_microphone_on, id_microphone_gain}},
      {L"Voice Chat", {id_voice_on, id_voice_gain}},
  };
  for (const auto& [label, controls] : tracks) {
    const HWND check = make_control(window, L"BUTTON", label, BS_AUTOCHECKBOX, 492, y, 180, 24,
                                    controls.first);
    SendMessageW(check, BM_SETCHECK, BST_CHECKED, 0);
    make_control(window, L"EDIT", L"0", 0, 682, y, 70, 24, controls.second);
    y += 28;
  }
  y += 6;

  // The status line sits below whichever column is taller, so it never overlaps the controls.
  const int status_y = std::max(y, 16 + 320) + 16;
  make_control(window, L"STATIC", L"", SS_LEFTNOWORDWRAP, 16, status_y, 736, 24, id_status);
  size_panel_to_content(window, 768, status_y + 24 + 16);
  refresh_library(window);
}

LRESULT CALLBACK library_procedure(const HWND window, const UINT message, const WPARAM wparam,
                                   const LPARAM lparam) {
  switch (message) {
    case WM_CREATE:
      build_library_controls(window);
      return 0;
    case WM_COMMAND:
      // Selecting a clip updates the preview; double-clicking plays it.
      if (LOWORD(wparam) == id_list && HIWORD(wparam) == LBN_SELCHANGE) {
        update_preview(window);
        return 0;
      }
      if (LOWORD(wparam) == id_list && HIWORD(wparam) == LBN_DBLCLK) {
        play_selected(window);
        return 0;
      }
      if (HIWORD(wparam) == BN_CLICKED) {
        switch (LOWORD(wparam)) {
          case id_play:
            play_selected(window);
            break;
          case id_refresh:
            refresh_library(window);
            break;
          case id_open_folder:
            ShellExecuteW(window, L"open", clips_directory().wstring().c_str(), nullptr, nullptr,
                          SW_SHOWNORMAL);
            break;
          case id_export:
            export_selected(window);
            break;
          case id_trim:
            trim_selected(window);
            break;
          case id_delete:
            delete_selected(window);
            break;
          default:
            break;
        }
      }
      return 0;
    case WM_CTLCOLORDLG:
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
    case WM_CTLCOLORBTN:
      if (const HBRUSH brush = handle_control_colour(message, wparam); brush != nullptr) {
        return reinterpret_cast<LRESULT>(brush);
      }
      return DefWindowProcW(window, message, wparam, lparam);
    case WM_DRAWITEM:
      if (const auto* item = reinterpret_cast<const DRAWITEMSTRUCT*>(lparam); item != nullptr) {
        draw_themed_button(*item);
      }
      return TRUE;
    case WM_CLOSE:
      DestroyWindow(window);
      return 0;
    case WM_DESTROY:
      g_library_window = nullptr;
      return 0;
    default:
      return DefWindowProcW(window, message, wparam, lparam);
  }
}

void register_class_once(const wchar_t* name, const WNDPROC procedure, const HINSTANCE instance) {
  WNDCLASSEXW window_class{};
  if (GetClassInfoExW(instance, name, &window_class) != FALSE) {
    return;
  }
  window_class = {.cbSize = sizeof(WNDCLASSEXW),
                  .lpfnWndProc = procedure,
                  .hInstance = instance,
                  .hCursor = LoadCursorW(nullptr, IDC_ARROW),
                  .hbrBackground = window_brush(),
                  .lpszClassName = name};
  RegisterClassExW(&window_class);
}

void show_singleton(HWND& handle, const wchar_t* class_name, const wchar_t* title,
                    const WNDPROC procedure, const int width, const int height,
                    const HINSTANCE instance) {
  if (handle != nullptr) {
    ShowWindow(handle, SW_SHOWNORMAL);
    SetForegroundWindow(handle);
    return;
  }
  register_class_once(class_name, procedure, instance);
  handle = CreateWindowExW(0, class_name, title, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
                           CW_USEDEFAULT, CW_USEDEFAULT, width, height, nullptr, nullptr, instance,
                           nullptr);
  if (handle != nullptr) {
    apply_window_theme(handle);
    ShowWindow(handle, SW_SHOWNORMAL);
    SetForegroundWindow(handle);
  }
}

}  // namespace

void show_settings_window(const HINSTANCE instance) {
  show_singleton(g_settings_window, L"NaddleSettingsWindow", L"Naddle Settings", settings_procedure,
                 410, 320, instance);
}

void show_library_window(const HINSTANCE instance) {
  show_singleton(g_library_window, L"NaddleLibraryWindow", L"Naddle Clip Library",
                 library_procedure, 710, 400, instance);
}

void show_profiles_window(const HINSTANCE instance) {
  show_singleton(g_profiles_window, L"NaddleProfilesWindow", L"Naddle Profiles", profiles_procedure,
                 590, 560, instance);
}

void show_updates_window(const HINSTANCE instance) {
  show_singleton(g_updates_window, L"NaddleUpdatesWindow", L"Naddle Updates", updates_procedure,
                 480, 354, instance);
}

}  // namespace naddle::desktop
