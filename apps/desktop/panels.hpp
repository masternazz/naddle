#pragma once

#include <Windows.h>

namespace naddle::desktop {

// Opens the settings editor window, creating it if needed and bringing it to the foreground.
void show_settings_window(HINSTANCE instance);

// Opens the clip library window, creating it if needed and bringing it to the foreground.
void show_library_window(HINSTANCE instance);

}  // namespace naddle::desktop
