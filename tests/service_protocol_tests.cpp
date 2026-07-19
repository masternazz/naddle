#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <naddle/service/protocol.hpp>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

int failures = 0;

template <typename Actual, typename Expected>
void expect_equal(const Actual& actual, const Expected& expected, const std::string_view name) {
  if (actual == expected) {
    return;
  }
  std::cerr << "FAILED: " << name << '\n';
  ++failures;
}

void expect_true(const bool condition, const std::string_view name) {
  if (!condition) {
    std::cerr << "FAILED: " << name << '\n';
    ++failures;
  }
}

void hello_has_a_deterministic_wire_format() {
  const auto encoded =
      naddle::service::encode_message(naddle::service::make_hello(0x0102030405060708ULL, 1, 3));
  expect_true(encoded.has_value(), "hello encodes");
  if (!encoded) {
    return;
  }

  constexpr std::array<std::uint8_t, 28> expected = {
      0x4E, 0x41, 0x44, 0x4C, 0x18, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0x00, 0x04, 0x00,
      0x00, 0x00, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01, 0x01, 0x00, 0x03, 0x00,
  };
  expect_equal(encoded->size(), expected.size(), "hello frame size");
  if (encoded->size() == expected.size()) {
    for (std::size_t index = 0; index < expected.size(); ++index) {
      expect_equal(std::to_integer<std::uint8_t>((*encoded)[index]), expected[index],
                   "hello frame byte");
    }
  }

  const auto decoded = naddle::service::decode_message(*encoded);
  expect_true(decoded.message.has_value(), "hello decodes");
  if (decoded.message) {
    const auto hello = naddle::service::parse_hello(*decoded.message);
    expect_true(hello.has_value(), "hello payload parses");
    if (hello) {
      expect_equal(hello->minimum_version, std::uint16_t{1}, "hello minimum version");
      expect_equal(hello->maximum_version, std::uint16_t{3}, "hello maximum version");
    }
  }
}

void typed_payloads_round_trip() {
  using namespace naddle::service;
  const Message status_message = make_status_response(
      9, RecorderStatus{
             .state = RecorderState::buffering, .settings_revision = 44, .saved_clip_count = 7});
  const auto status_frame = encode_message(status_message);
  const auto decoded_status = status_frame ? decode_message(*status_frame) : DecodeResult{};
  const auto status = decoded_status.message ? parse_status_response(*decoded_status.message)
                                             : std::optional<RecorderStatus>{};
  expect_true(status.has_value(), "status response round trip");
  if (status) {
    expect_equal(status->state, RecorderState::buffering, "status state");
    expect_equal(status->settings_revision, std::uint64_t{44}, "status revision");
    expect_equal(status->saved_clip_count, std::uint64_t{7}, "status clip count");
  }

  const Message result_message =
      make_command_result(10, CommandResult{.code = CommandCode::invalid_state,
                                            .applied_settings_revision = 44,
                                            .detail = "already buffering"});
  const auto result_frame = encode_message(result_message);
  const auto decoded_result = result_frame ? decode_message(*result_frame) : DecodeResult{};
  const auto result = decoded_result.message ? parse_command_result(*decoded_result.message)
                                             : std::optional<CommandResult>{};
  expect_true(result.has_value(), "command result round trip");
  if (result) {
    expect_equal(result->code, CommandCode::invalid_state, "command result code");
    expect_equal(result->detail, std::string("already buffering"), "command result detail");
  }
}

void malformed_frames_are_rejected_without_allocation() {
  using namespace naddle::service;
  const auto valid = encode_message(make_hello(1, 1, 1));
  if (!valid) {
    expect_true(false, "malformed test fixture encodes");
    return;
  }

  expect_equal(decode_message(std::span(valid->data(), 4)).error, ProtocolError::incomplete_header,
               "truncated header");

  auto modified = *valid;
  modified[0] = std::byte{0};
  expect_equal(decode_message(modified).error, ProtocolError::bad_magic, "bad magic");

  modified = *valid;
  modified[10] = std::byte{1};
  expect_equal(decode_message(modified).error, ProtocolError::reserved_flags,
               "reserved header flags");

  modified = *valid;
  for (std::size_t index = 16; index < 24; ++index) {
    modified[index] = std::byte{0};
  }
  expect_equal(decode_message(modified).error, ProtocolError::zero_request_id, "zero request ID");

  modified = *valid;
  modified[12] = std::byte{0x01};
  modified[13] = std::byte{0x10};
  expect_equal(decode_message(modified).error, ProtocolError::payload_too_large,
               "oversized declared payload");

  modified = *valid;
  modified.pop_back();
  expect_equal(decode_message(modified).error, ProtocolError::frame_size_mismatch,
               "declared frame mismatch");
}

void command_constraints_are_enforced() {
  using namespace naddle::service;
  expect_true(!encode_message(make_apply_settings(1, 0)).has_value(),
              "zero settings revision rejected");
  expect_true(!encode_message(make_save_clip(2, 0)).has_value(), "zero duration rejected");
  expect_true(!encode_message(make_save_clip(3, 3'600'001)).has_value(),
              "duration over one hour rejected");

  const std::string long_detail(maximum_result_detail_size + 100, 'x');
  const auto result = parse_command_result(make_command_result(
      4, CommandResult{.code = CommandCode::internal_error, .detail = long_detail}));
  expect_true(result.has_value(), "bounded result detail validates");
  if (result) {
    expect_equal(result->detail.size(), maximum_result_detail_size, "result detail truncation");
  }
}

}  // namespace

int main() {
  hello_has_a_deterministic_wire_format();
  typed_payloads_round_trip();
  malformed_frames_are_rejected_without_allocation();
  command_constraints_are_enforced();

  if (failures == 0) {
    std::cout << "All Naddle service protocol tests passed.\n";
    return EXIT_SUCCESS;
  }
  std::cerr << failures << " service protocol test(s) failed.\n";
  return EXIT_FAILURE;
}
