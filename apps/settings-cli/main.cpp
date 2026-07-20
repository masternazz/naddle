#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <naddle/config/configuration_codec.hpp>
#include <naddle/config/configuration_store.hpp>
#include <naddle/config/settings.hpp>
#include <naddle/system/capabilities.hpp>
#include <optional>
#include <string>
#include <string_view>

namespace {

[[nodiscard]] std::filesystem::path configuration_path() {
  std::filesystem::path directory;
  wchar_t* profile = nullptr;
  std::size_t length = 0;
  if (_wdupenv_s(&profile, &length, L"USERPROFILE") == 0 && profile != nullptr) {
    directory = std::filesystem::path(profile) / L"Videos" / L"Naddle";
    free(profile);
  }
  if (directory.empty()) {
    directory = std::filesystem::temp_directory_path() / "Naddle";
  }
  std::error_code error;
  std::filesystem::create_directories(directory, error);
  return directory / "config.naddle";
}

[[nodiscard]] std::string_view encoder_name(const naddle::EncoderPreference encoder) {
  return naddle::to_string(encoder);
}

[[nodiscard]] std::optional<naddle::EncoderPreference> parse_encoder(const std::string_view text) {
  if (text == "automatic") return naddle::EncoderPreference::automatic;
  if (text == "nvidia") return naddle::EncoderPreference::nvidia;
  if (text == "amd") return naddle::EncoderPreference::amd;
  if (text == "intel") return naddle::EncoderPreference::intel;
  if (text == "cpu") return naddle::EncoderPreference::cpu;
  return std::nullopt;
}

[[nodiscard]] std::optional<std::uint32_t> parse_uint(const std::string_view text) {
  std::uint32_t value = 0;
  const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
  if (result.ec != std::errc{} || result.ptr != text.data() + text.size()) {
    return std::nullopt;
  }
  return value;
}

[[nodiscard]] std::optional<bool> parse_bool(const std::string_view text) {
  if (text == "on" || text == "true" || text == "1") return true;
  if (text == "off" || text == "false" || text == "0") return false;
  return std::nullopt;
}

void print_settings(const naddle::AppSettings& settings) {
  std::cout << "video.resolution    ";
  if (settings.video.width == 0 || settings.video.height == 0) {
    std::cout << "native (record at the display's own resolution)\n";
  } else {
    std::cout << settings.video.width << 'x' << settings.video.height
              << " (ceiling; capture is scaled down to fit)\n";
  }
  std::cout << "video.fps           " << settings.video.frames_per_second << '\n'
            << "video.bitrate       " << settings.video.bitrate_bits_per_second << " bps\n"
            << "video.encoder       " << encoder_name(settings.video.encoder) << '\n'
            << "audio.system        " << (settings.audio.game_track ? "on" : "off") << '\n'
            << "audio.microphone    " << (settings.audio.microphone_track ? "on" : "off") << '\n'
            << "audio.voice_process " << (settings.audio.voice_chat_process.empty()
                                              ? "(none)"
                                              : settings.audio.voice_chat_process)
            << '\n'
            << "replay.segment_secs " << settings.replay.segment_duration_seconds << '\n'
            << "replay.max_clip_secs ";
  std::uint32_t maximum = 0;
  for (const std::uint32_t duration : settings.replay.clip_durations_seconds) {
    maximum = std::max(maximum, duration);
  }
  std::cout << maximum << '\n';
}

// Applies one key=value assignment. Returns false with a message on an unknown key or bad value.
[[nodiscard]] bool assign(naddle::AppSettings& settings, const std::string_view key,
                          const std::string_view value, std::string& error) {
  if (key == "video.resolution") {
    // "native" clears the ceiling; otherwise WIDTHxHEIGHT caps the encoded size.
    if (value == "native" || value == "0") {
      settings.video.width = 0;
      settings.video.height = 0;
      return true;
    }
    const auto separator = value.find('x');
    if (separator != std::string_view::npos) {
      const auto width = parse_uint(value.substr(0, separator));
      const auto height = parse_uint(value.substr(separator + 1));
      if (width.has_value() && height.has_value() && *width >= 2 && *height >= 2) {
        settings.video.width = *width;
        settings.video.height = *height;
        return true;
      }
    }
    error = "video.resolution expects WIDTHxHEIGHT, for example 1920x1080, or native";
  } else if (key == "video.fps") {
    if (const auto parsed = parse_uint(value)) {
      settings.video.frames_per_second = *parsed;
      return true;
    }
    error = "video.fps expects a number";
  } else if (key == "video.bitrate") {
    if (const auto parsed = parse_uint(value)) {
      settings.video.bitrate_bits_per_second = *parsed;
      return true;
    }
    error = "video.bitrate expects a number (bits per second)";
  } else if (key == "video.encoder") {
    if (const auto parsed = parse_encoder(value)) {
      settings.video.encoder = *parsed;
      return true;
    }
    error = "video.encoder expects automatic, nvidia, amd, intel, or cpu";
  } else if (key == "audio.system") {
    if (const auto parsed = parse_bool(value)) {
      settings.audio.game_track = *parsed;
      return true;
    }
    error = "audio.system expects on or off";
  } else if (key == "audio.microphone") {
    if (const auto parsed = parse_bool(value)) {
      settings.audio.microphone_track = *parsed;
      return true;
    }
    error = "audio.microphone expects on or off";
  } else if (key == "audio.voice_process") {
    // Routing a voice-chat app to its own track also excludes it from the system track.
    settings.audio.voice_chat_process = value == "none" ? std::string{} : std::string(value);
    settings.audio.voice_chat_track = !settings.audio.voice_chat_process.empty();
    return true;
  } else if (key == "replay.segment_secs") {
    if (const auto parsed = parse_uint(value)) {
      settings.replay.segment_duration_seconds = *parsed;
      return true;
    }
    error = "replay.segment_secs expects a number";
  } else {
    error = "unknown key: " + std::string(key);
    return false;
  }
  return false;
}

// Reports settings the detected hardware cannot honour, so a silent fallback at record time becomes
// an explicit warning at configuration time.
void warn_about_hardware(const naddle::AppSettings& settings) {
  if (settings.video.encoder == naddle::EncoderPreference::automatic ||
      settings.video.encoder == naddle::EncoderPreference::cpu) {
    return;
  }
  const auto capabilities = naddle::scan_system_capabilities();
  const std::string_view wanted = naddle::to_string(settings.video.encoder);

  // Encoder names are vendor-branded, so match the vendor of an adapter that reports encoders.
  const bool vendor_present =
      std::ranges::any_of(capabilities.graphics_adapters, [&](const naddle::GraphicsAdapter& a) {
        std::string vendor = a.vendor;
        std::ranges::transform(vendor, vendor.begin(),
                               [](const unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return vendor.find(wanted) != std::string::npos;
      });
  if (!vendor_present) {
    std::cout << "\nwarning: this machine has no " << wanted
              << " adapter, so recording will fall back to another encoder.\n"
              << "         adapters detected:";
    for (const auto& adapter : capabilities.graphics_adapters) {
      std::cout << ' ' << adapter.vendor;
    }
    std::cout << "\n         use 'automatic' to let Naddle choose.\n";
  }
}

void print_usage() {
  std::cout << "Naddle settings\n"
            << "  naddle-settings show\n"
            << "  naddle-settings set <key> <value> [<key> <value> ...]\n"
            << "  naddle-settings reset\n\n"
            << "keys: video.resolution, video.fps, video.bitrate, video.encoder, audio.system,\n"
            << "      audio.microphone, audio.voice_process, replay.segment_secs\n\n"
            << "audio.voice_process takes an executable name such as Discord.exe, or none.\n";
}

}  // namespace

int main(const int argument_count, const char* const* arguments) {
  const naddle::config::ConfigurationStore store(configuration_path());
  auto load = store.load();
  if (!load.can_apply()) {
    std::cerr << "Could not read or recover the configuration file.\n";
    return EXIT_FAILURE;
  }
  naddle::config::ConfigurationDocument document = std::move(load.document);

  if (argument_count < 2) {
    print_usage();
    return EXIT_SUCCESS;
  }
  const std::string_view command = arguments[1];

  if (command == "show") {
    std::cout << "config: " << configuration_path().string() << "\n\n";
    print_settings(document.settings);
    return EXIT_SUCCESS;
  }

  if (command == "reset") {
    document = naddle::config::ConfigurationDocument{};
  } else if (command == "set") {
    if (argument_count < 4 || (argument_count % 2) != 0) {
      std::cerr << "set expects one or more <key> <value> pairs.\n";
      return EXIT_FAILURE;
    }
    for (int index = 2; index + 1 < argument_count; index += 2) {
      std::string error;
      if (!assign(document.settings, arguments[index], arguments[index + 1], error)) {
        std::cerr << "error: " << error << '\n';
        return EXIT_FAILURE;
      }
    }
  } else {
    print_usage();
    return command == "help" || command == "--help" ? EXIT_SUCCESS : EXIT_FAILURE;
  }

  const auto issues = naddle::config::validate_configuration(document);
  if (naddle::has_validation_errors(issues)) {
    std::cerr << "The resulting configuration is invalid:\n";
    for (const naddle::ValidationIssue& issue : issues) {
      if (issue.severity == naddle::IssueSeverity::error) {
        std::cerr << "  " << issue.field << ": " << issue.message << '\n';
      }
    }
    return EXIT_FAILURE;
  }

  const auto saved = store.save(document);
  if (!saved.saved) {
    std::cerr << "Failed to write the configuration file.\n";
    return EXIT_FAILURE;
  }
  std::cout << "saved. restart the recorder host for changes to take effect.\n\n";
  print_settings(document.settings);
  warn_about_hardware(document.settings);
  return EXIT_SUCCESS;
}
