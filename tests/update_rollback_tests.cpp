#include <Windows.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <naddle/update/rollback.hpp>
#include <string_view>
#include <vector>

namespace {
int failures = 0;
void expect(const bool value, const std::string_view message) {
  if (!value) { ++failures; std::cerr << "FAIL: " << message << '\n'; }
}
class TemporaryDirectory final {
 public:
  TemporaryDirectory() : path_(std::filesystem::temp_directory_path() /
                               ("naddle-update-tests-" + std::to_string(GetCurrentProcessId()))) {
    std::error_code error; std::filesystem::remove_all(path_, error); std::filesystem::create_directories(path_);
  }
  ~TemporaryDirectory() { std::error_code error; std::filesystem::remove_all(path_, error); }
  std::filesystem::path path_;
};
void write(const std::filesystem::path& path, const std::string_view value) { std::ofstream file(path); file << value; }
[[nodiscard]] std::string read(const std::filesystem::path& path) { std::ifstream file(path); return {std::istreambuf_iterator<char>(file), {}}; }
}

int main() {
  const TemporaryDirectory temporary;
  const auto application = temporary.path_ / "application";
  const auto snapshot = temporary.path_ / "snapshot";
  std::filesystem::create_directories(application);
  write(application / "naddle-desktop.exe", "old-desktop");
  write(application / "naddle-recorder-host.exe", "old-host");
  const std::vector files{std::filesystem::path("naddle-desktop.exe"), std::filesystem::path("naddle-recorder-host.exe")};
  expect(naddle::update::create_rollback_snapshot(application, snapshot, files), "snapshot saves before replacement");
  write(application / "naddle-desktop.exe", "new-desktop");
  write(application / "naddle-recorder-host.exe", "new-host");
  expect(naddle::update::restore_rollback_snapshot(application, snapshot), "snapshot restores application files");
  expect(read(application / "naddle-desktop.exe") == "old-desktop", "desktop restored");
  expect(read(application / "naddle-recorder-host.exe") == "old-host", "host restored");
  const std::vector invalid_files{std::filesystem::path("..\\clips.exe")};
  expect(!naddle::update::create_rollback_snapshot(application, snapshot, invalid_files),
         "parent traversal rejected");
  return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
