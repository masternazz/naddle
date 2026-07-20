#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <naddle/core/version.hpp>
#include <naddle/media/matroska_validator.hpp>
#include <naddle/media/mp4_export.hpp>
#include <naddle/recording/replay_recorder.hpp>
#include <naddle/system/capabilities.hpp>
#include <naddle/system/recommendation.hpp>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>

namespace {

using namespace std::chrono_literals;

// Writes every line to the console and to the report file at once, so the tester sees progress and
// still gets a complete file to send back.
class Report final {
 public:
  explicit Report(std::filesystem::path path) : path_(std::move(path)) {}

  template <typename T>
  Report& operator<<(const T& value) {
    std::cout << value;
    buffer_ << value;
    return *this;
  }

  [[nodiscard]] bool save() const {
    std::ofstream file(path_, std::ios::binary | std::ios::trunc);
    if (!file) {
      return false;
    }
    const std::string text = buffer_.str();
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    return file.good();
  }

  [[nodiscard]] const std::filesystem::path& path() const { return path_; }

 private:
  std::filesystem::path path_;
  std::ostringstream buffer_;
};

[[nodiscard]] std::string registry_string(const wchar_t* value) {
  wchar_t buffer[256]{};
  DWORD size = sizeof(buffer);
  if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", value,
                   RRF_RT_REG_SZ, nullptr, buffer, &size) != ERROR_SUCCESS) {
    return "unknown";
  }
  const int required =
      WideCharToMultiByte(CP_UTF8, 0, buffer, -1, nullptr, 0, nullptr, nullptr);
  if (required <= 1) {
    return "unknown";
  }
  std::string text(static_cast<std::size_t>(required - 1), '\0');
  WideCharToMultiByte(CP_UTF8, 0, buffer, -1, text.data(), required, nullptr, nullptr);
  return text;
}

// Windows 11 still reports "Windows 10" in ProductName, so the build number decides the name. A
// diagnostic report that names the wrong OS sends whoever reads it down the wrong path.
[[nodiscard]] std::string windows_description() {
  const std::string product = registry_string(L"ProductName");
  const std::string build_text = registry_string(L"CurrentBuild");
  const std::string display = registry_string(L"DisplayVersion");

  std::string name = product;
  const int build = std::atoi(build_text.c_str());
  if (build >= 22'000 && product.find("Windows 10") != std::string::npos) {
    name = product;
    name.replace(name.find("Windows 10"), std::string_view("Windows 10").size(), "Windows 11");
  }
  return name + " build " + build_text + " (" + display + ")";
}

[[nodiscard]] std::filesystem::path report_directory() {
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
  return directory;
}

void write_capabilities(Report& report, const naddle::SystemCapabilities& capabilities) {
  report << "Graphics adapters (" << capabilities.graphics_adapters.size() << ")\n";
  for (const auto& adapter : capabilities.graphics_adapters) {
    report << "  - " << adapter.name << "  [" << adapter.vendor << "]  "
           << naddle::format_bytes(adapter.dedicated_video_memory) << " dedicated"
           << (adapter.software ? "  (software adapter)" : "") << '\n';
  }
  report << "\nHardware video encoders (" << capabilities.video_encoders.size() << ")\n";
  for (const auto& encoder : capabilities.video_encoders) {
    report << "  - " << encoder.codec << ": " << encoder.name << '\n';
  }
  if (capabilities.video_encoders.empty()) {
    report << "  (none detected - recording will fall back to the software encoder)\n";
  }
  report << "\nAudio endpoints: " << capabilities.audio.active_outputs << " output(s), "
         << capabilities.audio.active_inputs << " input(s)\n";
  if (!capabilities.warnings.empty()) {
    report << "\nWarnings\n";
    for (const auto& warning : capabilities.warnings) {
      report << "  - " << warning << '\n';
    }
  }
}

// Runs the real pipeline briefly and reports exactly what happened, which is the part a capability
// scan alone cannot answer.
[[nodiscard]] bool run_live_test(Report& report, const std::chrono::seconds duration,
                                 const bool software) {
  report << "\n--- live recording test ("
         << (software ? "forced software encoder" : "default encoder selection") << ") ---\n";

  naddle::recording::ReplayRecorder recorder({
      .segment_config = {.target_segment_duration = 2s, .retention = 30s},
      .frames_per_second = 60,
      .encoder_preference = software
                                ? naddle::encoding::StreamEncoderPreference::RequireSoftware
                                : naddle::encoding::StreamEncoderPreference::PreferHardware,
  });
  if (!recorder.start()) {
    report << "RESULT: FAILED to start capture\n  " << recorder.last_error() << '\n';
    return false;
  }
  const auto started = recorder.stats();
  report << "  capture: " << started.capture_width << 'x' << started.capture_height
         << "  ->  encode: " << started.width << 'x' << started.height << '\n'
         << "  encoder: " << started.encoder_name << " ("
         << (started.hardware_encoder ? "hardware" : "software") << ")\n"
         << "  audio sources: " << started.audio_track_count << '\n';
  if (!started.active_application.empty()) {
    report << "  foreground application: " << started.active_application << '\n';
  }

  std::this_thread::sleep_for(duration);

  const auto clip = report_directory() / "naddle-report-clip.mkv";
  std::error_code error;
  std::filesystem::remove(clip, error);
  const auto freeze = recorder.freeze_last(duration > 4s ? 4s : duration, clip);
  const auto final_stats = recorder.stats();
  recorder.stop();

  report << "  frames encoded: " << final_stats.encoded_frames << '\n';
  if (!freeze.succeeded) {
    report << "RESULT: FAILED to save a clip\n  " << freeze.detail << '\n';
    return false;
  }
  const auto validation = naddle::media::validate_matroska_segment(clip);
  report << "  clip: " << freeze.clip_duration.count() / 1'000'000LL << " ms, "
         << validation.video_track_count << " video + " << validation.audio_track_count
         << " audio tracks, valid: " << (validation.valid ? "yes" : "NO") << '\n';

  const auto mp4 = report_directory() / "naddle-report-clip.mp4";
  std::filesystem::remove(mp4, error);
  const auto exported = naddle::media::export_clip_to_mp4(clip, mp4);
  report << "  mp4 export: " << (exported.succeeded ? "ok" : "FAILED") << " ("
         << (exported.succeeded ? (exported.has_audio ? "with AAC audio" : "video only")
                                : exported.detail)
         << ")\n";

  std::filesystem::remove(clip, error);
  std::filesystem::remove(mp4, error);
  report << "RESULT: " << (validation.valid && exported.succeeded ? "PASS" : "PARTIAL") << '\n';
  return validation.valid;
}

}  // namespace

int main(const int argument_count, const char* const* arguments) {
  std::chrono::seconds duration{6};
  bool include_software = true;
  for (int index = 1; index < argument_count; ++index) {
    const std::string_view argument = arguments[index];
    if (argument == "--seconds" && index + 1 < argument_count) {
      duration = std::chrono::seconds{std::atoi(arguments[++index])};
    } else if (argument == "--no-software-test") {
      include_software = false;
    }
  }
  if (duration < 2s || duration > 60s) {
    duration = 6s;
  }

  Report report(report_directory() / "naddle-compatibility-report.txt");
  report << "Naddle compatibility report\n"
         << "===========================\n"
         << "Naddle version: " << naddle::version << '\n'
         << "Windows: " << windows_description() << "\n\n";

  const auto capabilities = naddle::scan_system_capabilities();
  write_capabilities(report, capabilities);

  const auto profile = naddle::recommend_first_run_profile(naddle::RecommendationInput{
      .capabilities = capabilities,
      .source_width = static_cast<std::uint32_t>(GetSystemMetrics(SM_CXSCREEN)),
      .source_height = static_cast<std::uint32_t>(GetSystemMetrics(SM_CYSCREEN)),
      .storage_capacity_known = false,
      .storage_directory = report_directory(),
  });
  report << "\nRecommended profile: " << profile.settings.video.width << 'x'
         << profile.settings.video.height << " at " << profile.settings.video.frames_per_second
         << " fps, " << profile.settings.video.bitrate_bits_per_second / 1'000'000 << " Mbps\n"
         << "Recording supported: " << (profile.recorder_supported ? "yes" : "no") << '\n';
  for (const std::string& note : profile.notes) {
    report << "  note: " << note << '\n';
  }

  const bool hardware_ok = run_live_test(report, duration, false);
  bool software_ok = true;
  if (include_software) {
    software_ok = run_live_test(report, duration, true);
  }

  report << "\n--- summary ---\n"
         << "default encoder path: " << (hardware_ok ? "working" : "FAILED") << '\n';
  if (include_software) {
    report << "software encoder path: " << (software_ok ? "working" : "FAILED") << '\n';
  }
  report << "\nPlease attach this file when reporting a compatibility problem.\n";

  if (report.save()) {
    std::cout << "\nreport written to " << report.path().string() << '\n';
  } else {
    std::cerr << "\nthe report file could not be written\n";
    return EXIT_FAILURE;
  }
  return hardware_ok || software_ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
