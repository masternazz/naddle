#include <algorithm>
#include <array>
#include <limits>
#include <naddle/service/protocol.hpp>
#include <type_traits>

namespace naddle::service {
namespace {

template <typename Integer>
void append_integer(std::vector<std::byte>& output, const Integer value) {
  static_assert(std::is_unsigned_v<Integer>);
  for (std::size_t index = 0; index < sizeof(Integer); ++index) {
    output.push_back(static_cast<std::byte>((value >> (index * 8)) & 0xFF));
  }
}

template <typename Integer>
[[nodiscard]] std::optional<Integer> read_integer(const std::span<const std::byte> input,
                                                  const std::size_t offset) {
  static_assert(std::is_unsigned_v<Integer>);
  if (offset > input.size() || input.size() - offset < sizeof(Integer)) {
    return std::nullopt;
  }

  Integer value = 0;
  for (std::size_t index = 0; index < sizeof(Integer); ++index) {
    value |= static_cast<Integer>(std::to_integer<unsigned int>(input[offset + index]))
             << (index * 8);
  }
  return value;
}

[[nodiscard]] bool known_kind(const MessageKind kind) {
  switch (kind) {
    case MessageKind::hello:
    case MessageKind::hello_ack:
    case MessageKind::status_request:
    case MessageKind::status_response:
    case MessageKind::start_buffering:
    case MessageKind::stop_buffering:
    case MessageKind::apply_settings:
    case MessageKind::save_clip:
    case MessageKind::command_result:
      return true;
    default:
      return false;
  }
}

void assign_error(std::string* error, const std::string_view text) {
  if (error != nullptr) {
    *error = text;
  }
}

[[nodiscard]] std::vector<std::byte> one_u32_payload(const std::uint32_t value) {
  std::vector<std::byte> payload;
  payload.reserve(sizeof(value));
  append_integer(payload, value);
  return payload;
}

[[nodiscard]] std::vector<std::byte> one_u64_payload(const std::uint64_t value) {
  std::vector<std::byte> payload;
  payload.reserve(sizeof(value));
  append_integer(payload, value);
  return payload;
}

[[nodiscard]] Message simple_message(const MessageKind kind, const std::uint64_t request_id) {
  return Message{.kind = kind, .request_id = request_id};
}

}  // namespace

bool validate_message(const Message& message, std::string* error) {
  if (message.version != protocol_version) {
    assign_error(error, "Unsupported protocol version.");
    return false;
  }
  if (!known_kind(message.kind)) {
    assign_error(error, "Unknown message kind.");
    return false;
  }
  if (message.request_id == 0) {
    assign_error(error, "Request ID zero is reserved.");
    return false;
  }
  if (message.payload.size() > maximum_payload_size) {
    assign_error(error, "Payload exceeds the protocol limit.");
    return false;
  }

  const auto exact_size = [&message, error](const std::size_t expected) {
    if (message.payload.size() != expected) {
      assign_error(error, "Payload size does not match its message kind.");
      return false;
    }
    return true;
  };

  switch (message.kind) {
    case MessageKind::hello: {
      if (!exact_size(4)) {
        return false;
      }
      const auto minimum = read_integer<std::uint16_t>(message.payload, 0);
      const auto maximum = read_integer<std::uint16_t>(message.payload, 2);
      if (!minimum || !maximum || *minimum == 0 || *minimum > *maximum) {
        assign_error(error, "Hello version range is invalid.");
        return false;
      }
      return true;
    }
    case MessageKind::hello_ack: {
      if (!exact_size(8)) {
        return false;
      }
      const auto selected = read_integer<std::uint16_t>(message.payload, 0);
      const auto reserved = read_integer<std::uint16_t>(message.payload, 2);
      if (!selected || *selected == 0 || !reserved || *reserved != 0) {
        assign_error(error, "Hello acknowledgement is malformed.");
        return false;
      }
      return true;
    }
    case MessageKind::status_request:
    case MessageKind::start_buffering:
    case MessageKind::stop_buffering:
      return exact_size(0);
    case MessageKind::status_response: {
      if (!exact_size(20)) {
        return false;
      }
      const auto state = read_integer<std::uint8_t>(message.payload, 0);
      const auto reserved_one = read_integer<std::uint8_t>(message.payload, 1);
      const auto reserved_two = read_integer<std::uint16_t>(message.payload, 2);
      if (!state || *state > static_cast<std::uint8_t>(RecorderState::faulted) || !reserved_one ||
          *reserved_one != 0 || !reserved_two || *reserved_two != 0) {
        assign_error(error, "Status response is malformed.");
        return false;
      }
      return true;
    }
    case MessageKind::apply_settings: {
      if (!exact_size(8)) {
        return false;
      }
      const auto revision = read_integer<std::uint64_t>(message.payload, 0);
      if (!revision || *revision == 0) {
        assign_error(error, "Settings revision zero is invalid.");
        return false;
      }
      return true;
    }
    case MessageKind::save_clip: {
      if (!exact_size(4)) {
        return false;
      }
      constexpr std::uint32_t maximum_clip_duration_ms = 3'600'000;
      const auto duration = read_integer<std::uint32_t>(message.payload, 0);
      if (!duration || *duration == 0 || *duration > maximum_clip_duration_ms) {
        assign_error(error, "Clip duration must be between 1 ms and one hour.");
        return false;
      }
      return true;
    }
    case MessageKind::command_result: {
      if (message.payload.size() < 12 || message.payload.size() > 12 + maximum_result_detail_size) {
        assign_error(error, "Command result size is invalid.");
        return false;
      }
      const auto code = read_integer<std::uint16_t>(message.payload, 0);
      const auto reserved = read_integer<std::uint16_t>(message.payload, 2);
      if (!code || *code > static_cast<std::uint16_t>(CommandCode::internal_error) || !reserved ||
          *reserved != 0) {
        assign_error(error, "Command result is malformed.");
        return false;
      }
      return true;
    }
    default:
      assign_error(error, "Unknown message kind.");
      return false;
  }
}

std::optional<std::vector<std::byte>> encode_message(const Message& message, std::string* error) {
  if (!validate_message(message, error)) {
    return std::nullopt;
  }

  std::vector<std::byte> frame;
  frame.reserve(protocol_header_size + message.payload.size());
  append_integer(frame, protocol_magic);
  append_integer(frame, static_cast<std::uint16_t>(protocol_header_size));
  append_integer(frame, message.version);
  append_integer(frame, static_cast<std::uint16_t>(message.kind));
  append_integer(frame, std::uint16_t{0});
  append_integer(frame, static_cast<std::uint32_t>(message.payload.size()));
  append_integer(frame, message.request_id);
  frame.insert(frame.end(), message.payload.begin(), message.payload.end());
  return frame;
}

DecodeResult decode_message(const std::span<const std::byte> frame) {
  const auto fail = [](const ProtocolError error, std::string detail) {
    return DecodeResult{.error = error, .detail = std::move(detail)};
  };
  if (frame.size() < protocol_header_size) {
    return fail(ProtocolError::incomplete_header, "Frame is shorter than the fixed header.");
  }

  const auto magic = read_integer<std::uint32_t>(frame, 0);
  const auto header_size = read_integer<std::uint16_t>(frame, 4);
  const auto version = read_integer<std::uint16_t>(frame, 6);
  const auto raw_kind = read_integer<std::uint16_t>(frame, 8);
  const auto flags = read_integer<std::uint16_t>(frame, 10);
  const auto payload_size = read_integer<std::uint32_t>(frame, 12);
  const auto request_id = read_integer<std::uint64_t>(frame, 16);
  if (!magic || *magic != protocol_magic) {
    return fail(ProtocolError::bad_magic, "Frame magic does not identify Naddle IPC.");
  }
  if (!header_size || *header_size != protocol_header_size) {
    return fail(ProtocolError::unsupported_header, "Header size is not supported.");
  }
  if (!version || *version != protocol_version) {
    return fail(ProtocolError::unsupported_version, "Protocol version is not supported.");
  }
  if (!raw_kind || !known_kind(static_cast<MessageKind>(*raw_kind))) {
    return fail(ProtocolError::unknown_message_kind, "Message kind is unknown.");
  }
  if (!flags || *flags != 0) {
    return fail(ProtocolError::reserved_flags, "Reserved header flags must be zero.");
  }
  if (!request_id || *request_id == 0) {
    return fail(ProtocolError::zero_request_id, "Request ID zero is reserved.");
  }
  if (!payload_size || *payload_size > maximum_payload_size) {
    return fail(ProtocolError::payload_too_large, "Payload exceeds the protocol limit.");
  }
  if (frame.size() != protocol_header_size + *payload_size) {
    return fail(ProtocolError::frame_size_mismatch,
                "Frame length does not match the declared payload size.");
  }

  Message message{
      .version = *version,
      .kind = static_cast<MessageKind>(*raw_kind),
      .request_id = *request_id,
      .payload = std::vector<std::byte>(frame.begin() + protocol_header_size, frame.end()),
  };
  std::string validation_error;
  if (!validate_message(message, &validation_error)) {
    return fail(ProtocolError::invalid_payload, std::move(validation_error));
  }
  return DecodeResult{.message = std::move(message)};
}

Message make_hello(const std::uint64_t request_id, const std::uint16_t minimum_version,
                   const std::uint16_t maximum_version) {
  Message message = simple_message(MessageKind::hello, request_id);
  append_integer(message.payload, minimum_version);
  append_integer(message.payload, maximum_version);
  return message;
}

Message make_hello_ack(const std::uint64_t request_id, const std::uint16_t selected_version,
                       const std::uint32_t capabilities) {
  Message message = simple_message(MessageKind::hello_ack, request_id);
  append_integer(message.payload, selected_version);
  append_integer(message.payload, std::uint16_t{0});
  append_integer(message.payload, capabilities);
  return message;
}

Message make_status_request(const std::uint64_t request_id) {
  return simple_message(MessageKind::status_request, request_id);
}

Message make_status_response(const std::uint64_t request_id, const RecorderStatus& status) {
  Message message = simple_message(MessageKind::status_response, request_id);
  append_integer(message.payload, static_cast<std::uint8_t>(status.state));
  append_integer(message.payload, std::uint8_t{0});
  append_integer(message.payload, std::uint16_t{0});
  append_integer(message.payload, status.settings_revision);
  append_integer(message.payload, status.saved_clip_count);
  return message;
}

Message make_start_buffering(const std::uint64_t request_id) {
  return simple_message(MessageKind::start_buffering, request_id);
}

Message make_stop_buffering(const std::uint64_t request_id) {
  return simple_message(MessageKind::stop_buffering, request_id);
}

Message make_apply_settings(const std::uint64_t request_id, const std::uint64_t revision) {
  Message message = simple_message(MessageKind::apply_settings, request_id);
  message.payload = one_u64_payload(revision);
  return message;
}

Message make_save_clip(const std::uint64_t request_id, const std::uint32_t duration_ms) {
  Message message = simple_message(MessageKind::save_clip, request_id);
  message.payload = one_u32_payload(duration_ms);
  return message;
}

Message make_command_result(const std::uint64_t request_id, const CommandResult& result) {
  Message message = simple_message(MessageKind::command_result, request_id);
  append_integer(message.payload, static_cast<std::uint16_t>(result.code));
  append_integer(message.payload, std::uint16_t{0});
  append_integer(message.payload, result.applied_settings_revision);
  const std::size_t detail_size = std::min(result.detail.size(), maximum_result_detail_size);
  for (std::size_t index = 0; index < detail_size; ++index) {
    message.payload.push_back(static_cast<std::byte>(result.detail[index]));
  }
  return message;
}

std::optional<Hello> parse_hello(const Message& message) {
  if (message.kind != MessageKind::hello || !validate_message(message)) {
    return std::nullopt;
  }
  return Hello{
      .minimum_version = *read_integer<std::uint16_t>(message.payload, 0),
      .maximum_version = *read_integer<std::uint16_t>(message.payload, 2),
  };
}

std::optional<HelloAck> parse_hello_ack(const Message& message) {
  if (message.kind != MessageKind::hello_ack || !validate_message(message)) {
    return std::nullopt;
  }
  return HelloAck{
      .selected_version = *read_integer<std::uint16_t>(message.payload, 0),
      .capabilities = *read_integer<std::uint32_t>(message.payload, 4),
  };
}

std::optional<RecorderStatus> parse_status_response(const Message& message) {
  if (message.kind != MessageKind::status_response || !validate_message(message)) {
    return std::nullopt;
  }
  return RecorderStatus{
      .state = static_cast<RecorderState>(*read_integer<std::uint8_t>(message.payload, 0)),
      .settings_revision = *read_integer<std::uint64_t>(message.payload, 4),
      .saved_clip_count = *read_integer<std::uint64_t>(message.payload, 12),
  };
}

std::optional<std::uint64_t> parse_settings_revision(const Message& message) {
  if (message.kind != MessageKind::apply_settings || !validate_message(message)) {
    return std::nullopt;
  }
  return read_integer<std::uint64_t>(message.payload, 0);
}

std::optional<std::uint32_t> parse_clip_duration_ms(const Message& message) {
  if (message.kind != MessageKind::save_clip || !validate_message(message)) {
    return std::nullopt;
  }
  return read_integer<std::uint32_t>(message.payload, 0);
}

std::optional<CommandResult> parse_command_result(const Message& message) {
  if (message.kind != MessageKind::command_result || !validate_message(message)) {
    return std::nullopt;
  }
  std::string detail;
  detail.reserve(message.payload.size() - 12);
  for (std::size_t index = 12; index < message.payload.size(); ++index) {
    detail.push_back(static_cast<char>(std::to_integer<unsigned char>(message.payload[index])));
  }
  return CommandResult{
      .code = static_cast<CommandCode>(*read_integer<std::uint16_t>(message.payload, 0)),
      .applied_settings_revision = *read_integer<std::uint64_t>(message.payload, 4),
      .detail = std::move(detail),
  };
}

std::string_view to_string(const MessageKind kind) {
  switch (kind) {
    case MessageKind::hello:
      return "hello";
    case MessageKind::hello_ack:
      return "hello acknowledgement";
    case MessageKind::status_request:
      return "status request";
    case MessageKind::status_response:
      return "status response";
    case MessageKind::start_buffering:
      return "start buffering";
    case MessageKind::stop_buffering:
      return "stop buffering";
    case MessageKind::apply_settings:
      return "apply settings";
    case MessageKind::save_clip:
      return "save clip";
    case MessageKind::command_result:
      return "command result";
    default:
      return "unknown";
  }
}

std::string_view to_string(const RecorderState state) {
  switch (state) {
    case RecorderState::stopped:
      return "stopped";
    case RecorderState::starting:
      return "starting";
    case RecorderState::buffering:
      return "buffering";
    case RecorderState::saving:
      return "saving";
    case RecorderState::faulted:
      return "faulted";
    default:
      return "unknown";
  }
}

std::string_view to_string(const CommandCode code) {
  switch (code) {
    case CommandCode::success:
      return "success";
    case CommandCode::invalid_state:
      return "invalid state";
    case CommandCode::unsupported_version:
      return "unsupported version";
    case CommandCode::invalid_settings_revision:
      return "invalid settings revision";
    case CommandCode::invalid_duration:
      return "invalid duration";
    case CommandCode::duplicate_request_id:
      return "duplicate request ID";
    case CommandCode::malformed_request:
      return "malformed request";
    case CommandCode::internal_error:
      return "internal error";
    default:
      return "unknown";
  }
}

std::string_view to_string(const ProtocolError error) {
  switch (error) {
    case ProtocolError::none:
      return "none";
    case ProtocolError::incomplete_header:
      return "incomplete header";
    case ProtocolError::bad_magic:
      return "bad magic";
    case ProtocolError::unsupported_header:
      return "unsupported header";
    case ProtocolError::unsupported_version:
      return "unsupported version";
    case ProtocolError::unknown_message_kind:
      return "unknown message kind";
    case ProtocolError::reserved_flags:
      return "reserved flags";
    case ProtocolError::zero_request_id:
      return "zero request ID";
    case ProtocolError::payload_too_large:
      return "payload too large";
    case ProtocolError::frame_size_mismatch:
      return "frame size mismatch";
    case ProtocolError::invalid_payload:
      return "invalid payload";
    default:
      return "unknown";
  }
}

}  // namespace naddle::service
