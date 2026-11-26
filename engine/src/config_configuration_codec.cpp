#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <map>
#include <naddle/config/configuration_codec.hpp>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace naddle::config {
namespace {

constexpr std::size_t kMaximumConfigurationBytes = 4U * 1024U * 1024U;
constexpr std::size_t kMaximumProfiles = 128;
constexpr std::size_t kMaximumHotkeys = 16;
constexpr std::string_view kHeaderPrefix = "NADDLE-CONFIG\t";

struct EncodedField {
  std::string value;
  std::size_t line{};
};

using FieldMap = std::map<std::string, EncodedField, std::less<>>;

[[nodiscard]] bool valid_utf8(const std::string_view text) noexcept {
  std::size_t index = 0;
  while (index < text.size()) {
    const auto first = static_cast<unsigned char>(text[index]);
    if (first <= 0x7F) {
      ++index;
      continue;
    }

    std::size_t length = 0;
    std::uint32_t code_point = 0;
    std::uint32_t minimum = 0;
    if ((first & 0xE0U) == 0xC0U) {
      length = 2;
      code_point = first & 0x1FU;
      minimum = 0x80;
    } else if ((first & 0xF0U) == 0xE0U) {
      length = 3;
      code_point = first & 0x0FU;
      minimum = 0x800;
    } else if ((first & 0xF8U) == 0xF0U) {
      length = 4;
      code_point = first & 0x07U;
      minimum = 0x10000;
    } else {
      return false;
    }
    if (index + length > text.size()) {
      return false;
    }
    for (std::size_t offset = 1; offset < length; ++offset) {
      const auto continuation = static_cast<unsigned char>(text[index + offset]);
      if ((continuation & 0xC0U) != 0x80U) {
        return false;
      }
      code_point = (code_point << 6U) | (continuation & 0x3FU);
    }
    if (code_point < minimum || code_point > 0x10FFFF ||
        (code_point >= 0xD800 && code_point <= 0xDFFF)) {
      return false;
    }
    index += length;
  }
  return true;
}

[[nodiscard]] std::string path_to_utf8(const std::filesystem::path& path) {
  const std::u8string utf8 = path.u8string();
  std::string result;
  result.reserve(utf8.size());
  for (const char8_t character : utf8) {
    result.push_back(static_cast<char>(character));
  }
  return result;
}

[[nodiscard]] std::filesystem::path utf8_to_path(const std::string_view text) {
  std::u8string utf8;
  utf8.reserve(text.size());
  for (const char character : text) {
    utf8.push_back(static_cast<char8_t>(static_cast<unsigned char>(character)));
  }
  return std::filesystem::path(utf8);
}

[[nodiscard]] std::string quote(const std::string_view value) {
  constexpr std::string_view hex = "0123456789ABCDEF";
  std::string output;
  output.reserve(value.size() + 2);
  output.push_back('"');
  for (const char character : value) {
    switch (character) {
      case '\\':
        output += "\\\\";
        break;
      case '"':
        output += "\\\"";
        break;
      case '\n':
        output += "\\n";
        break;
      case '\r':
        output += "\\r";
        break;
      case '\t':
        output += "\\t";
        break;
      default:
        if (static_cast<unsigned char>(character) < 0x20U) {
          const auto byte = static_cast<unsigned char>(character);
          output += "\\x";
          output.push_back(hex[byte >> 4U]);
          output.push_back(hex[byte & 0x0FU]);
        } else {
          output.push_back(character);
        }
        break;
    }
  }
  output.push_back('"');
  return output;
}

[[nodiscard]] std::optional<std::string> unquote(const std::string_view value) {
  const auto hex_value = [](const char character) -> std::optional<unsigned char> {
    if (character >= '0' && character <= '9') {
      return static_cast<unsigned char>(character - '0');
    }
    if (character >= 'A' && character <= 'F') {
      return static_cast<unsigned char>(character - 'A' + 10);
    }
    return std::nullopt;
  };
  if (value.size() < 2 || value.front() != '"' || value.back() != '"') {
    return std::nullopt;
  }
  std::string output;
  output.reserve(value.size() - 2);
  for (std::size_t index = 1; index + 1 < value.size(); ++index) {
    const unsigned char character = static_cast<unsigned char>(value[index]);
    if (character < 0x20U || character == '"') {
      return std::nullopt;
    }
    if (character != '\\') {
      output.push_back(static_cast<char>(character));
      continue;
    }
    ++index;
    if (index + 1 >= value.size()) {
      return std::nullopt;
    }
    switch (value[index]) {
      case '\\':
        output.push_back('\\');
        break;
      case '"':
        output.push_back('"');
        break;
      case 'n':
        output.push_back('\n');
        break;
      case 'r':
        output.push_back('\r');
        break;
      case 't':
        output.push_back('\t');
        break;
      case 'x': {
        if (index + 2 >= value.size() - 1) {
          return std::nullopt;
        }
        const auto high = hex_value(value[index + 1]);
        const auto low = hex_value(value[index + 2]);
        if (!high.has_value() || !low.has_value()) {
          return std::nullopt;
        }
        output.push_back(static_cast<char>((*high << 4U) | *low));
        index += 2;
        break;
      }
      default:
        return std::nullopt;
    }
  }
  return output;
}

template <typename Integer>
[[nodiscard]] bool parse_unsigned(const std::string_view text, Integer& output) {
  static_assert(std::is_unsigned_v<Integer>);
  if (text.empty() || (text.size() > 1 && text.front() == '0')) {
    return false;
  }
  Integer parsed{};
  const auto result = std::from_chars(text.data(), text.data() + text.size(), parsed);
  if (result.ec != std::errc{} || result.ptr != text.data() + text.size()) {
    return false;
  }
  output = parsed;
  return true;
}

[[nodiscard]] bool valid_field_name(const std::string_view name) noexcept {
  if (name.empty()) {
    return false;
  }
  return std::ranges::all_of(name, [](const char character) {
    const unsigned char value = static_cast<unsigned char>(character);
    return std::islower(value) != 0 || std::isdigit(value) != 0 || character == '_' ||
           character == '.';
  });
}

[[nodiscard]] std::optional<FieldMap> parse_fields(const std::string_view text,
                                                   std::uint32_t& format_version,
                                                   ConfigurationCodecError& error) {
  if (text.size() > kMaximumConfigurationBytes) {
    error = {ConfigurationCodecErrorCode::input_too_large,
             0,
             {},
             "Configuration exceeds the 4 MiB safety limit."};
    return std::nullopt;
  }
  if (!valid_utf8(text)) {
    error = {ConfigurationCodecErrorCode::invalid_utf8, 0, {}, "Configuration is not valid UTF-8."};
    return std::nullopt;
  }

  FieldMap fields;
  std::size_t position = 0;
  std::size_t line_number = 1;
  bool header_seen = false;
  while (position < text.size()) {
    const std::size_t newline = text.find('\n', position);
    const std::size_t end = newline == std::string_view::npos ? text.size() : newline;
    std::string_view line = text.substr(position, end - position);
    if (!line.empty() && line.back() == '\r') {
      line.remove_suffix(1);
    }

    if (!header_seen) {
      header_seen = true;
      if (!line.starts_with(kHeaderPrefix)) {
        error = {ConfigurationCodecErrorCode::invalid_header,
                 line_number,
                 {},
                 "Configuration header is missing or malformed."};
        return std::nullopt;
      }
      if (!parse_unsigned(line.substr(kHeaderPrefix.size()), format_version)) {
        error = {ConfigurationCodecErrorCode::invalid_header,
                 line_number,
                 {},
                 "Configuration format version is malformed."};
        return std::nullopt;
      }
      if (format_version == 0 || format_version > current_configuration_format) {
        error = {ConfigurationCodecErrorCode::unsupported_version, line_number, "format_version",
                 "Configuration format version is not supported."};
        return std::nullopt;
      }
    } else if (line.empty()) {
      error = {ConfigurationCodecErrorCode::malformed_line,
               line_number,
               {},
               "Blank configuration lines are not allowed."};
      return std::nullopt;
    } else {
      const std::size_t equals = line.find('=');
      if (equals == std::string_view::npos || !valid_field_name(line.substr(0, equals))) {
        error = {ConfigurationCodecErrorCode::malformed_line,
                 line_number,
                 {},
                 "Configuration line must contain a valid field name and '='."};
        return std::nullopt;
      }
      const std::string key(line.substr(0, equals));
      const auto [iterator, inserted] = fields.emplace(
          key, EncodedField{.value = std::string(line.substr(equals + 1)), .line = line_number});
      if (!inserted) {
        error = {ConfigurationCodecErrorCode::duplicate_field, line_number, iterator->first,
                 "Configuration field appears more than once."};
        return std::nullopt;
      }
    }

    if (newline == std::string_view::npos) {
      position = text.size();
    } else {
      position = newline + 1;
      ++line_number;
    }
  }

  if (!header_seen) {
    error = {ConfigurationCodecErrorCode::invalid_header, 0, {}, "Configuration is empty."};
    return std::nullopt;
  }
  return fields;
}

class FieldReader final {
 public:
  FieldReader(FieldMap fields, ConfigurationCodecError& error)
      : fields_(std::move(fields)), error_(error) {}

  [[nodiscard]] bool read_string(const std::string& key, std::string& output) {
    const EncodedField* field = take(key);
    if (field == nullptr) {
      return false;
    }
    const auto parsed = unquote(field->value);
    if (!parsed.has_value()) {
      invalid(key, field->line, "Expected a quoted string with valid escapes.");
      return false;
    }
    output = *parsed;
    return true;
  }

  template <typename Integer>
  [[nodiscard]] bool read_unsigned(const std::string& key, Integer& output) {
    const EncodedField* field = take(key);
    if (field == nullptr) {
      return false;
    }
    if (!parse_unsigned(field->value, output)) {
      invalid(key, field->line, "Expected a canonical non-negative integer.");
      return false;
    }
    return true;
  }

  [[nodiscard]] bool read_bool(const std::string& key, bool& output) {
    const EncodedField* field = take(key);
    if (field == nullptr) {
      return false;
    }
    if (field->value == "true") {
      output = true;
      return true;
    }
    if (field->value == "false") {
      output = false;
      return true;
    }
    invalid(key, field->line, "Expected 'true' or 'false'.");
    return false;
  }

  [[nodiscard]] bool read_raw(const std::string& key, std::string& output) {
    const EncodedField* field = take(key);
    if (field == nullptr) {
      return false;
    }
    output = field->value;
    return true;
  }

  [[nodiscard]] bool contains(const std::string& key) const {
    return fields_.contains(key);
  }

  [[nodiscard]] bool finish() {
    if (failed()) {
      return false;
    }
    if (!fields_.empty()) {
      const auto& [key, field] = *fields_.begin();
      error_ = {ConfigurationCodecErrorCode::unknown_field, field.line, key,
                "Configuration contains an unknown field."};
      return false;
    }
    return true;
  }

  [[nodiscard]] bool failed() const noexcept {
    return failed_;
  }

  void invalid(const std::string& key, const std::size_t line, std::string message) {
    if (!failed_) {
      error_ = {ConfigurationCodecErrorCode::invalid_value, line, key, std::move(message)};
      failed_ = true;
    }
  }

 private:
  [[nodiscard]] const EncodedField* take(const std::string& key) {
    if (failed_) {
      return nullptr;
    }
    const auto iterator = fields_.find(key);
    if (iterator == fields_.end()) {
      error_ = {ConfigurationCodecErrorCode::missing_field, 0, key,
                "Configuration is missing a required field."};
      failed_ = true;
      return nullptr;
    }
    consumed_ = std::move(iterator->second);
    fields_.erase(iterator);
    return &consumed_;
  }

  FieldMap fields_;
  ConfigurationCodecError& error_;
  EncodedField consumed_;
  bool failed_{};
};

void write_field(std::ostringstream& output, const std::string& key, const std::string_view value) {
  output << key << '=' << value << '\n';
}

void write_bool(std::ostringstream& output, const std::string& key, const bool value) {
  write_field(output, key, value ? "true" : "false");
}

void encode_settings(std::ostringstream& output, const std::string& prefix,
                     const AppSettings& settings) {
  write_field(output, prefix + "schema_version", std::to_string(settings.schema_version));
  write_field(output, prefix + "resource_profile", to_string(settings.resource_profile));
  write_field(output, prefix + "focus_privacy_mode", to_string(settings.focus_privacy_mode));
  write_field(output, prefix + "library_budget_bytes", std::to_string(settings.library_budget_bytes));
  write_field(output, prefix + "excluded_executables.count",
              std::to_string(settings.excluded_executables.size()));
  for (std::size_t index = 0; index < settings.excluded_executables.size(); ++index) {
    write_field(output, prefix + "excluded_executables." + std::to_string(index),
                quote(settings.excluded_executables[index]));
  }
  write_field(output, prefix + "capture_mode", to_string(settings.capture_mode));
  write_field(output, prefix + "capture_target_id", quote(settings.capture_target_id));

  write_field(output, prefix + "video.width", std::to_string(settings.video.width));
  write_field(output, prefix + "video.height", std::to_string(settings.video.height));
  write_field(output, prefix + "video.frames_per_second",
              std::to_string(settings.video.frames_per_second));
  write_field(output, prefix + "video.bitrate_bits_per_second",
              std::to_string(settings.video.bitrate_bits_per_second));
  write_field(output, prefix + "video.encoder", to_string(settings.video.encoder));
  write_field(output, prefix + "video.codec", to_string(settings.video.codec));
  write_bool(output, prefix + "video.capture_cursor", settings.video.capture_cursor);
  write_bool(output, prefix + "video.hdr", settings.video.hdr);

  write_bool(output, prefix + "audio.compatibility_mix", settings.audio.compatibility_mix);
  write_bool(output, prefix + "audio.game_track", settings.audio.game_track);
  write_bool(output, prefix + "audio.microphone_track", settings.audio.microphone_track);
  write_bool(output, prefix + "audio.voice_chat_track", settings.audio.voice_chat_track);
  write_bool(output, prefix + "audio.music_track", settings.audio.music_track);
  write_bool(output, prefix + "audio.remaining_system_track",
             settings.audio.remaining_system_track);
  write_field(output, prefix + "audio.microphone_device_id",
              quote(settings.audio.microphone_device_id));
  write_field(output, prefix + "audio.voice_chat_process",
              quote(settings.audio.voice_chat_process));
  write_field(output, prefix + "audio.music_process", quote(settings.audio.music_process));

  std::ostringstream durations;
  for (std::size_t index = 0; index < settings.replay.clip_durations_seconds.size(); ++index) {
    if (index != 0) {
      durations << ',';
    }
    durations << settings.replay.clip_durations_seconds[index];
  }
  write_field(output, prefix + "replay.clip_durations_seconds", durations.str());
  write_field(output, prefix + "replay.segment_duration_seconds",
              std::to_string(settings.replay.segment_duration_seconds));
  write_field(output, prefix + "replay.maximum_buffer_bytes",
              std::to_string(settings.replay.maximum_buffer_bytes));
  write_field(output, prefix + "replay.minimum_free_space_bytes",
              std::to_string(settings.replay.minimum_free_space_bytes));
  write_field(output, prefix + "replay.storage_directory",
              quote(path_to_utf8(settings.replay.storage_directory)));
}

void encode_hotkeys(std::ostringstream& output,
                    const std::vector<input::ReplayHotkeyBinding>& bindings) {
  write_field(output, "hotkeys.count", std::to_string(bindings.size()));
  for (std::size_t index = 0; index < bindings.size(); ++index) {
    const auto& binding = bindings[index];
    const std::string prefix = "hotkey." + std::to_string(index) + '.';
    write_field(output, prefix + "action_id", std::to_string(binding.action_id));
    write_field(output, prefix + "action",
                binding.action == input::HotkeyAction::add_marker ? "marker" : "save");
    write_field(
        output, prefix + "key",
        std::to_string(static_cast<std::underlying_type_t<input::HotkeyKey>>(binding.chord.key)));
    write_field(output, prefix + "modifiers",
                std::to_string(static_cast<std::underlying_type_t<input::HotkeyModifier>>(
                    binding.chord.modifiers)));
    write_field(output, prefix + "duration_seconds",
                std::to_string(binding.replay_duration.count()));
  }
}

[[nodiscard]] bool parse_capture_mode(FieldReader& reader, const std::string& key,
                                      CaptureMode& mode) {
  std::string value;
  if (!reader.read_raw(key, value)) {
    return false;
  }
  if (value == "automatic_game") {
    mode = CaptureMode::automatic_game;
  } else if (value == "window") {
    mode = CaptureMode::window;
  } else if (value == "display") {
    mode = CaptureMode::display;
  } else {
    reader.invalid(key, 0, "Capture mode is unsupported.");
    return false;
  }
  return true;
}

[[nodiscard]] bool parse_encoder(FieldReader& reader, const std::string& key,
                                 EncoderPreference& encoder) {
  std::string value;
  if (!reader.read_raw(key, value)) {
    return false;
  }
  if (value == "automatic") {
    encoder = EncoderPreference::automatic;
  } else if (value == "nvidia") {
    encoder = EncoderPreference::nvidia;
  } else if (value == "amd") {
    encoder = EncoderPreference::amd;
  } else if (value == "intel") {
    encoder = EncoderPreference::intel;
  } else if (value == "cpu") {
    encoder = EncoderPreference::cpu;
  } else {
    reader.invalid(key, 0, "Encoder preference is unsupported.");
    return false;
  }
  return true;
}

[[nodiscard]] bool parse_codec(FieldReader& reader, const std::string& key,
                               CodecPreference& codec) {
  std::string value;
  if (!reader.read_raw(key, value)) {
    return false;
  }
  if (value == "h264") {
    codec = CodecPreference::h264;
  } else if (value == "hevc") {
    codec = CodecPreference::hevc;
  } else if (value == "av1") {
    codec = CodecPreference::av1;
  } else {
    reader.invalid(key, 0, "Codec preference is unsupported.");
    return false;
  }
  return true;
}

[[nodiscard]] bool parse_durations(FieldReader& reader, const std::string& key,
                                   std::vector<std::uint32_t>& durations) {
  std::string value;
  if (!reader.read_raw(key, value)) {
    return false;
  }
  if (value.empty()) {
    reader.invalid(key, 0, "Replay duration list cannot be empty.");
    return false;
  }
  durations.clear();
  std::size_t position = 0;
  while (position <= value.size()) {
    const std::size_t comma = value.find(',', position);
    const std::size_t end = comma == std::string::npos ? value.size() : comma;
    std::uint32_t duration = 0;
    if (!parse_unsigned(std::string_view(value).substr(position, end - position), duration)) {
      reader.invalid(key, 0, "Replay durations must be comma-separated integers.");
      return false;
    }
    durations.push_back(duration);
    if (comma == std::string::npos) {
      break;
    }
    position = comma + 1;
  }
  return true;
}

[[nodiscard]] bool decode_policy(FieldReader& reader, const std::string& prefix,
                                 AppSettings& settings) {
  std::string profile;
  std::string mode;
  if (!reader.read_raw(prefix + "resource_profile", profile) ||
      !reader.read_raw(prefix + "focus_privacy_mode", mode) ||
      !reader.read_unsigned(prefix + "library_budget_bytes", settings.library_budget_bytes)) {
    return false;
  }
  if (profile == "lite") {
    settings.resource_profile = ResourceProfile::lite;
  } else if (profile == "full") {
    settings.resource_profile = ResourceProfile::full;
  } else {
    reader.invalid(prefix + "resource_profile", 0, "Resource profile is unsupported.");
    return false;
  }
  if (mode == "black_video_keep_microphone") {
    settings.focus_privacy_mode = FocusPrivacyMode::black_video_keep_microphone;
  } else if (mode == "pause_capture") {
    settings.focus_privacy_mode = FocusPrivacyMode::pause_capture;
  } else if (mode == "continue_capture") {
    settings.focus_privacy_mode = FocusPrivacyMode::continue_capture;
  } else {
    reader.invalid(prefix + "focus_privacy_mode", 0, "Focus privacy mode is unsupported.");
    return false;
  }

  std::size_t count = 0;
  if (!reader.read_unsigned(prefix + "excluded_executables.count", count)) {
    return false;
  }
  settings.excluded_executables.clear();
  // Do not preallocate from the untrusted count; each entry must exist in the size-limited input.
  for (std::size_t index = 0; index < count; ++index) {
    std::string name;
    if (!reader.read_string(prefix + "excluded_executables." + std::to_string(index), name)) {
      return false;
    }
    settings.excluded_executables.push_back(std::move(name));
  }
  return true;
}

[[nodiscard]] bool decode_settings(FieldReader& reader, const std::string& prefix,
                                   AppSettings& settings, const std::uint32_t format_version) {
  if (!reader.read_unsigned(prefix + "schema_version", settings.schema_version)) {
    return false;
  }
  const std::uint32_t expected_schema = format_version < 3 ? 1 : current_settings_schema;
  if (settings.schema_version != expected_schema) {
    reader.invalid(prefix + "schema_version", 0,
                   "Settings schema version is unsupported for this configuration format.");
    return false;
  }
  if (format_version >= 3 && !decode_policy(reader, prefix, settings)) {
    return false;
  }
  // Earlier formats have no policy fields and retain the safe AppSettings defaults.
  settings.schema_version = current_settings_schema;
  std::string path;
  return parse_capture_mode(reader, prefix + "capture_mode", settings.capture_mode) &&
         reader.read_string(prefix + "capture_target_id", settings.capture_target_id) &&
         reader.read_unsigned(prefix + "video.width", settings.video.width) &&
         reader.read_unsigned(prefix + "video.height", settings.video.height) &&
         reader.read_unsigned(prefix + "video.frames_per_second",
                              settings.video.frames_per_second) &&
         reader.read_unsigned(prefix + "video.bitrate_bits_per_second",
                              settings.video.bitrate_bits_per_second) &&
         parse_encoder(reader, prefix + "video.encoder", settings.video.encoder) &&
         parse_codec(reader, prefix + "video.codec", settings.video.codec) &&
         reader.read_bool(prefix + "video.capture_cursor", settings.video.capture_cursor) &&
         reader.read_bool(prefix + "video.hdr", settings.video.hdr) &&
         reader.read_bool(prefix + "audio.compatibility_mix", settings.audio.compatibility_mix) &&
         reader.read_bool(prefix + "audio.game_track", settings.audio.game_track) &&
         reader.read_bool(prefix + "audio.microphone_track", settings.audio.microphone_track) &&
         reader.read_bool(prefix + "audio.voice_chat_track", settings.audio.voice_chat_track) &&
         reader.read_bool(prefix + "audio.music_track", settings.audio.music_track) &&
         reader.read_bool(prefix + "audio.remaining_system_track",
                          settings.audio.remaining_system_track) &&
         reader.read_string(prefix + "audio.microphone_device_id",
                            settings.audio.microphone_device_id) &&
         reader.read_string(prefix + "audio.voice_chat_process",
                            settings.audio.voice_chat_process) &&
         reader.read_string(prefix + "audio.music_process", settings.audio.music_process) &&
         parse_durations(reader, prefix + "replay.clip_durations_seconds",
                         settings.replay.clip_durations_seconds) &&
         reader.read_unsigned(prefix + "replay.segment_duration_seconds",
                              settings.replay.segment_duration_seconds) &&
         reader.read_unsigned(prefix + "replay.maximum_buffer_bytes",
                              settings.replay.maximum_buffer_bytes) &&
         reader.read_unsigned(prefix + "replay.minimum_free_space_bytes",
                              settings.replay.minimum_free_space_bytes) &&
         reader.read_string(prefix + "replay.storage_directory", path) &&
         ((settings.replay.storage_directory = utf8_to_path(path)), true);
}

[[nodiscard]] bool decode_hotkeys(FieldReader& reader,
                                  std::vector<input::ReplayHotkeyBinding>& bindings,
                                  const std::uint32_t format_version) {
  std::size_t count = 0;
  if (!reader.read_unsigned("hotkeys.count", count)) {
    return false;
  }
  if (count > kMaximumHotkeys) {
    reader.invalid("hotkeys.count", 0, "At most 16 replay hotkeys are supported.");
    return false;
  }

  bindings.clear();
  bindings.reserve(count);
  for (std::size_t index = 0; index < count; ++index) {
    const std::string prefix = "hotkey." + std::to_string(index) + '.';
    std::uint32_t action_id = 0;
    std::uint16_t key = 0;
    std::uint8_t modifiers = 0;
    std::uint32_t duration_seconds = 0;
    auto action = input::HotkeyAction::save_replay;
    // Existing documents omit the action field and retain save semantics.
    if (format_version == current_configuration_format && reader.contains(prefix + "action")) {
      std::string value;
      if (!reader.read_raw(prefix + "action", value)) {
        return false;
      }
      if (value == "marker") {
        action = input::HotkeyAction::add_marker;
      } else if (value != "save") {
        reader.invalid(prefix + "action", 0, "Expected 'save' or 'marker'.");
        return false;
      }
    }
    if (!reader.read_unsigned(prefix + "action_id", action_id) ||
        !reader.read_unsigned(prefix + "key", key) ||
        !reader.read_unsigned(prefix + "modifiers", modifiers) ||
        !reader.read_unsigned(prefix + "duration_seconds", duration_seconds)) {
      return false;
    }
    bindings.push_back(input::ReplayHotkeyBinding{
        .action_id = action_id,
        .chord = {.key = static_cast<input::HotkeyKey>(key),
                  .modifiers = static_cast<input::HotkeyModifier>(modifiers)},
        .action = action,
        .replay_duration = std::chrono::seconds(duration_seconds),
    });
  }
  return true;
}

[[nodiscard]] bool decode_profile(FieldReader& reader, const std::size_t index,
                                  GameProfile& profile, const std::uint32_t format_version) {
  const std::string prefix = "profile." + std::to_string(index) + '.';
  std::string match_kind;
  std::string executable;
  if (!reader.read_string(prefix + "name", profile.name) ||
      !reader.read_raw(prefix + "match_kind", match_kind) ||
      !reader.read_string(prefix + "executable", executable)) {
    return false;
  }
  if (match_kind == "exact_path") {
    profile.match_kind = ProfileMatchKind::exact_path;
  } else if (match_kind == "filename") {
    profile.match_kind = ProfileMatchKind::filename;
  } else {
    reader.invalid(prefix + "match_kind", 0, "Profile match kind is unsupported.");
    return false;
  }
  profile.executable = utf8_to_path(executable);
  return decode_settings(reader, prefix + "settings.", profile.settings, format_version);
}

void validate_utf8_text(std::vector<ValidationIssue>& issues, const std::string_view field,
                        const std::string_view value) {
  if (!valid_utf8(value)) {
    issues.push_back({IssueSeverity::error, std::string(field),
                      "Configuration text fields must contain valid UTF-8."});
  }
}

void validate_setting_text(std::vector<ValidationIssue>& issues, const AppSettings& settings,
                           const std::string& prefix) {
  validate_utf8_text(issues, prefix + "capture_target_id", settings.capture_target_id);
  validate_utf8_text(issues, prefix + "audio.microphone_device_id",
                     settings.audio.microphone_device_id);
  validate_utf8_text(issues, prefix + "audio.voice_chat_process",
                     settings.audio.voice_chat_process);
  validate_utf8_text(issues, prefix + "audio.music_process", settings.audio.music_process);
}

}  // namespace

std::vector<ValidationIssue> validate_configuration(const ConfigurationDocument& document) {
  std::vector<ValidationIssue> issues;
  if (document.format_version != current_configuration_format) {
    issues.push_back({IssueSeverity::error, "format_version",
                      "Configuration must be migrated before it can be applied."});
  }
  auto setting_issues = validate_settings(document.settings);
  issues.insert(issues.end(), std::make_move_iterator(setting_issues.begin()),
                std::make_move_iterator(setting_issues.end()));
  validate_setting_text(issues, document.settings, "settings.");
  const auto hotkey_issues = input::validate_replay_hotkeys(document.replay_hotkeys);
  for (const auto& hotkey_issue : hotkey_issues) {
    issues.push_back({IssueSeverity::error,
                      "hotkeys[" + std::to_string(hotkey_issue.binding_index) + "]",
                      hotkey_issue.message});
  }
  auto profile_issues = validate_profiles(document.profiles);
  issues.insert(issues.end(), std::make_move_iterator(profile_issues.begin()),
                std::make_move_iterator(profile_issues.end()));
  for (std::size_t index = 0; index < document.profiles.size(); ++index) {
    const std::string prefix = "profiles[" + std::to_string(index) + "].";
    validate_utf8_text(issues, prefix + "name", document.profiles[index].name);
    validate_setting_text(issues, document.profiles[index].settings, prefix + "settings.");
  }
  return issues;
}

ConfigurationEncodeResult encode_configuration(const ConfigurationDocument& document) {
  const auto issues = validate_configuration(document);
  const auto error_issue = std::ranges::find_if(
      issues, [](const ValidationIssue& issue) { return issue.severity == IssueSeverity::error; });
  if (error_issue != issues.end()) {
    return {
        .error =
            ConfigurationCodecError{
                .code = ConfigurationCodecErrorCode::validation_failed,
                .field = error_issue->field,
                .message = error_issue->message,
            },
    };
  }

  std::ostringstream output;
  output << kHeaderPrefix << document.format_version << '\n';
  encode_settings(output, "settings.", document.settings);
  encode_hotkeys(output, document.replay_hotkeys);
  write_field(output, "profiles.count", std::to_string(document.profiles.size()));
  for (std::size_t index = 0; index < document.profiles.size(); ++index) {
    const GameProfile& profile = document.profiles[index];
    const std::string prefix = "profile." + std::to_string(index) + '.';
    write_field(output, prefix + "name", quote(profile.name));
    write_field(output, prefix + "match_kind", to_string(profile.match_kind));
    write_field(output, prefix + "executable", quote(path_to_utf8(profile.executable)));
    encode_settings(output, prefix + "settings.", profile.settings);
  }
  return {.text = output.str()};
}

ConfigurationDecodeResult decode_configuration(const std::string_view text) {
  ConfigurationCodecError error;
  std::uint32_t format_version = 0;
  auto fields = parse_fields(text, format_version, error);
  if (!fields.has_value()) {
    return {.error = std::move(error)};
  }

  FieldReader reader(std::move(*fields), error);
  ConfigurationDocument document;
  document.format_version = current_configuration_format;
  if (!decode_settings(reader, "settings.", document.settings, format_version)) {
    return {.error = std::move(error)};
  }
  if (format_version == 1) {
    document.replay_hotkeys = input::default_replay_hotkeys();
  } else if (!decode_hotkeys(reader, document.replay_hotkeys, format_version)) {
    return {.error = std::move(error)};
  }

  std::size_t profile_count = 0;
  if (!reader.read_unsigned("profiles.count", profile_count)) {
    return {.error = std::move(error)};
  }
  if (profile_count > kMaximumProfiles) {
    reader.invalid("profiles.count", 0, "At most 128 game profiles are supported.");
    return {.error = std::move(error)};
  }
  document.profiles.resize(profile_count);
  for (std::size_t index = 0; index < profile_count; ++index) {
    if (!decode_profile(reader, index, document.profiles[index], format_version)) {
      return {.error = std::move(error)};
    }
  }
  if (!reader.finish()) {
    return {.error = std::move(error)};
  }

  const auto issues = validate_configuration(document);
  const auto error_issue = std::ranges::find_if(
      issues, [](const ValidationIssue& issue) { return issue.severity == IssueSeverity::error; });
  if (error_issue != issues.end()) {
    return {
        .error =
            ConfigurationCodecError{
                .code = ConfigurationCodecErrorCode::validation_failed,
                .field = error_issue->field,
                .message = error_issue->message,
            },
    };
  }
  return {.document = std::move(document)};
}

}  // namespace naddle::config
