#pragma once

#include <naddle/capture/source.hpp>

namespace naddle::capture {

// Returns active desktop displays in a deterministic layout order: primary first, followed by
// desktop position and persistent ID.
[[nodiscard]] DisplayEnumeration enumerate_displays();

// Returns capture-eligible top-level windows in the z-order reported by Windows. Tool windows,
// shell surfaces, cloaked windows, empty-title windows, and non-app owned popups are omitted.
[[nodiscard]] WindowEnumeration enumerate_windows();

}  // namespace naddle::capture
