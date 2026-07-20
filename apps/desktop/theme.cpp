#include "theme.hpp"

#include <dwmapi.h>
#include <uxtheme.h>

#include <algorithm>

namespace naddle::desktop {
namespace {

Palette g_palette;
bool g_palette_ready = false;
HBRUSH g_window_brush = nullptr;
HBRUSH g_surface_brush = nullptr;

[[nodiscard]] Palette build_palette(const bool dark) {
  if (dark) {
    return Palette{
        .dark = true,
        .window = RGB(32, 32, 32),
        .surface = RGB(45, 45, 45),
        .surface_hot = RGB(60, 60, 60),
        .border = RGB(70, 70, 70),
        .text = RGB(240, 240, 240),
        .text_muted = RGB(160, 160, 160),
        .accent = RGB(76, 160, 255),
    };
  }
  return Palette{
      .dark = false,
      .window = RGB(249, 249, 249),
      .surface = RGB(255, 255, 255),
      .surface_hot = RGB(236, 236, 236),
      .border = RGB(200, 200, 200),
      .text = RGB(26, 26, 26),
      .text_muted = RGB(100, 100, 100),
      .accent = RGB(0, 95, 184),
  };
}

void release_brushes() {
  if (g_window_brush != nullptr) {
    DeleteObject(g_window_brush);
    g_window_brush = nullptr;
  }
  if (g_surface_brush != nullptr) {
    DeleteObject(g_surface_brush);
    g_surface_brush = nullptr;
  }
}

void ensure_palette() {
  if (!g_palette_ready) {
    refresh_palette();
  }
}

// Rounded rectangles read as modern without needing any drawing library.
void fill_rounded(const HDC device, const RECT& bounds, const COLORREF fill, const COLORREF edge) {
  const HBRUSH brush = CreateSolidBrush(fill);
  const HPEN pen = CreatePen(PS_SOLID, 1, edge);
  const auto old_brush = static_cast<HBRUSH>(SelectObject(device, brush));
  const auto old_pen = static_cast<HPEN>(SelectObject(device, pen));
  const int radius = std::min<int>(8, (bounds.bottom - bounds.top) / 2);
  RoundRect(device, bounds.left, bounds.top, bounds.right, bounds.bottom, radius * 2, radius * 2);
  SelectObject(device, old_brush);
  SelectObject(device, old_pen);
  DeleteObject(brush);
  DeleteObject(pen);
}

}  // namespace

bool system_uses_dark_theme() {
  DWORD light = 1;
  DWORD size = sizeof(light);
  const LSTATUS result = RegGetValueW(
      HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
      L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size);
  return result == ERROR_SUCCESS && light == 0;
}

const Palette& palette() {
  ensure_palette();
  return g_palette;
}

void refresh_palette() {
  g_palette = build_palette(system_uses_dark_theme());
  g_palette_ready = true;
  release_brushes();
  g_window_brush = CreateSolidBrush(g_palette.window);
  g_surface_brush = CreateSolidBrush(g_palette.surface);
}

HBRUSH window_brush() {
  ensure_palette();
  return g_window_brush;
}

HBRUSH surface_brush() {
  ensure_palette();
  return g_surface_brush;
}

COLORREF tone_colour(const StatusTone tone) {
  ensure_palette();
  switch (tone) {
    case StatusTone::recording:
      return RGB(232, 72, 72);
    case StatusTone::busy:
      return RGB(232, 168, 72);
    case StatusTone::problem:
      return RGB(232, 72, 72);
    case StatusTone::idle:
      break;
  }
  return g_palette.text_muted;
}

void apply_window_theme(const HWND window) {
  ensure_palette();
  const BOOL dark = g_palette.dark ? TRUE : FALSE;
  constexpr DWORD immersive_dark_mode = 20;
  DwmSetWindowAttribute(window, static_cast<DWMWINDOWATTRIBUTE>(immersive_dark_mode), &dark,
                        sizeof(dark));
}

void apply_control_theme(const HWND control) {
  ensure_palette();
  // The dark Explorer theme is what gives list boxes and scroll bars a matching dark appearance.
  SetWindowTheme(control, g_palette.dark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
}

HBRUSH handle_control_colour(const UINT message, const WPARAM wparam) {
  ensure_palette();
  switch (message) {
    case WM_CTLCOLORDLG:
    case WM_CTLCOLORSTATIC: {
      const auto device = reinterpret_cast<HDC>(wparam);
      SetTextColor(device, g_palette.text);
      SetBkColor(device, g_palette.window);
      return g_window_brush;
    }
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX: {
      const auto device = reinterpret_cast<HDC>(wparam);
      SetTextColor(device, g_palette.text);
      SetBkColor(device, g_palette.surface);
      return g_surface_brush;
    }
    default:
      return nullptr;
  }
}

void draw_themed_button(const DRAWITEMSTRUCT& item) {
  ensure_palette();
  const bool disabled = (item.itemState & ODS_DISABLED) != 0;
  const bool pressed = (item.itemState & ODS_SELECTED) != 0;

  const COLORREF fill = pressed ? g_palette.surface_hot : g_palette.surface;
  const COLORREF edge = (item.itemState & ODS_FOCUS) != 0 ? g_palette.accent : g_palette.border;
  fill_rounded(item.hDC, item.rcItem, fill, edge);

  wchar_t text[128]{};
  GetWindowTextW(item.hwndItem, text, static_cast<int>(std::size(text)));
  SetBkMode(item.hDC, TRANSPARENT);
  SetTextColor(item.hDC, disabled ? g_palette.text_muted : g_palette.text);
  RECT bounds = item.rcItem;
  DrawTextW(item.hDC, text, -1, &bounds, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

void draw_status_banner(const DRAWITEMSTRUCT& item, const StatusTone tone, const wchar_t* status,
                        const wchar_t* detail) {
  ensure_palette();
  fill_rounded(item.hDC, item.rcItem, g_palette.surface, g_palette.border);

  const int height = item.rcItem.bottom - item.rcItem.top;
  const int padding = std::max(8, height / 8);
  const int dot = std::max(10, height / 6);
  const int dot_top = item.rcItem.top + padding + dot / 2;

  // A filled dot in the state colour reads as a status light at a glance.
  const HBRUSH brush = CreateSolidBrush(tone_colour(tone));
  const auto old_brush = static_cast<HBRUSH>(SelectObject(item.hDC, brush));
  const auto old_pen = static_cast<HPEN>(SelectObject(item.hDC, GetStockObject(NULL_PEN)));
  const int dot_left = item.rcItem.left + padding * 2;
  Ellipse(item.hDC, dot_left, dot_top, dot_left + dot, dot_top + dot);
  SelectObject(item.hDC, old_brush);
  SelectObject(item.hDC, old_pen);
  DeleteObject(brush);

  SetBkMode(item.hDC, TRANSPARENT);
  RECT line = item.rcItem;
  line.left = dot_left + dot + padding;
  line.right -= padding * 2;
  line.top += padding;
  line.bottom = line.top + dot + padding;
  SetTextColor(item.hDC, g_palette.text);
  DrawTextW(item.hDC, status, -1, &line, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

  RECT second = item.rcItem;
  second.left = line.left;
  second.right = line.right;
  second.top = line.bottom;
  second.bottom = item.rcItem.bottom - padding;
  SetTextColor(item.hDC, g_palette.text_muted);
  DrawTextW(item.hDC, detail, -1, &second,
            DT_LEFT | DT_TOP | DT_WORDBREAK | DT_END_ELLIPSIS);
}

}  // namespace naddle::desktop
