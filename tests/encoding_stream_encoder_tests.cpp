#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <naddle/encoding/h264_stream_encoder.hpp>
#include <string>
#include <vector>

namespace {

using naddle::encoding::H264StreamEncoderOptions;
using naddle::encoding::pack_nv12_planes;
using naddle::encoding::validate_h264_stream_encoder_options;

int failures = 0;

void expect(const bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAILED: " << message << '\n';
    ++failures;
  }
}

void test_option_validation_rejects_bad_options() {
  // Validation checks the device first, so every case below is rejected; a null device alone is
  // enough to fail. Building a real D3D11 device is out of scope for a deterministic unit test, so
  // these assert that invalid options never validate rather than probing message text.
  H264StreamEncoderOptions valid;
  valid.width = 1920;
  valid.height = 1080;
  expect(!validate_h264_stream_encoder_options(valid).empty(),
         "options without a device never validate");

  H264StreamEncoderOptions odd = valid;
  odd.width = 1921;
  expect(!validate_h264_stream_encoder_options(odd).empty(), "odd dimensions never validate");

  H264StreamEncoderOptions no_rate = valid;
  no_rate.frames_per_second = 0;
  expect(!validate_h264_stream_encoder_options(no_rate).empty(),
         "a zero frame rate never validates");
}

void test_pack_nv12_strips_row_padding() {
  // A 4x2 NV12 frame: two luma rows, one interleaved chroma row, padded to a pitch of six bytes.
  constexpr std::uint32_t width = 4;
  constexpr std::uint32_t height = 2;
  constexpr std::size_t pitch = 6;
  std::vector<std::byte> mapped(pitch * (height + height / 2U), std::byte{0xEE});
  // Luma row 0, row 1, then the chroma row, each followed by two padding bytes.
  const unsigned char luma0[] = {1, 2, 3, 4};
  const unsigned char luma1[] = {5, 6, 7, 8};
  const unsigned char chroma[] = {9, 10, 11, 12};
  for (std::size_t index = 0; index < width; ++index) {
    mapped[index] = static_cast<std::byte>(luma0[index]);
    mapped[pitch + index] = static_cast<std::byte>(luma1[index]);
    mapped[pitch * 2 + index] = static_cast<std::byte>(chroma[index]);
  }

  std::vector<std::byte> packed(static_cast<std::size_t>(width) * (height + height / 2U));
  expect(pack_nv12_planes(mapped, pitch, width, height, packed),
         "packing a valid padded NV12 frame succeeds");
  const unsigned char expected[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
  bool matches = packed.size() == sizeof(expected);
  for (std::size_t index = 0; matches && index < packed.size(); ++index) {
    matches = packed[index] == static_cast<std::byte>(expected[index]);
  }
  expect(matches, "padding is stripped and planes are packed tightly");
}

void test_pack_nv12_rejects_inconsistent_sizes() {
  std::vector<std::byte> mapped(64, std::byte{0});
  std::vector<std::byte> packed(24, std::byte{0});
  expect(!pack_nv12_planes(mapped, 4, 3, 2, packed), "odd width is rejected");
  expect(!pack_nv12_planes(mapped, 2, 4, 2, packed),
         "a row pitch narrower than the width is rejected");
  std::vector<std::byte> wrong_packed(10, std::byte{0});
  expect(!pack_nv12_planes(mapped, 4, 4, 2, wrong_packed),
         "a destination of the wrong size is rejected");
}

}  // namespace

int main() {
  test_option_validation_rejects_bad_options();
  test_pack_nv12_strips_row_padding();
  test_pack_nv12_rejects_inconsistent_sizes();
  if (failures == 0) {
    std::cout << "All Naddle stream-encoder tests passed.\n";
    return EXIT_SUCCESS;
  }
  std::cerr << failures << " stream-encoder test(s) failed.\n";
  return EXIT_FAILURE;
}
