#pragma once

#include <Windows.h>

namespace naddle::desktop {

// Recording state drives the colour of the status indicator.
enum class StatusTone { idle, recording, busy, problem };

// Palette for the current system theme. Naddle follows the Windows app theme rather than imposing
// its own, so a light-themed desktop still gets a light window.
struct Palette {
  bool dark{};
  COLORREF window{};       // Window background.
  COLORREF surface{};      // Raised areas: buttons, fields, list backgrounds.
  COLORREF surface_hot{};  // Pressed or highlighted surface.
  COLORREF border{};
  COLORREF text{};
  COLORREF text_muted{};
  COLORREF accent{};
};

[[nodiscard]] bool system_uses_dark_theme();

// The palette for the current theme. Call refresh_palette after a WM_SETTINGCHANGE so a theme
// switch is picked up without restarting.
[[nodiscard]] const Palette& palette();
void refresh_palette();

[[nodiscard]] HBRUSH window_brush();
[[nodiscard]] HBRUSH surface_brush();

[[nodiscard]] COLORREF tone_colour(StatusTone tone);

// Applies the immersive dark title bar and asks common controls to use their dark variants, which
// is what gives list boxes and scroll bars a matching appearance.
void apply_window_theme(HWND window);
void apply_control_theme(HWND control);

// Handles the WM_CTLCOLOR* family. Returns the brush to use, or nullptr when the message is not one
// of those and the caller should fall through to the default handler.
[[nodiscard]] HBRUSH handle_control_colour(UINT message, WPARAM wparam);

// Draws an owner-drawn push button. Standard buttons cannot be themed dark, so they are drawn here.
void draw_themed_button(const DRAWITEMSTRUCT& item);

// Draws the status banner: a state dot, the status line, and a detail line beneath it.
void draw_status_banner(const DRAWITEMSTRUCT& item, StatusTone tone, const wchar_t* status,
                        const wchar_t* detail);

}  // namespace naddle::desktop
