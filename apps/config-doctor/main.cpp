#include <Windows.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <naddle/config/configuration_codec.hpp>
#include <naddle/config/configuration_store.hpp>
#include <naddle/config/profiles.hpp>
#include <system_error>

namespace {

[[nodiscard]] std::filesystem::path diagnostic_directory() {
  return std::filesystem::temp_directory_path() /
         (L"naddle-config-doctor-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
          std::to_wstring(GetTickCount64()));
}

}  // namespace

int main() {
  using naddle::config::ConfigurationLoadDisposition;

  const std::filesystem::path directory = diagnostic_directory();
  const std::filesystem::path path = directory / L"settings.naddle";
  const naddle::config::ConfigurationStore store(path);

  const auto missing = store.load();
  if (missing.disposition != ConfigurationLoadDisposition::missing_defaults ||
      !missing.can_apply()) {
    std::cerr << "Missing-file recovery failed.\n";
    return EXIT_FAILURE;
  }

  naddle::config::ConfigurationDocument document;
  document.settings.video.frames_per_second = 144;
  document.settings.audio.voice_chat_process = "Discord.exe";
  document.profiles.push_back({
      .name = "Diagnostic game",
      .match_kind = naddle::config::ProfileMatchKind::exact_path,
      .executable = LR"(C:\Games\Diagnostic\game.exe)",
      .settings = document.settings,
  });
  document.profiles.front().settings.video.frames_per_second = 240;

  const auto saved = store.save(document);
  if (!saved.saved) {
    std::cerr << "Atomic save failed: " << saved.error->message << '\n';
    return EXIT_FAILURE;
  }
  const auto loaded = store.load();
  if (loaded.disposition != ConfigurationLoadDisposition::loaded) {
    std::cerr << "Saved configuration did not reload.\n";
    return EXIT_FAILURE;
  }

  const auto effective = naddle::config::resolve_effective_settings(
      loaded.document.settings, loaded.document.profiles, LR"(c:\games\diagnostic\GAME.EXE)");
  if (!effective.profile_index.has_value() || effective.settings.video.frames_per_second != 240) {
    std::cerr << "Exact-path profile resolution failed.\n";
    return EXIT_FAILURE;
  }

  {
    std::ofstream corrupt(path, std::ios::binary | std::ios::trunc);
    corrupt << "damaged\n";
  }
  const auto recovered = store.load();
  if (recovered.disposition != ConfigurationLoadDisposition::corrupt_defaults ||
      !recovered.recovered_corrupt_path.has_value()) {
    std::cerr << "Corrupt-file recovery failed.\n";
    return EXIT_FAILURE;
  }

  std::cout << "Naddle configuration diagnostic passed.\n"
            << "  atomic save/load: yes\n"
            << "  exact-path profile precedence: yes\n"
            << "  corrupt file preserved as: " << recovered.recovered_corrupt_path->string()
            << '\n';

  std::error_code cleanup_error;
  std::filesystem::remove_all(directory, cleanup_error);
  if (cleanup_error) {
    std::cerr << "Temporary diagnostic cleanup failed: " << cleanup_error.message() << '\n';
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
