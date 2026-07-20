#include "panels.hpp"

#include <objbase.h>
#include <shellapi.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <naddle/config/configuration_store.hpp>
#include <naddle/config/settings.hpp>
#include <naddle/media/clip_editor.hpp>
#include <naddle/media/matroska_validator.hpp>
#include <naddle/media/mp4_export.hpp>
#include <naddle/media/thumbnail.hpp>
#include <string>
#include <vector>

namespace naddle::desktop {
namespace {

constexpr int id_fps = 1001;
constexpr int id_bitrate = 1002;
constexpr int id_encoder = 1003;
constexpr int id_system_audio = 1004;
constexpr int id_microphone = 1005;
constexpr int id_segment = 1006;
constexpr int id_save = 1010;

constexpr int id_list = 2001;
constexpr int id_refresh = 2010;
constexpr int id_open_folder = 2011;
constexpr int id_export = 2012;
constexpr int id_trim = 2013;
constexpr int id_delete = 2014;
constexpr int id_play = 2015;
constexpr int id_preview = 2016;
constexpr int id_status = 2020;

HWND g_settings_window = nullptr;
HWND g_library_window = nullptr;
HFONT g_font = nullptr;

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

[[nodiscard]] std::filesystem::path clips_directory() {
  const auto directory = naddle_directory() / "clips";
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

[[nodiscard]] std::wstring read_text(const HWND control) {
  const int length = GetWindowTextLengthW(control);
  std::wstring text(static_cast<std::size_t>(std::max(length, 0)), L'\0');
  GetWindowTextW(control, text.data(), length + 1);
  return text;
}

void ensure_font() {
  if (g_font == nullptr) {
    g_font = CreateFontW(-16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                         OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                         DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
  }
}

HWND make_label(const HWND parent, const wchar_t* text, const int x, const int y, const int width) {
  const HWND control = CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE, x, y, width, 22,
                                       parent, nullptr, GetModuleHandleW(nullptr), nullptr);
  SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
  return control;
}

HWND make_control(const HWND parent, const wchar_t* klass, const wchar_t* text, const DWORD style,
                  const int x, const int y, const int width, const int height, const int id) {
  const HWND control = CreateWindowExW(
      klass == std::wstring_view(L"EDIT") ? WS_EX_CLIENTEDGE : 0, klass, text,
      WS_CHILD | WS_VISIBLE | style, x, y, width, height, parent,
      reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
  SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
  return control;
}

// ---- Settings window ---------------------------------------------------------------------------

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
  SendMessageW(GetDlgItem(window, id_system_audio), BM_SETCHECK,
               settings.audio.game_track ? BST_CHECKED : BST_UNCHECKED, 0);
  SendMessageW(GetDlgItem(window, id_microphone), BM_SETCHECK,
               settings.audio.microphone_track ? BST_CHECKED : BST_UNCHECKED, 0);
}

void save_settings_from_controls(const HWND window) {
  const config::ConfigurationStore store(configuration_path());
  config::ConfigurationDocument document = store.load().document;

  const auto to_uint = [](const std::wstring& text, const std::uint32_t fallback) {
    wchar_t* end = nullptr;
    const unsigned long value = std::wcstoul(text.c_str(), &end, 10);
    return value == 0 ? fallback : static_cast<std::uint32_t>(value);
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
  document.settings.audio.game_track =
      SendMessageW(GetDlgItem(window, id_system_audio), BM_GETCHECK, 0, 0) == BST_CHECKED;
  document.settings.audio.microphone_track =
      SendMessageW(GetDlgItem(window, id_microphone), BM_GETCHECK, 0, 0) == BST_CHECKED;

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
  MessageBoxW(window,
              L"Settings saved. Restart the Naddle recorder for the changes to take effect.",
              L"Naddle Settings", MB_OK | MB_ICONINFORMATION);
}

void build_settings_controls(const HWND window) {
  make_label(window, L"Frames per second", 20, 20, 180);
  make_control(window, L"EDIT", L"", ES_NUMBER, 210, 18, 120, 26, id_fps);
  make_label(window, L"Bitrate (Mbps)", 20, 56, 180);
  make_control(window, L"EDIT", L"", ES_NUMBER, 210, 54, 120, 26, id_bitrate);
  make_label(window, L"Segment length (s)", 20, 92, 180);
  make_control(window, L"EDIT", L"", ES_NUMBER, 210, 90, 120, 26, id_segment);
  make_label(window, L"Encoder", 20, 128, 180);
  const HWND encoder = make_control(window, L"COMBOBOX", L"",
                                    CBS_DROPDOWNLIST | WS_VSCROLL, 210, 126, 160, 200, id_encoder);
  for (const wchar_t* name : {L"Automatic", L"NVIDIA", L"AMD", L"Intel", L"CPU (software)"}) {
    SendMessageW(encoder, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
  }
  make_control(window, L"BUTTON", L"Capture system audio", BS_AUTOCHECKBOX, 20, 166, 320, 24,
               id_system_audio);
  make_control(window, L"BUTTON", L"Capture microphone", BS_AUTOCHECKBOX, 20, 194, 320, 24,
               id_microphone);
  make_control(window, L"BUTTON", L"Save", BS_DEFPUSHBUTTON, 210, 232, 160, 32, id_save);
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
      }
      return 0;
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

// ---- Library window ----------------------------------------------------------------------------

std::vector<std::filesystem::path> g_library_clips;

void refresh_library(const HWND window) {
  const HWND list = GetDlgItem(window, id_list);
  SendMessageW(list, LB_RESETCONTENT, 0, 0);
  g_library_clips.clear();

  const auto directory = clips_directory();
  std::error_code error;
  for (const auto& entry : std::filesystem::directory_iterator(directory, error)) {
    if (entry.is_regular_file(error) && entry.path().extension() == ".mkv") {
      g_library_clips.push_back(entry.path());
    }
  }
  std::ranges::sort(g_library_clips);
  for (const std::filesystem::path& clip : g_library_clips) {
    const auto report = media::validate_matroska_segment(clip);
    const auto size_mb =
        static_cast<double>(std::filesystem::file_size(clip, error)) / 1'048'576.0;
    wchar_t line[320];
    swprintf_s(line, L"%s  -  %llu s, %.1f MB, %zuV+%zuA", clip.filename().wstring().c_str(),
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

void export_selected(const HWND window) {
  std::filesystem::path clip;
  if (!selected_clip(window, clip)) {
    return;
  }
  set_status(window, L"Exporting to MP4...");
  auto output = clip;
  output.replace_extension(L".mp4");
  const auto result = media::export_clip_to_mp4(clip, output);
  set_status(window, result.succeeded
                         ? L"Exported " + output.filename().wstring()
                         : L"Export failed: " + widen(result.detail));
}

void trim_selected(const HWND window) {
  std::filesystem::path clip;
  if (!selected_clip(window, clip)) {
    return;
  }
  const auto report = media::validate_matroska_segment(clip);
  const auto half = std::chrono::nanoseconds{static_cast<std::int64_t>(report.duration_ns) / 2};
  auto output = clip;
  output.replace_filename(clip.stem().wstring() + L"-trim.mkv");
  set_status(window, L"Trimming to the second half...");
  const auto result = media::trim_clip(
      {.input = clip, .output = output, .trim_in = half,
       .trim_out = std::chrono::nanoseconds{static_cast<std::int64_t>(report.duration_ns)}});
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
  make_control(window, L"LISTBOX", L"", LBS_NOTIFY | WS_VSCROLL | WS_BORDER, 16, 16, 420, 300,
               id_list);
  make_control(window, L"STATIC", L"", SS_BITMAP | SS_CENTERIMAGE | WS_BORDER, 448, 16, 240, 140,
               id_preview);
  make_control(window, L"BUTTON", L"Play", BS_PUSHBUTTON, 448, 166, 116, 30, id_play);
  make_control(window, L"BUTTON", L"Export MP4", BS_PUSHBUTTON, 572, 166, 116, 30, id_export);
  make_control(window, L"BUTTON", L"Trim Half", BS_PUSHBUTTON, 448, 204, 116, 30, id_trim);
  make_control(window, L"BUTTON", L"Delete", BS_PUSHBUTTON, 572, 204, 116, 30, id_delete);
  make_control(window, L"BUTTON", L"Refresh", BS_PUSHBUTTON, 448, 242, 116, 30, id_refresh);
  make_control(window, L"BUTTON", L"Open Folder", BS_PUSHBUTTON, 572, 242, 116, 30, id_open_folder);
  make_control(window, L"STATIC", L"", SS_LEFTNOWORDWRAP, 16, 324, 672, 22, id_status);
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
                  .hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1),
                  .lpszClassName = name};
  RegisterClassExW(&window_class);
}

void show_singleton(HWND& handle, const wchar_t* class_name, const wchar_t* title,
                    const WNDPROC procedure, const int width, const int height,
                    const HINSTANCE instance) {
  ensure_font();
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

}  // namespace naddle::desktop
