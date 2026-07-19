#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <naddle/encoding/hardware_h264_sample.hpp>
#include <string>
#include <vector>

namespace {

int failures = 0;

void expect(const bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAILED: " << message << '\n';
    ++failures;
  }
}

template <typename Actual, typename Expected>
void expect_equal(const Actual& actual, const Expected& expected, const std::string& message) {
  expect(actual == expected, message);
}

[[nodiscard]] std::vector<std::byte> bytes(const std::initializer_list<unsigned int> values) {
  std::vector<std::byte> output;
  output.reserve(values.size());
  for (const auto value : values) {
    output.push_back(static_cast<std::byte>(value));
  }
  return output;
}

void test_options() {
  naddle::encoding::HardwareH264SampleOptions options;
  expect(!naddle::encoding::validate_hardware_h264_sample_options(options).empty(),
         "output path is required");
  options.output_path = "proof.h264";
  expect(naddle::encoding::validate_hardware_h264_sample_options(options).empty(),
         "default sample options with a path are valid");

  options.width = 319;
  expect(!naddle::encoding::validate_hardware_h264_sample_options(options).empty(),
         "odd NV12 width rejected");
  options.width = 320;
  options.frames_per_second = 0;
  expect(!naddle::encoding::validate_hardware_h264_sample_options(options).empty(),
         "zero FPS rejected");
  options.frames_per_second = 30;
  options.frame_count = 0;
  expect(!naddle::encoding::validate_hardware_h264_sample_options(options).empty(),
         "zero frames rejected");
  options.frame_count = 30;
  options.bitrate = 1;
  expect(!naddle::encoding::validate_hardware_h264_sample_options(options).empty(),
         "tiny bitrate rejected");
  options.bitrate = 2'000'000;
  options.event_timeout = std::chrono::milliseconds::zero();
  expect(!naddle::encoding::validate_hardware_h264_sample_options(options).empty(),
         "zero event timeout rejected");
}

void test_length_prefixed_conversion() {
  const auto sample = bytes({0, 0, 0, 3, 0x65, 0xAA, 0xBB, 0, 0, 0, 2, 0x41, 0xCC});
  const auto converted = naddle::encoding::normalize_h264_sample_to_annex_b(sample);
  expect(converted.has_value(), "valid four-byte NAL lengths convert");
  const auto expected = bytes({0, 0, 0, 1, 0x65, 0xAA, 0xBB, 0, 0, 0, 1, 0x41, 0xCC});
  expect_equal(*converted, expected, "length prefixes become four-byte start codes");

  const auto malformed = bytes({0, 0, 0, 10, 0x65});
  expect(!naddle::encoding::normalize_h264_sample_to_annex_b(malformed).has_value(),
         "out-of-bounds NAL length rejected");
  expect(!naddle::encoding::normalize_h264_sample_to_annex_b({}).has_value(),
         "empty sample rejected");
}

void test_existing_annex_b() {
  const auto sample = bytes({0, 0, 1, 0x65, 0xAA, 0, 0, 0, 1, 0x41, 0xBB});
  const auto converted = naddle::encoding::normalize_h264_sample_to_annex_b(sample);
  expect(converted.has_value(), "existing Annex-B accepted");
  expect_equal(*converted, sample, "existing Annex-B preserved exactly");
}

void test_avc_configuration_conversion() {
  // version/profile/compatibility/level, 4-byte lengths, one SPS, one PPS.
  const auto header =
      bytes({1, 100, 0, 40, 0xFF, 0xE1, 0, 4, 0x67, 0x64, 0, 0x28, 1, 0, 3, 0x68, 0xEE, 0x3C});
  const auto converted = naddle::encoding::normalize_h264_sequence_header_to_annex_b(header);
  expect(converted.has_value(), "AVC configuration record converts");
  const auto expected = bytes({0, 0, 0, 1, 0x67, 0x64, 0, 0x28, 0, 0, 0, 1, 0x68, 0xEE, 0x3C});
  expect_equal(*converted, expected, "AVC SPS and PPS become Annex-B NALs");

  const auto malformed = bytes({1, 100, 0, 40, 0xFF, 0xE1, 0, 9, 0x67});
  expect(!naddle::encoding::normalize_h264_sequence_header_to_annex_b(malformed).has_value(),
         "malformed AVC configuration rejected");
  expect(naddle::encoding::normalize_h264_sequence_header_to_annex_b({})->empty(),
         "missing sequence header is a valid empty prefix");
}

void test_inspection() {
  const auto stream = bytes({0,    0,    0, 1, 0x67, 0x64, 0,    0x28, 0, 0, 0, 1,    0x68,
                             0xEE, 0x3C, 0, 0, 1,    0x65, 0xAA, 0xBB, 0, 0, 1, 0x41, 0xCC});
  const auto inspection = naddle::encoding::inspect_annex_b_h264(stream);
  expect(inspection.valid, "SPS/PPS/VCL stream validates");
  expect_equal(inspection.nal_unit_count, std::size_t{4}, "NAL units counted");
  expect_equal(inspection.access_unit_count, std::size_t{2}, "VCL units counted");
  expect(inspection.has_sequence_parameter_set, "SPS detected");
  expect(inspection.has_picture_parameter_set, "PPS detected");
  expect(inspection.has_idr_frame, "IDR detected");
  expect(inspection.has_non_idr_frame, "non-IDR detected");

  const auto no_parameters = bytes({0, 0, 0, 1, 0x65, 0xAA});
  const auto invalid = naddle::encoding::inspect_annex_b_h264(no_parameters);
  expect(!invalid.valid, "VCL-only stream rejected");
  expect(!invalid.detail.empty(), "invalid inspection is actionable");
}

void test_status_names() {
  expect_equal(std::string(naddle::encoding::to_string(
                   naddle::encoding::HardwareSampleStatus::HardwareUnavailable)),
               std::string("hardware_unavailable"), "hardware unavailable status name");
  expect_equal(
      std::string(naddle::encoding::to_string(naddle::encoding::HardwareSampleStatus::Succeeded)),
      std::string("succeeded"), "success status name");
}

}  // namespace

int main() {
  test_options();
  test_length_prefixed_conversion();
  test_existing_annex_b();
  test_avc_configuration_conversion();
  test_inspection();
  test_status_names();

  if (failures == 0) {
    std::cout << "All Naddle H.264 Annex-B tests passed.\n";
    return EXIT_SUCCESS;
  }
  std::cerr << failures << " H.264 Annex-B test(s) failed.\n";
  return EXIT_FAILURE;
}
