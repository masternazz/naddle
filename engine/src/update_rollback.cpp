#include <naddle/update/rollback.hpp>

#include <fstream>
#include <string>
#include <vector>

namespace naddle::update {
namespace {

constexpr wchar_t manifest_name[] = L"rollback.manifest";

[[nodiscard]] bool safe_relative_file(const std::filesystem::path& value) {
  return !value.empty() && value.is_relative() && !value.has_parent_path() &&
         value.extension() == L".exe";
}

}  // namespace

bool create_rollback_snapshot(const std::filesystem::path& application_directory,
                              const std::filesystem::path& snapshot_directory,
                              const std::span<const std::filesystem::path> files) noexcept {
  std::error_code error;
  std::filesystem::remove_all(snapshot_directory, error);
  error.clear();
  std::filesystem::create_directories(snapshot_directory, error);
  if (error) return false;
  std::ofstream manifest(snapshot_directory / manifest_name, std::ios::trunc);
  if (!manifest) return false;
  for (const auto& file : files) {
    if (!safe_relative_file(file) || !std::filesystem::is_regular_file(application_directory / file, error)) {
      return false;
    }
    error.clear();
    std::filesystem::copy_file(application_directory / file, snapshot_directory / file,
                               std::filesystem::copy_options::overwrite_existing, error);
    if (error) return false;
    manifest << file.generic_string() << '\n';
    if (!manifest) return false;
  }
  return true;
}

bool restore_rollback_snapshot(const std::filesystem::path& application_directory,
                               const std::filesystem::path& snapshot_directory) noexcept {
  std::ifstream manifest(snapshot_directory / manifest_name);
  if (!manifest) return false;
  std::vector<std::filesystem::path> files;
  std::string line;
  while (std::getline(manifest, line)) {
    const std::filesystem::path file(line);
    if (!safe_relative_file(file)) return false;
    files.push_back(file);
  }
  if (files.empty()) return false;
  std::error_code error;
  for (const auto& file : files) {
    if (!std::filesystem::is_regular_file(snapshot_directory / file, error)) return false;
    error.clear();
    std::filesystem::copy_file(snapshot_directory / file, application_directory / file,
                               std::filesystem::copy_options::overwrite_existing, error);
    if (error) return false;
  }
  return true;
}

}  // namespace naddle::update
