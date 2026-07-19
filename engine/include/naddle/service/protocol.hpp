#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace naddle::service {

inline constexpr std::uint32_t protocol_magic = 0x4C44414E;  // "NADL" little-endian.
inline constexpr std::uint16_t protocol_version = 1;
inline constexpr std::size_t protocol_header_size = 24;
inline constexpr std::size_t maximum_payload_size = 4'096;
inline constexpr std::size_t maximum_frame_size = protocol_header_size + maximum_payload_size;
inline constexpr std::size_t maximum_result_detail_size = 512;

enum class MessageKind : std::uint16_t {
  hello = 1,
  hello_ack = 2,
  status_request = 3,
  status_response = 4,
  start_buffering = 5,
  stop_buffering = 6,
  apply_settings = 7,
  save_clip = 8,
  command_result = 9,
};

enum class RecorderState : std::uint8_t {
  stopped = 0,
  starting = 1,
  buffering = 2,
  saving = 3,
  faulted = 4,
};

enum class CommandCode : std::uint16_t {
  success = 0,
  invalid_state = 1,
  unsupported_version = 2,
  invalid_settings_revision = 3,
  invalid_duration = 4,
  duplicate_request_id = 5,
  malformed_request = 6,
  internal_error = 7,
};

enum class ProtocolError {
  none,
  incomplete_header,
  bad_magic,
  unsupported_header,
  unsupported_version,
  unknown_message_kind,
  reserved_flags,
  zero_request_id,
  payload_too_large,
  frame_size_mismatch,
  invalid_payload,
};

struct Message {
  std::uint16_t version{protocol_version};
  MessageKind kind{MessageKind::hello};
  std::uint64_t request_id{};
  std::vector<std::byte> payload;
};

struct DecodeResult {
  std::optional<Message> message;
  ProtocolError error{ProtocolError::none};
  std::string detail;
};

struct Hello {
  std::uint16_t minimum_version{};
  std::uint16_t maximum_version{};
};

struct HelloAck {
  std::uint16_t selected_version{};
  std::uint32_t capabilities{};
};

struct RecorderStatus {
  RecorderState state{RecorderState::stopped};
  std::uint64_t settings_revision{};
  std::uint64_t saved_clip_count{};
};

struct CommandResult {
  CommandCode code{CommandCode::success};
  std::uint64_t applied_settings_revision{};
  std::string detail;
};

[[nodiscard]] std::optional<std::vector<std::byte>> encode_message(const Message& message,
                                                                   std::string* error = nullptr);
[[nodiscard]] DecodeResult decode_message(std::span<const std::byte> frame);
[[nodiscard]] bool validate_message(const Message& message, std::string* error = nullptr);

[[nodiscard]] Message make_hello(std::uint64_t request_id, std::uint16_t minimum_version,
                                 std::uint16_t maximum_version);
[[nodiscard]] Message make_hello_ack(std::uint64_t request_id, std::uint16_t selected_version,
                                     std::uint32_t capabilities = 0);
[[nodiscard]] Message make_status_request(std::uint64_t request_id);
[[nodiscard]] Message make_status_response(std::uint64_t request_id, const RecorderStatus& status);
[[nodiscard]] Message make_start_buffering(std::uint64_t request_id);
[[nodiscard]] Message make_stop_buffering(std::uint64_t request_id);
[[nodiscard]] Message make_apply_settings(std::uint64_t request_id, std::uint64_t revision);
[[nodiscard]] Message make_save_clip(std::uint64_t request_id, std::uint32_t duration_ms);
[[nodiscard]] Message make_command_result(std::uint64_t request_id, const CommandResult& result);

[[nodiscard]] std::optional<Hello> parse_hello(const Message& message);
[[nodiscard]] std::optional<HelloAck> parse_hello_ack(const Message& message);
[[nodiscard]] std::optional<RecorderStatus> parse_status_response(const Message& message);
[[nodiscard]] std::optional<std::uint64_t> parse_settings_revision(const Message& message);
[[nodiscard]] std::optional<std::uint32_t> parse_clip_duration_ms(const Message& message);
[[nodiscard]] std::optional<CommandResult> parse_command_result(const Message& message);

[[nodiscard]] std::string_view to_string(MessageKind kind);
[[nodiscard]] std::string_view to_string(RecorderState state);
[[nodiscard]] std::string_view to_string(CommandCode code);
[[nodiscard]] std::string_view to_string(ProtocolError error);

}  // namespace naddle::service
