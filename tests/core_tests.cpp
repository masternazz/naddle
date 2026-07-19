#include <cstdlib>
#include <iostream>
#include <naddle/system/capabilities.hpp>
#include <string_view>

namespace {

int failures = 0;

void expect_equal(const std::string_view actual, const std::string_view expected,
                  const std::string_view name) {
  if (actual == expected) {
    return;
  }

  std::cerr << "FAILED: " << name << "\n"
            << "  expected: " << expected << "\n"
            << "  actual:   " << actual << "\n";
  ++failures;
}

}  // namespace

int main() {
  expect_equal(naddle::vendor_name(0x10DE), "NVIDIA", "NVIDIA vendor ID");
  expect_equal(naddle::vendor_name(0x1002), "AMD", "AMD vendor ID");
  expect_equal(naddle::vendor_name(0x8086), "Intel", "Intel vendor ID");
  expect_equal(naddle::vendor_name(0), "Unknown", "unknown vendor ID");

  expect_equal(naddle::format_bytes(0), "0 B", "zero bytes");
  expect_equal(naddle::format_bytes(1024), "1.00 KiB", "one kibibyte");
  expect_equal(naddle::format_bytes(1'073'741'824), "1.00 GiB", "one gibibyte");

  if (failures == 0) {
    std::cout << "All Naddle core tests passed.\n";
    return EXIT_SUCCESS;
  }

  std::cerr << failures << " test(s) failed.\n";
  return EXIT_FAILURE;
}
