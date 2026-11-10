#include <Windows.h>

#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
namespace fs = std::filesystem;
const std::array<fs::path, 5> application_files = {
    L"naddle-recorder-host.exe", L"naddle-desktop.exe", L"naddle-library.exe",
    L"naddle-settings.exe", L"naddle-report.exe"};
int failures = 0;
void expect(const bool value, const std::string_view message) {
  if (!value) { ++failures; std::cerr << "FAIL: " << message << '\n'; }
}

class Fixture final {
 public:
  Fixture() {
    const auto temporary = fs::canonical(fs::temp_directory_path());
    for (unsigned attempt = 0; attempt < 100; ++attempt) {
      const auto candidate = temporary / (L"naddle-update-tests-" + std::to_wstring(GetCurrentProcessId()) +
          L"-" + std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(attempt));
      if (fs::create_directory(candidate)) { root = candidate; return; }
    }
    throw std::runtime_error("Could not create a unique temporary fixture");
  }
  ~Fixture() {
    std::error_code error;
    // Only this newly created direct child of TEMP is ever removed.
    fs::remove_all(root, error);
  }
  fs::path root;
};

void write(const fs::path& path, const std::string_view bytes) {
  fs::create_directories(path.parent_path());
  std::ofstream output(path, std::ios::binary);
  output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  if (!output) throw std::runtime_error("Could not write fixture bytes");
}
std::string read(const fs::path& path) {
  std::ifstream input(path, std::ios::binary);
  if (!input) throw std::runtime_error("Could not read fixture bytes");
  return {std::istreambuf_iterator<char>(input), {}};
}
using Bytes = std::map<fs::path, std::string>;
Bytes snapshot(const fs::path& root) {
  Bytes bytes;
  for (const auto& entry : fs::recursive_directory_iterator(root)) {
    if (entry.is_regular_file()) bytes.emplace(entry.path().lexically_relative(root), read(entry.path()));
  }
  return bytes;
}

DWORD run(const fs::path& updater, const std::wstring& arguments) {
  std::wstring command = L"\"" + updater.wstring() + L"\" " + arguments;
  STARTUPINFOW startup{.cb = sizeof(STARTUPINFOW)};
  PROCESS_INFORMATION process{};
  if (CreateProcessW(updater.c_str(), command.data(), nullptr, nullptr, FALSE,
                     CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process) == FALSE)
    throw std::runtime_error("Could not launch updater child process");
  const DWORD waited = WaitForSingleObject(process.hProcess, 10000);
  DWORD code = EXIT_FAILURE;
  if (waited == WAIT_OBJECT_0) {
    GetExitCodeProcess(process.hProcess, &code);
  } else {
    TerminateProcess(process.hProcess, EXIT_FAILURE);
    WaitForSingleObject(process.hProcess, 5000);
  }
  CloseHandle(process.hThread);
  CloseHandle(process.hProcess);
  if (waited != WAIT_OBJECT_0) throw std::runtime_error("Updater child process timed out");
  return code;
}

void copied_install_round_trip(const fs::path& updater, const fs::path& production) {
  const Fixture fixture;
  const auto installed = fixture.root / L"installed";
  const auto staged = fixture.root / L"staged";
  for (const auto& file : application_files) {
    write(installed / file, "original:" + file.string());
    write(staged / file, "replacement:" + file.string());
  }
  const std::string clip("fixture clip\0\x01\xff", 15);
  write(installed / L"Videos/Naddle/clip.mkv", clip);
  write(installed / L"settings.json", "keep settings");
  write(installed / L"unrelated.exe", "keep unrelated executable");
  write(staged / L"settings.json", "must not replace settings");
  write(staged / L"unrelated.exe", "must not replace unrelated executable");
  write(staged / L"Videos/Naddle/clip.mkv", "must not replace the clip");
  const auto original = snapshot(fixture.root);
  const auto root_option = L" --test-application-root \"" + installed.wstring() + L"\"";
  const auto install = L"--install \"" + staged.wstring() + L"\"";

  expect(run(updater, install + root_option) != EXIT_SUCCESS, "install requires explicit confirmation");
  expect(snapshot(fixture.root) == original, "unconfirmed install changes no fixture bytes");
  expect(run(updater, L"--rollback" + root_option) != EXIT_SUCCESS, "rollback requires explicit confirmation");
  expect(snapshot(fixture.root) == original, "unconfirmed rollback changes no fixture bytes");
  expect(run(production, install + L" --confirm" + root_option) != EXIT_SUCCESS,
         "production updater rejects test-only application-root override");
  expect(snapshot(fixture.root) == original, "production override rejection changes no fixture bytes");
  expect(run(updater, install + L" --confirm") != EXIT_SUCCESS, "test updater refuses absent fixture root");
  expect(run(updater, install + L" --confirm --test-application-root \"" + fixture.root.wstring() + L"\"") != EXIT_SUCCESS,
         "test updater rejects a root outside the installed fixture directory");
  expect(run(updater, L"--install \"" + installed.wstring() + L"\" --confirm" + root_option) != EXIT_SUCCESS,
         "test updater rejects a staging path outside the staged fixture directory");
  expect(snapshot(fixture.root) == original, "invalid test invocations change no fixture bytes");

  expect(run(updater, install + L" --confirm" + root_option) == EXIT_SUCCESS, "confirmed copied install succeeds");
  auto updated = original;
  std::string manifest;
  for (const auto& file : application_files) {
    updated[fs::path(L"installed") / file] = original.at(fs::path(L"staged") / file);
    updated[fs::path(L"installed/.naddle-rollback") / file] = original.at(fs::path(L"installed") / file);
    manifest += file.string() + "\r\n";
  }
  updated[L"installed/.naddle-rollback/rollback.manifest"] = manifest;
  expect(snapshot(fixture.root) == updated, "install replaces only allowed files and creates original-byte rollback snapshot");
  expect(read(installed / L"Videos/Naddle/clip.mkv") == clip, "install preserves fixture clip bytes");

  expect(run(updater, L"--rollback --confirm" + root_option) == EXIT_SUCCESS, "confirmed rollback succeeds");
  for (const auto& file : application_files) {
    updated[fs::path(L"installed") / file] = original.at(fs::path(L"installed") / file);
  }
  expect(snapshot(fixture.root) == updated, "rollback restores every original executable and preserves all other bytes");
  expect(read(installed / L"Videos/Naddle/clip.mkv") == clip, "rollback preserves fixture clip bytes");
}
}  // namespace

int wmain(const int argc, wchar_t** argv) {
  if (argc != 3) return EXIT_FAILURE;
  try {
    copied_install_round_trip(fs::absolute(argv[1]), fs::absolute(argv[2]));
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << '\n';
    return EXIT_FAILURE;
  }
  return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
