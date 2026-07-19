#include <cstdlib>
#include <iostream>
#include <naddle/capture/detail/source_rules.hpp>
#include <string_view>

namespace {

int failures = 0;

void expect(const bool condition, const std::string_view name) {
  if (!condition) {
    std::cerr << "FAILED: " << name << '\n';
    ++failures;
  }
}

void expect_equal(const std::string_view actual, const std::string_view expected,
                  const std::string_view name) {
  if (actual != expected) {
    std::cerr << "FAILED: " << name << "\n  expected: " << expected << "\n  actual:   " << actual
              << '\n';
    ++failures;
  }
}

[[nodiscard]] naddle::capture::detail::WindowTraits eligible_window() {
  return naddle::capture::detail::WindowTraits{
      .title = "Naddle test game",
      .bounds = {.left = 10, .top = 20, .right = 1290, .bottom = 740},
      .visible = true,
  };
}

}  // namespace

int main() {
  using naddle::capture::detail::is_window_eligible;
  using naddle::capture::detail::window_exclusion;
  using naddle::capture::detail::WindowExclusion;

  expect(is_window_eligible(eligible_window()), "normal top-level window is eligible");

  auto traits = eligible_window();
  traits.visible = false;
  expect(window_exclusion(traits) == WindowExclusion::invisible, "invisible window excluded");

  traits = eligible_window();
  traits.title = {};
  expect(window_exclusion(traits) == WindowExclusion::no_title, "untitled window excluded");

  traits = eligible_window();
  traits.tool_window = true;
  expect(window_exclusion(traits) == WindowExclusion::tool_window, "tool window excluded");

  traits = eligible_window();
  traits.cloaked = true;
  expect(window_exclusion(traits) == WindowExclusion::cloaked, "cloaked window excluded");

  traits = eligible_window();
  traits.has_owner = true;
  expect(window_exclusion(traits) == WindowExclusion::owned_popup, "owned popup excluded");
  traits.app_window = true;
  expect(is_window_eligible(traits), "owned app window remains eligible");

  traits = eligible_window();
  traits.bounds.right = traits.bounds.left;
  expect(window_exclusion(traits) == WindowExclusion::invalid_bounds, "empty bounds excluded");

  expect_equal(naddle::capture::detail::make_window_id(0x1234), "window:0x1234",
               "opaque window ID");
  expect_equal(naddle::capture::detail::format_refresh_rate(60, 1), "60 Hz",
               "integer refresh rate");
  expect_equal(naddle::capture::detail::format_refresh_rate(60'000, 1'001), "59.94 Hz",
               "fractional refresh rate");
  expect_equal(naddle::capture::detail::format_refresh_rate(60, 0), "unknown",
               "invalid refresh rate");

  const naddle::capture::DisplaySource display{
      .device_name = "DISPLAY1",
      .display_name = "Test monitor",
      .bounds = {.left = 0, .top = 0, .right = 2560, .bottom = 1440},
      .refresh_rate_numerator = 144,
      .refresh_rate_denominator = 1,
  };
  expect_equal(naddle::capture::detail::make_display_label(display),
               "Test monitor (2560x1440 @ 144 Hz)", "display label");

  const naddle::capture::WindowSource window{
      .title = "A Game",
      .process_name = "game.exe",
  };
  expect_equal(naddle::capture::detail::make_window_label(window), "A Game — game.exe",
               "window label");

  if (failures == 0) {
    std::cout << "All Naddle capture source tests passed.\n";
    return EXIT_SUCCESS;
  }
  std::cerr << failures << " capture source test(s) failed.\n";
  return EXIT_FAILURE;
}
