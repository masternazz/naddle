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
  constexpr std::string_view release = R"({"tag_name":"0.2.0","html_url":"https://github.com/masternazz/naddle/releases/tag/0.2.0","assets":[{"name":"notes.txt","browser_download_url":"https://example.invalid/notes"},{"name":"Naddle-0.2.0.zip","browser_download_url":"https://example.invalid/Naddle-0.2.0.zip"}]})";
  const auto parsed = naddle::update::parse_github_release(release);
  expect(parsed.has_value() && parsed->package_url == "https://example.invalid/Naddle-0.2.0.zip",
         "selects only the matching versioned ZIP asset");
  expect(!naddle::update::parse_github_release(
              R"({"tag_name":"0.2.0","html_url":"https://example.invalid","assets":[{"name":"Naddle-0.1.0.zip","browser_download_url":"https://example.invalid/old.zip"}]})")
              .has_value(),
         "rejects a release without its matching ZIP asset");
  return failures == 0 ? 0 : 1;
}
