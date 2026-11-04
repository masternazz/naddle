#include <Windows.h>
#include <dwmapi.h>
#include <shellapi.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cwchar>
#include <memory>
#include <naddle/ui/desktop_model.hpp>
#include <naddle/ui/recorder_controller.hpp>
#include <string>
#include <string_view>

#include "panels.hpp"
#include "theme.hpp"

namespace {

constexpr wchar_t kWindowClass[] = L"NaddleDesktopControllerWindow";
constexpr wchar_t kSingleInstanceMutex[] = L"Local\\Naddle.Desktop.Controller.v1";
constexpr UINT kTrayMessage = WM_APP + 1;
constexpr UINT kControllerChanged = WM_APP + 2;
constexpr UINT kActivateExisting = WM_APP + 3;
constexpr UINT kOpenSettings = 400;
constexpr UINT kOpenLibrary = 401;
constexpr UINT_PTR kDiagnosticTimer = 9;
constexpr UINT kTrayIconId = 1;
constexpr int kStatusLabelId = 200;

[[nodiscard]] std::wstring utf8_to_wide(const std::string_view text) {
  if (text.empty()) {
    return {};
  }
  const int required = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                                           static_cast<int>(text.size()), nullptr, 0);
  if (required <= 0) {
    return L"<unavailable>";
  }
  std::wstring output(static_cast<std::size_t>(required), L'\0');
  return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                             static_cast<int>(text.size()), output.data(), required) == required
             ? output
             : std::wstring(L"<unavailable>");
}

// Maps the view model's tray icon state onto the status indicator colour.
[[nodiscard]] naddle::desktop::StatusTone tone_for(const naddle::ui::TrayIconKind kind) {
  switch (kind) {
    case naddle::ui::TrayIconKind::active:
      return naddle::desktop::StatusTone::recording;
    case naddle::ui::TrayIconKind::busy:
      return naddle::desktop::StatusTone::busy;
    case naddle::ui::TrayIconKind::error:
      return naddle::desktop::StatusTone::problem;
    case naddle::ui::TrayIconKind::inactive:
      break;
  }
  return naddle::desktop::StatusTone::idle;
}

[[nodiscard]] HICON icon_for(const naddle::ui::TrayIconKind kind) {
  LPCWSTR resource = IDI_APPLICATION;
  switch (kind) {
    case naddle::ui::TrayIconKind::inactive:
      resource = IDI_APPLICATION;
      break;
    case naddle::ui::TrayIconKind::active:
      resource = IDI_INFORMATION;
      break;
    case naddle::ui::TrayIconKind::busy:
      resource = IDI_WARNING;
      break;
    case naddle::ui::TrayIconKind::error:
      resource = IDI_ERROR;
      break;
  }
  return LoadIconW(nullptr, resource);
}

struct AppState {
  explicit AppState(const bool diagnostic_mode) : diagnostic(diagnostic_mode) {}

  HWND window{};
  HWND status_label{};
  std::array<HWND, 5> action_buttons{};
  HWND settings_button{};
  HWND library_button{};
  HFONT font{};
  NOTIFYICONDATAW tray{};
  bool tray_added{};
  bool exiting{};
  bool diagnostic{};
  // Client size the scaled layout needs; the window is grown to at least this.
  int required_client_width{};
  int required_client_height{};
  UINT taskbar_created{};
  naddle::ui::RecorderController controller;
  naddle::ui::DesktopViewModel model = naddle::ui::build_desktop_view_model({});
};

[[nodiscard]] const naddle::ui::DesktopMenuItem* menu_item(
    const AppState& state, const naddle::ui::DesktopCommand command) {
  const auto iterator = std::ranges::find_if(
      state.model.menu_items,
      [command](const naddle::ui::DesktopMenuItem& item) { return item.command == command; });
  return iterator == state.model.menu_items.end() ? nullptr : &*iterator;
}

void update_font_and_layout(AppState& state) {
  const UINT dpi = GetDpiForWindow(state.window);
  if (state.font != nullptr) {
    DeleteObject(state.font);
  }
  state.font = CreateFontW(-MulDiv(10, static_cast<int>(dpi), 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE,
                           FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                           CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");

  const int margin = MulDiv(20, static_cast<int>(dpi), 96);
  const int label_height = MulDiv(34, static_cast<int>(dpi), 96);
  const int detail_height = MulDiv(54, static_cast<int>(dpi), 96);
  const int button_height = MulDiv(34, static_cast<int>(dpi), 96);
  const int gap = MulDiv(8, static_cast<int>(dpi), 96);
  RECT client{};
  GetClientRect(state.window, &client);
  const int content_width =
      std::max(100, static_cast<int>(client.right - client.left) - margin * 2);
  MoveWindow(state.status_label, margin, margin, content_width, label_height + detail_height, TRUE);

  const int first_row = margin + label_height + detail_height + gap;
  const int wide_button = (content_width - gap) / 2;
  MoveWindow(state.action_buttons[0], margin, first_row, wide_button, button_height, TRUE);
  MoveWindow(state.action_buttons[1], margin + wide_button + gap, first_row, wide_button,
             button_height, TRUE);
  const int second_row = first_row + button_height + gap;

  // The window must be sized from the scaled layout. Creating it at a fixed pixel size left the
  // action buttons below the bottom edge on high-DPI displays, making them unreachable.
  const int clip_button = (content_width - gap * 2) / 3;
  for (int index = 0; index < 3; ++index) {
    MoveWindow(state.action_buttons[static_cast<std::size_t>(index + 2)],
               margin + index * (clip_button + gap), second_row, clip_button, button_height, TRUE);
  }
  const int third_row = second_row + button_height + gap * 2;
  MoveWindow(state.settings_button, margin, third_row, wide_button, button_height, TRUE);
  MoveWindow(state.library_button, margin + wide_button + gap, third_row, wide_button,
             button_height, TRUE);

  state.required_client_width = MulDiv(560, static_cast<int>(dpi), 96) + margin * 2;
  state.required_client_height = third_row + button_height + margin;

  const auto apply_font = [&state](const HWND control) {
    SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(state.font), TRUE);
  };
  apply_font(state.status_label);
  for (const HWND button : state.action_buttons) {
    apply_font(button);
  }
  apply_font(state.settings_button);
  apply_font(state.library_button);
}

// Converts the layout's required client size into a window size, accounting for the frame and the
// menu bar at the current DPI.
[[nodiscard]] SIZE required_window_size(const AppState& state) {
  const UINT dpi = GetDpiForWindow(state.window);
  RECT rect{0, 0, state.required_client_width, state.required_client_height};
  AdjustWindowRectExForDpi(&rect, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi);
  return SIZE{rect.right - rect.left, rect.bottom - rect.top};
}

// Grows the window when the scaled layout needs more room than it currently has. It never shrinks
// a window the user has enlarged.
void grow_window_to_fit(const AppState& state) {
  if (state.required_client_width == 0 || state.required_client_height == 0) {
    return;
  }
  const SIZE needed = required_window_size(state);
  RECT current{};
  GetWindowRect(state.window, &current);
  const int width = std::max<int>(current.right - current.left, needed.cx);
  const int height = std::max<int>(current.bottom - current.top, needed.cy);
  if (width != current.right - current.left || height != current.bottom - current.top) {
    SetWindowPos(state.window, nullptr, 0, 0, width, height,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
  }
}

void add_or_restore_tray(AppState& state) {
  state.tray = {};
  state.tray.cbSize = sizeof(state.tray);
  state.tray.hWnd = state.window;
  state.tray.uID = kTrayIconId;
  state.tray.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
  state.tray.uCallbackMessage = kTrayMessage;
  state.tray.hIcon = icon_for(state.model.tray_icon);
  const std::wstring tooltip = utf8_to_wide(state.model.tray_tooltip);
  wcsncpy_s(state.tray.szTip, tooltip.c_str(), _TRUNCATE);
  state.tray_added = Shell_NotifyIconW(NIM_ADD, &state.tray) != FALSE;
  if (state.tray_added) {
    state.tray.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIconW(NIM_SETVERSION, &state.tray);
  }
}

void remove_tray(AppState& state) {
  if (state.tray_added) {
    Shell_NotifyIconW(NIM_DELETE, &state.tray);
    state.tray_added = false;
  }
}

void show_status_window(AppState& state) {
  ShowWindow(state.window, SW_SHOWNORMAL);
  if (IsIconic(state.window) != FALSE) {
    ShowWindow(state.window, SW_RESTORE);
  }
  SetForegroundWindow(state.window);
}

void handle_command(AppState& state, const naddle::ui::DesktopCommand command) {
  if (command == naddle::ui::DesktopCommand::open_status) {
    show_status_window(state);
    return;
  }
  if (command == naddle::ui::DesktopCommand::exit_application) {
    state.exiting = true;
    DestroyWindow(state.window);
    return;
  }
  if (!state.controller.submit(command)) {
    MessageBoxW(state.window,
                L"The command queue is busy or the recorder controller is stopping. Try again.",
                L"Naddle", MB_OK | MB_ICONWARNING);
  }
}

void update_view(AppState& state) {
  state.model = naddle::ui::build_desktop_view_model(state.controller.snapshot());
  InvalidateRect(state.status_label, nullptr, TRUE);

  constexpr std::array commands = {
      naddle::ui::DesktopCommand::start_buffering,  naddle::ui::DesktopCommand::stop_buffering,
      naddle::ui::DesktopCommand::save_30_seconds,  naddle::ui::DesktopCommand::save_60_seconds,
      naddle::ui::DesktopCommand::save_120_seconds,
  };
  for (std::size_t index = 0; index < commands.size(); ++index) {
    const auto* item = menu_item(state, commands[index]);
    EnableWindow(state.action_buttons[index], item != nullptr && item->enabled);
  }

  if (!state.tray_added) {
    add_or_restore_tray(state);
  } else {
    state.tray.uFlags = NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    state.tray.hIcon = icon_for(state.model.tray_icon);
    const std::wstring tooltip = utf8_to_wide(state.model.tray_tooltip);
    wcsncpy_s(state.tray.szTip, tooltip.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &state.tray);
  }
}

void show_tray_menu(AppState& state) {
  const HMENU menu = CreatePopupMenu();
  if (menu == nullptr) {
    return;
  }
  for (const naddle::ui::DesktopMenuItem& item : state.model.menu_items) {
    if (item.separator_before) {
      AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    }
    const UINT flags = MF_STRING | (item.enabled ? MF_ENABLED : MF_GRAYED);
    const std::wstring label = utf8_to_wide(item.label);
    AppendMenuW(menu, flags, static_cast<UINT_PTR>(item.command), label.c_str());
  }
  SetMenuDefaultItem(menu, static_cast<UINT>(naddle::ui::DesktopCommand::open_status), FALSE);
  POINT cursor{};
  GetCursorPos(&cursor);
  SetForegroundWindow(state.window);
  const UINT command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY,
                                      cursor.x, cursor.y, 0, state.window, nullptr);
  DestroyMenu(menu);
  PostMessageW(state.window, WM_NULL, 0, 0);
  if (command != 0) {
    handle_command(state, static_cast<naddle::ui::DesktopCommand>(command));
  }
}

[[nodiscard]] HWND create_button(const HWND parent, const wchar_t* text,
                                 const naddle::ui::DesktopCommand command) {
  return CreateWindowExW(0, L"BUTTON", text,
                         WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 1, 1, parent,
                         reinterpret_cast<HMENU>(static_cast<UINT_PTR>(command)),
                         GetModuleHandleW(nullptr), nullptr);
}

LRESULT CALLBACK window_procedure(const HWND window, const UINT message, const WPARAM wparam,
                                  const LPARAM lparam) {
  auto* state = reinterpret_cast<AppState*>(GetWindowLongPtrW(window, GWLP_USERDATA));
  if (message == WM_NCCREATE) {
    const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lparam);
    state = static_cast<AppState*>(create->lpCreateParams);
    state->window = window;
    SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
  }
  if (state != nullptr && state->taskbar_created != 0 && message == state->taskbar_created) {
    state->tray_added = false;
    add_or_restore_tray(*state);
    return 0;
  }

  switch (message) {
    case WM_CREATE: {
      state->status_label = CreateWindowExW(
          0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_OWNERDRAW, 0, 0, 1, 1, window,
          reinterpret_cast<HMENU>(static_cast<INT_PTR>(kStatusLabelId)),
          GetModuleHandleW(nullptr), nullptr);
      state->action_buttons = {
          create_button(window, L"&Start Buffering", naddle::ui::DesktopCommand::start_buffering),
          create_button(window, L"S&top", naddle::ui::DesktopCommand::stop_buffering),
          create_button(window, L"Save &30s", naddle::ui::DesktopCommand::save_30_seconds),
          create_button(window, L"Save &60s", naddle::ui::DesktopCommand::save_60_seconds),
          create_button(window, L"Save 1&20s", naddle::ui::DesktopCommand::save_120_seconds),
      };
      state->settings_button = CreateWindowExW(
          0, L"BUTTON", L"S&ettings", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 1, 1,
          window, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kOpenSettings)),
          GetModuleHandleW(nullptr), nullptr);
      state->library_button = CreateWindowExW(
          0, L"BUTTON", L"Clip &Library", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 1,
          1, window, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kOpenLibrary)),
          GetModuleHandleW(nullptr), nullptr);
      naddle::desktop::apply_window_theme(window);
      update_font_and_layout(*state);
      grow_window_to_fit(*state);
      update_view(*state);
      return 0;
    }
    case WM_GETMINMAXINFO:
      // Stops the window being resized smaller than its controls, which would hide them again.
      if (state != nullptr && state->required_client_width != 0) {
        const SIZE needed = required_window_size(*state);
        auto* info = reinterpret_cast<MINMAXINFO*>(lparam);
        info->ptMinTrackSize.x = needed.cx;
        info->ptMinTrackSize.y = needed.cy;
      }
      return 0;
    case WM_SIZE:
      if (state != nullptr) {
        // Studio is strictly on-demand in V2. The Recorder Host owns background duties; a
        // minimized Studio exits and releases its controller, UI, and media-preview memory.
        if (wparam == SIZE_MINIMIZED && !state->exiting) {
          state->exiting = true;
          DestroyWindow(window);
          return 0;
        }
        update_font_and_layout(*state);
      }
      return 0;
    case WM_DPICHANGED:
      if (state != nullptr) {
        const auto* suggested = reinterpret_cast<const RECT*>(lparam);
        SetWindowPos(window, nullptr, suggested->left, suggested->top,
                     suggested->right - suggested->left, suggested->bottom - suggested->top,
                     SWP_NOACTIVATE | SWP_NOZORDER);
        update_font_and_layout(*state);
        grow_window_to_fit(*state);
      }
      return 0;
    case WM_SETTINGCHANGE:
      // Follow a light/dark switch without needing a restart.
      if (state != nullptr) {
        naddle::desktop::refresh_palette();
        SetClassLongPtrW(window, GCLP_HBRBACKGROUND,
                         reinterpret_cast<LONG_PTR>(naddle::desktop::window_brush()));
        naddle::desktop::apply_window_theme(window);
        InvalidateRect(window, nullptr, TRUE);
      }
      return 0;
    case WM_CTLCOLORDLG:
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORBTN:
      if (const HBRUSH brush = naddle::desktop::handle_control_colour(message, wparam);
          brush != nullptr) {
        return reinterpret_cast<LRESULT>(brush);
      }
      break;
    case WM_DRAWITEM: {
      const auto* item = reinterpret_cast<const DRAWITEMSTRUCT*>(lparam);
      if (state == nullptr || item == nullptr) {
        return TRUE;
      }
      if (item->CtlID == kStatusLabelId) {
        const std::wstring status = utf8_to_wide(state->model.status_text);
        const std::wstring detail = utf8_to_wide(state->model.detail_text);
        naddle::desktop::draw_status_banner(*item, tone_for(state->model.tray_icon), status.c_str(),
                                            detail.c_str());
      } else {
        naddle::desktop::draw_themed_button(*item);
      }
      return TRUE;
    }
    case WM_COMMAND:
      if (state != nullptr && HIWORD(wparam) == 0) {
        const auto command_id = static_cast<std::uint16_t>(LOWORD(wparam));
        const auto instance =
            reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(window, GWLP_HINSTANCE));
        if (command_id == kOpenSettings) {
          naddle::desktop::show_settings_window(instance);
        } else if (command_id == kOpenLibrary) {
          naddle::desktop::show_library_window(instance);
        } else {
          handle_command(*state, static_cast<naddle::ui::DesktopCommand>(command_id));
        }
      }
      return 0;
    case kTrayMessage:
      if (state != nullptr) {
        const UINT notification = LOWORD(lparam);
        if (notification == WM_CONTEXTMENU || notification == NIN_SELECT ||
            notification == NIN_KEYSELECT || notification == WM_LBUTTONUP) {
          show_tray_menu(*state);
        }
      }
      return 0;
    case kControllerChanged:
      if (state != nullptr) {
        update_view(*state);
      }
      return 0;
    case kActivateExisting:
      if (state != nullptr) {
        show_status_window(*state);
      }
      return 0;
    case WM_TIMER:
      if (state != nullptr && wparam == kDiagnosticTimer) {
        state->exiting = true;
        DestroyWindow(window);
      }
      return 0;
    case WM_CLOSE:
      if (state != nullptr) {
        state->exiting = true;
      }
      break;
    case WM_DESTROY:
      if (state != nullptr) {
        state->controller.stop();
        remove_tray(*state);
        if (state->font != nullptr) {
          DeleteObject(state->font);
          state->font = nullptr;
        }
      }
      PostQuitMessage(0);
      return 0;
    default:
      break;
  }
  return DefWindowProcW(window, message, wparam, lparam);
}

[[nodiscard]] bool diagnostic_requested(const wchar_t* command_line) {
  return command_line != nullptr &&
         std::wstring_view(command_line).find(L"--diagnostic") != std::wstring_view::npos;
}

}  // namespace

int WINAPI wWinMain(const HINSTANCE instance, HINSTANCE, PWSTR command_line, int show_command) {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

  const HANDLE mutex = CreateMutexW(nullptr, FALSE, kSingleInstanceMutex);
  if (mutex == nullptr) {
    MessageBoxW(nullptr, L"Naddle could not create its single-instance guard.", L"Naddle",
                MB_OK | MB_ICONERROR);
    return EXIT_FAILURE;
  }
  if (GetLastError() == ERROR_ALREADY_EXISTS) {
    if (const HWND existing = FindWindowW(kWindowClass, nullptr); existing != nullptr) {
      PostMessageW(existing, kActivateExisting, 0, 0);
    }
    CloseHandle(mutex);
    return EXIT_SUCCESS;
  }

  WNDCLASSEXW window_class{
      .cbSize = sizeof(WNDCLASSEXW),
      .style = CS_HREDRAW | CS_VREDRAW,
      .lpfnWndProc = window_procedure,
      .hInstance = instance,
      .hIcon = LoadIconW(nullptr, IDI_APPLICATION),
      .hCursor = LoadCursorW(nullptr, IDC_ARROW),
      .hbrBackground = naddle::desktop::window_brush(),
      .lpszClassName = kWindowClass,
      .hIconSm = LoadIconW(nullptr, IDI_APPLICATION),
  };
  if (RegisterClassExW(&window_class) == 0) {
    CloseHandle(mutex);
    return EXIT_FAILURE;
  }

  AppState state(diagnostic_requested(command_line));
  state.taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
  const HWND window =
      CreateWindowExW(0, kWindowClass, L"Naddle Status", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT,
                      CW_USEDEFAULT, 620, 340, nullptr, nullptr, instance, &state);
  if (window == nullptr) {
    CloseHandle(mutex);
    return EXIT_FAILURE;
  }
  if (!state.controller.start([window] { PostMessageW(window, kControllerChanged, 0, 0); })) {
    MessageBoxW(window, utf8_to_wide(state.controller.last_error()).c_str(), L"Naddle",
                MB_OK | MB_ICONERROR);
  }

  ShowWindow(window, show_command == SW_HIDE ? SW_SHOWNORMAL : show_command);
  UpdateWindow(window);
  if (state.diagnostic) {
    SetTimer(window, kDiagnosticTimer, 1'500, nullptr);
  }

  MSG message{};
  while (GetMessageW(&message, nullptr, 0, 0) > 0) {
    TranslateMessage(&message);
    DispatchMessageW(&message);
  }
  CloseHandle(mutex);
  return static_cast<int>(message.wParam);
}
