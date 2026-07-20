#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <map>
#include <optional>
#include <naddle/library/catalog.hpp>
#include <naddle/library/catalog_store.hpp>
#include <naddle/media/clip_editor.hpp>
#include <naddle/media/matroska_validator.hpp>
#include <naddle/media/mp4_export.hpp>
#include <naddle/media/thumbnail.hpp>
#include <string>
#include <string_view>
#include <vector>

namespace {

[[nodiscard]] std::filesystem::path naddle_directory() {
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
  return directory;
}

[[nodiscard]] std::filesystem::path catalog_path() {
  return naddle_directory() / "catalog.naddle";
}

[[nodiscard]] std::filesystem::path clips_directory() {
  const std::filesystem::path directory = naddle_directory() / "clips";
  std::error_code error;
  std::filesystem::create_directories(directory, error);
  return directory;
}

// Resolves a clip argument: an existing path is used directly, otherwise it is looked up by name in
// the clips directory, with an .mkv extension supplied when missing.
[[nodiscard]] std::filesystem::path resolve_clip(const std::filesystem::path& directory,
                                                 const std::string_view name) {
  std::filesystem::path candidate(name);
  std::error_code error;
  if (std::filesystem::exists(candidate, error)) {
    return candidate;
  }
  candidate = directory / name;
  if (candidate.extension().empty()) {
    candidate.replace_extension(".mkv");
  }
  return candidate;
}

[[nodiscard]] std::optional<double> parse_seconds(const std::string_view text) {
  double value = 0;
  const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
  if (result.ec != std::errc{} || result.ptr != text.data() + text.size() || value < 0) {
    return std::nullopt;
  }
  return value;
}

[[nodiscard]] std::chrono::nanoseconds seconds_to_ns(const double seconds) {
  return std::chrono::nanoseconds{static_cast<std::int64_t>(seconds * 1'000'000'000.0)};
}

int list_clips(const std::filesystem::path& directory) {
  std::vector<std::filesystem::path> clips;
  std::error_code error;
  for (const auto& entry : std::filesystem::directory_iterator(directory, error)) {
    if (entry.is_regular_file(error) && entry.path().extension() == ".mkv") {
      clips.push_back(entry.path());
    }
  }
  std::ranges::sort(clips);

  // The catalog carries the game, timestamps, and tags that a directory listing cannot show.
  const naddle::library::CatalogStore store(catalog_path());
  std::map<std::string, naddle::library::ClipRecord> catalogued;
  if (const auto loaded = store.load_or_create(); loaded.snapshot.has_value()) {
    for (const naddle::library::ClipRecord& record : loaded.snapshot->clips) {
      catalogued.emplace(record.media_path.filename().string(), record);
    }
  }

  std::cout << "clips in " << directory.string() << "\n\n";
  if (clips.empty()) {
    std::cout << "  (none yet - save a clip from the recorder first)\n";
    return EXIT_SUCCESS;
  }
  std::cout << "  name                                 game                        length     size"
               "   tracks\n";
  for (const std::filesystem::path& clip : clips) {
    const auto report = naddle::media::validate_matroska_segment(clip);
    const auto size_mb = static_cast<double>(std::filesystem::file_size(clip, error)) / 1'048'576.0;
    const auto record = catalogued.find(clip.filename().string());
    const std::string game =
        record == catalogued.end() ? std::string("-") : record->second.game_name;
    const std::string favorite =
        record != catalogued.end() && record->second.favorite ? " *" : "";
    char line[320];
    std::snprintf(line, sizeof(line), "  %-36.36s %-26.26s %6llu ms %6.1f MB  %zuV+%zuA%s%s",
                  clip.filename().string().c_str(), game.c_str(),
                  static_cast<unsigned long long>(report.duration_ns / 1'000'000ULL), size_mb,
                  report.video_track_count, report.audio_track_count,
                  report.valid ? "" : "  (unreadable)", favorite.c_str());
    std::cout << line << '\n';
  }
  if (catalogued.empty()) {
    std::cout << "\n  (no catalog yet - clips saved by the recorder are catalogued automatically)\n";
  }
  return EXIT_SUCCESS;
}

int trim_clip(const std::filesystem::path& directory, const std::string_view name,
              const double in_seconds, const double out_seconds,
              const std::optional<std::string_view> output_name) {
  const auto input = resolve_clip(directory, name);
  std::error_code error;
  if (!std::filesystem::exists(input, error)) {
    std::cerr << "clip not found: " << input.string() << '\n';
    return EXIT_FAILURE;
  }
  std::filesystem::path output;
  if (output_name.has_value()) {
    output = resolve_clip(directory, *output_name);
  } else {
    output = input;
    output.replace_filename(input.stem().string() + "-trim.mkv");
  }
  std::filesystem::remove(output, error);

  const auto result = naddle::media::trim_clip({.input = input,
                                                .output = output,
                                                .trim_in = seconds_to_ns(in_seconds),
                                                .trim_out = seconds_to_ns(out_seconds)});
  if (!result.succeeded) {
    std::cerr << "trim failed: " << result.detail << '\n';
    return EXIT_FAILURE;
  }
  std::cout << "trimmed to " << result.duration.count() / 1'000'000LL << " ms -> "
            << output.filename().string() << '\n';
  return EXIT_SUCCESS;
}

// Parses "Name=mute" or "Name=-6" into an export mix adjustment.
[[nodiscard]] std::optional<naddle::media::AudioTrackMix> parse_track_mix(
    const std::string_view text) {
  const auto separator = text.find('=');
  if (separator == std::string_view::npos || separator == 0) {
    return std::nullopt;
  }
  naddle::media::AudioTrackMix mix;
  mix.track_name = std::string(text.substr(0, separator));
  const auto value = text.substr(separator + 1);
  if (value == "mute" || value == "off") {
    mix.muted = true;
    return mix;
  }
  double decibels = 0;
  const auto result = std::from_chars(value.data(), value.data() + value.size(), decibels);
  if (result.ec != std::errc{} || result.ptr != value.data() + value.size()) {
    return std::nullopt;
  }
  mix.gain_db = decibels;
  return mix;
}

int export_clip(const std::filesystem::path& directory, const std::string_view name,
                const std::optional<std::string_view> output_name,
                const naddle::media::Mp4ExportOptions& options) {
  const auto input = resolve_clip(directory, name);
  std::error_code error;
  if (!std::filesystem::exists(input, error)) {
    std::cerr << "clip not found: " << input.string() << '\n';
    return EXIT_FAILURE;
  }
  std::filesystem::path output;
  if (output_name.has_value()) {
    output = std::filesystem::path(*output_name);
    if (!output.is_absolute()) {
      output = directory / output;
    }
  } else {
    output = input;
    output.replace_extension(".mp4");
  }
  std::filesystem::remove(output, error);

  const auto result = naddle::media::export_clip_to_mp4(input, output, options);
  if (!result.succeeded) {
    std::cerr << "export failed: " << result.detail << '\n';
    return EXIT_FAILURE;
  }
  std::cout << "exported " << result.duration.count() / 1'000'000LL << " ms "
            << (result.has_audio ? "with AAC audio" : "(video only)") << " -> "
            << output.filename().string() << '\n';
  return EXIT_SUCCESS;
}

int thumbnail_clip(const std::filesystem::path& directory, const std::string_view name) {
  const auto input = resolve_clip(directory, name);
  std::error_code error;
  if (!std::filesystem::exists(input, error)) {
    std::cerr << "clip not found: " << input.string() << '\n';
    return EXIT_FAILURE;
  }
  auto output = input;
  output.replace_extension(".jpg");
  const auto result = naddle::media::extract_thumbnail({.input = input, .output = output});
  if (!result.succeeded) {
    std::cerr << "thumbnail failed: " << result.detail << '\n';
    return EXIT_FAILURE;
  }
  std::cout << "thumbnail " << result.width << 'x' << result.height << " -> "
            << output.filename().string() << '\n';
  return EXIT_SUCCESS;
}

int delete_clip(const std::filesystem::path& directory, const std::string_view name) {
  const auto input = resolve_clip(directory, name);
  std::error_code error;
  if (!std::filesystem::exists(input, error)) {
    std::cerr << "clip not found: " << input.string() << '\n';
    return EXIT_FAILURE;
  }
  const auto trash = directory / "trash";
  std::filesystem::create_directories(trash, error);
  const auto destination = trash / input.filename();
  std::filesystem::rename(input, destination, error);
  if (error) {
    std::cerr << "could not move the clip to trash: " << error.message() << '\n';
    return EXIT_FAILURE;
  }
  std::cout << "moved to trash: " << input.filename().string() << '\n';
  return EXIT_SUCCESS;
}

// Opens a media file with the Media Foundation source reader and reports the decodable video and
// audio formats, proving the container is genuinely playable rather than merely well-formed.
int probe_clip(const std::filesystem::path& directory, const std::string_view name) {
  using Microsoft::WRL::ComPtr;
  const auto input = resolve_clip(directory, name);
  std::error_code error;
  if (!std::filesystem::exists(input, error)) {
    std::cerr << "clip not found: " << input.string() << '\n';
    return EXIT_FAILURE;
  }
  if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) || FAILED(MFStartup(MF_VERSION))) {
    std::cerr << "Media Foundation is unavailable.\n";
    return EXIT_FAILURE;
  }
  int status = EXIT_FAILURE;
  {
    ComPtr<IMFSourceReader> reader;
    if (FAILED(MFCreateSourceReaderFromURL(input.wstring().c_str(), nullptr, &reader))) {
      std::cerr << "the file could not be opened as a media source.\n";
    } else {
      std::cout << "probe " << input.filename().string() << ":\n";
      const auto describe = [&](const DWORD stream, const char* label) {
        ComPtr<IMFMediaType> type;
        if (FAILED(reader->GetNativeMediaType(stream, 0, &type))) {
          return;
        }
        GUID subtype{};
        type->GetGUID(MF_MT_SUBTYPE, &subtype);
        if (subtype == MFVideoFormat_H264) {
          std::uint64_t size = 0;
          type->GetUINT64(MF_MT_FRAME_SIZE, &size);
          std::cout << "  video: H.264 " << static_cast<std::uint32_t>(size >> 32) << 'x'
                    << static_cast<std::uint32_t>(size & 0xFFFFFFFF) << '\n';
          status = EXIT_SUCCESS;
        } else if (subtype == MFAudioFormat_AAC) {
          std::uint32_t rate = 0;
          std::uint32_t channels = 0;
          type->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate);
          type->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels);
          std::cout << "  audio: AAC " << rate << " Hz, " << channels << " ch\n";
        } else {
          std::cout << "  " << label << ": present\n";
        }
      };
      describe(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), "video");
      describe(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), "audio");
    }
  }
  MFShutdown();
  CoUninitialize();
  return status;
}

void print_usage() {
  std::cout << "Naddle clip library\n"
            << "  naddle-library list\n"
            << "  naddle-library trim <clip> <start-seconds> <end-seconds> [<output>]\n"
            << "  naddle-library export <clip> [<output.mp4>] [--track <name>=mute|<db>]...\n"
            << "  naddle-library thumbnail <clip>\n"
            << "  naddle-library play <clip>\n"
            << "  naddle-library delete <clip>\n";
}

}  // namespace

int main(const int argument_count, const char* const* arguments) {
  const auto directory = clips_directory();
  if (argument_count < 2) {
    print_usage();
    return EXIT_SUCCESS;
  }
  const std::string_view command = arguments[1];

  if (command == "list") {
    return list_clips(directory);
  }
  if (command == "delete" && argument_count >= 3) {
    return delete_clip(directory, arguments[2]);
  }
  if (command == "export" && argument_count >= 3) {
    std::optional<std::string_view> output;
    naddle::media::Mp4ExportOptions options;
    for (int index = 3; index < argument_count; ++index) {
      const std::string_view argument = arguments[index];
      if (argument == "--track" && index + 1 < argument_count) {
        const auto mix = parse_track_mix(arguments[++index]);
        if (!mix.has_value()) {
          std::cerr << "--track expects <name>=mute or <name>=<decibels>, e.g. Microphone=-6\n";
          return EXIT_FAILURE;
        }
        options.audio_mix.push_back(*mix);
      } else if (!output.has_value()) {
        output = argument;
      }
    }
    return export_clip(directory, arguments[2], output, options);
  }
  if (command == "probe" && argument_count >= 3) {
    return probe_clip(directory, arguments[2]);
  }
  if (command == "thumbnail" && argument_count >= 3) {
    return thumbnail_clip(directory, arguments[2]);
  }
  if (command == "play" && argument_count >= 3) {
    const auto clip = resolve_clip(directory, arguments[2]);
    std::error_code error;
    if (!std::filesystem::exists(clip, error)) {
      std::cerr << "clip not found: " << clip.string() << '\n';
      return EXIT_FAILURE;
    }
    ShellExecuteW(nullptr, L"open", clip.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    std::cout << "opened " << clip.filename().string() << " in the default player\n";
    return EXIT_SUCCESS;
  }
  if (command == "trim" && argument_count >= 5) {
    const auto in_seconds = parse_seconds(arguments[3]);
    const auto out_seconds = parse_seconds(arguments[4]);
    if (!in_seconds.has_value() || !out_seconds.has_value()) {
      std::cerr << "start and end must be non-negative numbers of seconds.\n";
      return EXIT_FAILURE;
    }
    const std::optional<std::string_view> output =
        argument_count >= 6 ? std::optional<std::string_view>{arguments[5]} : std::nullopt;
    return trim_clip(directory, arguments[2], *in_seconds, *out_seconds, output);
  }

  print_usage();
  return EXIT_FAILURE;
}
