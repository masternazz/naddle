#include <cstdlib>
#include <iostream>
#include <naddle/recording/replay_recorder.hpp>
#include <string>

namespace {

using naddle::recording::fit_encode_dimensions;

int failures = 0;

void expect(const bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAILED: " << message << '\n';
    ++failures;
  }
}

void test_downscales_to_the_ceiling() {
  // The bug this covers: a 4K display with a 1080p profile used to encode 4K.
  const auto fitted = fit_encode_dimensions(3840, 2160, 1920, 1080);
  expect(fitted.width == 1920 && fitted.height == 1080, "4K fits into a 1080p ceiling exactly");

  const auto to_1440 = fit_encode_dimensions(3840, 2160, 2560, 1440);
  expect(to_1440.width == 2560 && to_1440.height == 1440, "4K fits into a 1440p ceiling");
}

void test_never_upscales() {
  const auto fitted = fit_encode_dimensions(1920, 1080, 3840, 2160);
  expect(fitted.width == 1920 && fitted.height == 1080,
         "a display smaller than the ceiling is left alone");
}

void test_zero_ceiling_means_native() {
  const auto no_width = fit_encode_dimensions(2560, 1440, 0, 1080);
  expect(no_width.width == 2560 && no_width.height == 1440, "a zero width ceiling records native");
  const auto no_limit = fit_encode_dimensions(2560, 1440, 0, 0);
  expect(no_limit.width == 2560 && no_limit.height == 1440, "no ceiling records native");
}

void test_preserves_aspect_ratio_on_ultrawide() {
  // 21:9 constrained by a 16:9 box must stay 21:9 rather than stretch.
  // 1440 * (1920/3440) is 803.7, which rounds down to the nearest even value.
  const auto fitted = fit_encode_dimensions(3440, 1440, 1920, 1080);
  expect(fitted.width == 1920, "the constrained axis reaches the ceiling");
  expect(fitted.height == 802, "the free axis keeps the source aspect ratio, rounded even");
  expect(fitted.height <= 1080, "the result stays inside the ceiling");
}

void test_results_are_even() {
  // NV12 requires even dimensions; odd sources and odd scale results must round down.
  const auto odd_source = fit_encode_dimensions(1921, 1081, 0, 0);
  expect(odd_source.width % 2 == 0 && odd_source.height % 2 == 0,
         "an odd capture size is rounded to even");
  const auto scaled = fit_encode_dimensions(3440, 1440, 1280, 720);
  expect(scaled.width % 2 == 0 && scaled.height % 2 == 0, "scaled results are even");
}

}  // namespace

int main() {
  test_downscales_to_the_ceiling();
  test_never_upscales();
  test_zero_ceiling_means_native();
  test_preserves_aspect_ratio_on_ultrawide();
  test_results_are_even();
  if (failures == 0) {
    std::cout << "All Naddle encode-dimension tests passed.\n";
    return EXIT_SUCCESS;
  }
  std::cerr << failures << " encode-dimension test(s) failed.\n";
  return EXIT_FAILURE;
}
