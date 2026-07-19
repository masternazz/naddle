#include <chrono>
#include <cstdlib>
#include <iostream>
#include <naddle/core/diagnostics.hpp>
#include <string>
#include <string_view>

namespace {

int failures = 0;

void expect_true(const bool condition, const std::string_view name) {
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

}  // namespace

int main() {
  expect_true(naddle::is_sensitive_log_key("Authorization"), "authorization is sensitive");
  expect_true(naddle::is_sensitive_log_key("refresh_token"), "token is sensitive");
  expect_true(naddle::is_sensitive_log_key("raw_audio_samples"), "audio samples are sensitive");
  expect_true(!naddle::is_sensitive_log_key("sample_rate"), "sample rate is safe");

  expect_equal(naddle::sanitize_log_value("password", "do-not-print"), "[REDACTED]",
               "password redaction");
  expect_equal(naddle::sanitize_log_value("device", "line one\nline two"), "line one line two",
               "control character removal");
  expect_equal(naddle::sanitize_log_value("value", "123456", 3), "123...", "length limit");

  const naddle::LogEvent event{
      .timestamp = std::chrono::system_clock::time_point{},
      .level = naddle::LogLevel::warning,
      .subsystem = naddle::Subsystem::audio,
      .message = "device changed",
      .fields = {{"device_id", "speaker-1"}, {"access_token", "private"}},
  };
  const std::string formatted = naddle::format_log_event(event);
  expect_true(formatted.find("1970-01-01T00:00:00.000Z warning audio") != std::string::npos,
              "stable event prefix");
  expect_true(formatted.find("device_id=\"speaker-1\"") != std::string::npos,
              "safe field retained");
  expect_true(formatted.find("access_token=\"[REDACTED]\"") != std::string::npos,
              "sensitive field redacted");
  expect_true(formatted.find("private") == std::string::npos, "secret absent from output");

  if (failures == 0) {
    std::cout << "All Naddle diagnostics tests passed.\n";
    return EXIT_SUCCESS;
  }
  return EXIT_FAILURE;
}
