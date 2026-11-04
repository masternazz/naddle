#include <iostream>
#include <naddle/update/release.hpp>

namespace {
int failures = 0;
void expect(const bool value, const char* message) {
  if (!value) { ++failures; std::cerr << "FAIL: " << message << '\n'; }
}
}

int main() {
  using naddle::update::UpdateDirection;
  expect(naddle::update::compare_versions("0.1.0", "0.2.0").value_or(0) < 0,
         "newer version compares as upgrade");
  expect(naddle::update::compare_versions("0.2.0", "0.1.0").value_or(0) > 0,
         "older version compares as downgrade");
  expect(naddle::update::select_direction("0.1.0", "0.1.0") == UpdateDirection::none,
         "same version makes no change");
  expect(naddle::update::select_direction("0.1.0", "0.2.0") == UpdateDirection::upgrade,
         "newer selection is upgrade");
  expect(naddle::update::select_direction("0.2.0", "0.1.0") == UpdateDirection::downgrade,
         "older selection is downgrade");
  expect(!naddle::update::compare_versions("v0.1.0", "0.1.0").has_value(),
         "release tags must be strict major.minor.patch");
  return failures == 0 ? 0 : 1;
}
