#pragma once

#include <Windows.h>

namespace naddle::desktop {

// Opens the settings editor window, creating it if needed and bringing it to the foreground.
void show_settings_window(HINSTANCE instance);

// Opens the persisted per-game profile editor from Settings.
void show_profiles_window(HINSTANCE instance);

// Opens the clip library window, creating it if needed and bringing it to the foreground.
void show_library_window(HINSTANCE instance);

// Opens the user-initiated update check. It never downloads or installs a package.
void show_updates_window(HINSTANCE instance);

}  // namespace naddle::desktop
