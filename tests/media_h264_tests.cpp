#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <naddle/media/h264.hpp>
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

[[nodiscard]] std::vector<std::byte> bytes(
    const std::initializer_list<unsigned int> values) {
  std::vector<std::byte> output;
  output.reserve(values.size());
  for (const auto value : values) {
    output.push_back(static_cast<std::byte>(value));
  }
  return output;
}

void test_annex_b_to_avcc() {
  const auto access_unit = bytes({
      0, 0, 0, 1, 0x67, 0x42, 0xC0, 0x1E, 0xD9, 0x01, 0x40, 0x7B, 0x20,
      0, 0, 1, 0x68, 0xCE, 0x3C, 0x80,
      0, 0, 0, 1, 0x65, 0x88, 0x84,
  });
  const auto parsed = naddle::media::parse_annex_b_access_unit(access_unit);
  expect(parsed.succeeded(), "mixed three/four-byte Annex-B start codes parse");
  expect(parsed.access_unit.sequence_parameter_sets.size() == 1, "one SPS extracted");
  expect(parsed.access_unit.picture_parameter_sets.size() == 1, "one PPS extracted");
  expect(parsed.access_unit.contains_idr, "IDR NAL detected");
  expect(parsed.access_unit.avcc_payload ==
             bytes({0, 0, 0, 9, 0x67, 0x42, 0xC0, 0x1E, 0xD9, 0x01, 0x40,
                    0x7B, 0x20, 0, 0, 0, 4, 0x68, 0xCE, 0x3C, 0x80,
                    0, 0, 0, 3, 0x65, 0x88, 0x84}),
         "NAL start codes become four-byte AVCC lengths");

  std::string error;
  const auto codec_private = naddle::media::make_avc_decoder_configuration_record(
      parsed.access_unit.sequence_parameter_sets,
      parsed.access_unit.picture_parameter_sets, &error);
  expect(codec_private.has_value(), "SPS/PPS produce AVCDecoderConfigurationRecord");
  expect(codec_private && naddle::media::validate_avc_decoder_configuration_record(
                              *codec_private, &error),
         "generated AVCDecoderConfigurationRecord validates");
  expect(naddle::media::avcc_access_unit_contains_idr(parsed.access_unit.avcc_payload),
         "IDR is visible in converted AVCC payload");
}

void test_non_idr_and_malformed_inputs() {
  const auto non_idr = naddle::media::parse_annex_b_access_unit(
      bytes({0, 0, 1, 0x41, 0x9A, 0x22}));
  expect(non_idr.succeeded() && !non_idr.access_unit.contains_idr,
         "non-IDR access unit parses without keyframe classification");
  expect(!naddle::media::avcc_access_unit_contains_idr(non_idr.access_unit.avcc_payload),
         "non-IDR AVCC payload is not a keyframe");

  expect(!naddle::media::parse_annex_b_access_unit(bytes({0x65, 1, 2})).succeeded(),
         "missing start code rejected");
  expect(!naddle::media::parse_annex_b_access_unit(
              bytes({0, 0, 1, 0, 0, 1, 0x65, 1})).succeeded(),
         "empty NAL rejected");
  expect(!naddle::media::parse_annex_b_access_unit(
              bytes({0, 0, 1, 0x78, 1})).succeeded(),
         "unsupported aggregate NAL rejected");

  std::string error;
  expect(!naddle::media::make_avc_decoder_configuration_record(
              {bytes({0x67, 0x42, 0, 0x1E})}, {}, &error)
              .has_value(),
         "configuration without PPS rejected");
  expect(!naddle::media::validate_avc_decoder_configuration_record(
              bytes({1, 0x42, 0, 0x1E, 0xFF, 0xE1, 0, 9, 0x67}), &error),
         "truncated AVCDecoderConfigurationRecord rejected");
}

}  // namespace

int main() {
  test_annex_b_to_avcc();
  test_non_idr_and_malformed_inputs();
  if (failures == 0) {
    std::cout << "All Naddle media H.264 tests passed.\n";
    return EXIT_SUCCESS;
  }
  std::cerr << failures << " media H.264 test(s) failed.\n";
  return EXIT_FAILURE;
}
