#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <naddle/config/configuration_store.hpp>
#include <optional>
#include <string>
#include <utility>

namespace naddle::config {
namespace {

constexpr std::uint64_t kMaximumFileBytes = 4ULL * 1024ULL * 1024ULL;
std::atomic_uint64_t temporary_counter{};

class UniqueHandle final {
 public:
  explicit UniqueHandle(const HANDLE handle = INVALID_HANDLE_VALUE) : handle_(handle) {}

  ~UniqueHandle() {
    reset();
  }

  UniqueHandle(const UniqueHandle&) = delete;
  UniqueHandle& operator=(const UniqueHandle&) = delete;

  UniqueHandle(UniqueHandle&& other) noexcept : handle_(other.handle_) {
    other.handle_ = INVALID_HANDLE_VALUE;
  }

  UniqueHandle& operator=(UniqueHandle&& other) noexcept {
    if (this != &other) {
      reset();
      handle_ = other.handle_;
      other.handle_ = INVALID_HANDLE_VALUE;
    }
    return *this;
  }

  [[nodiscard]] HANDLE get() const noexcept {
    return handle_;
  }

  [[nodiscard]] bool valid() const noexcept {
    return handle_ != INVALID_HANDLE_VALUE && handle_ != nullptr;
  }

  void reset(const HANDLE handle = INVALID_HANDLE_VALUE) noexcept {
    if (valid()) {
      CloseHandle(handle_);
    }
    handle_ = handle;
  }

 private:
  HANDLE handle_;
};

class TemporaryFile final {
 public:
  explicit TemporaryFile(std::filesystem::path path) : path_(std::move(path)) {}

  ~TemporaryFile() {
    if (owned_ && !path_.empty()) {
      DeleteFileW(path_.c_str());
    }
  }

  TemporaryFile(const TemporaryFile&) = delete;
  TemporaryFile& operator=(const TemporaryFile&) = delete;

  [[nodiscard]] const std::filesystem::path& path() const noexcept {
    return path_;
  }

  void release() noexcept {
    owned_ = false;
  }

 private:
  std::filesystem::path path_;
  bool owned_{true};
};

[[nodiscard]] ConfigurationStoreError make_error(const ConfigurationStoreErrorCode code,
                                                 const DWORD system_error, std::string message) {
  if (system_error != ERROR_SUCCESS) {
    message += " (Windows error " + std::to_string(system_error) + ")";
  }
  return {.code = code, .system_error = system_error, .message = std::move(message)};
}

[[nodiscard]] bool missing_error(const DWORD error) noexcept {
  return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
}

[[nodiscard]] std::optional<std::string> read_file(const std::filesystem::path& path,
                                                   ConfigurationStoreError& error) {
  UniqueHandle file(CreateFileW(
      path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
      OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
  if (!file.valid()) {
    error = make_error(ConfigurationStoreErrorCode::open_failed, GetLastError(),
                       "Could not open the configuration file.");
    return std::nullopt;
  }

  LARGE_INTEGER size{};
  if (GetFileSizeEx(file.get(), &size) == FALSE || size.QuadPart < 0) {
    error = make_error(ConfigurationStoreErrorCode::read_failed, GetLastError(),
                       "Could not determine the configuration file size.");
    return std::nullopt;
  }
  if (static_cast<std::uint64_t>(size.QuadPart) > kMaximumFileBytes) {
    error = make_error(ConfigurationStoreErrorCode::file_too_large, ERROR_SUCCESS,
                       "Configuration exceeds the 4 MiB safety limit.");
    return std::nullopt;
  }

  std::string content(static_cast<std::size_t>(size.QuadPart), '\0');
  std::size_t total = 0;
  while (total < content.size()) {
    const std::size_t remaining = content.size() - total;
    const DWORD requested =
        static_cast<DWORD>(std::min<std::size_t>(remaining, std::numeric_limits<DWORD>::max()));
    DWORD read = 0;
    if (ReadFile(file.get(), content.data() + total, requested, &read, nullptr) == FALSE) {
      error = make_error(ConfigurationStoreErrorCode::read_failed, GetLastError(),
                         "Could not read the configuration file.");
      return std::nullopt;
    }
    if (read == 0) {
      error = make_error(ConfigurationStoreErrorCode::read_failed, ERROR_HANDLE_EOF,
                         "Configuration file ended before its reported size.");
      return std::nullopt;
    }
    total += read;
  }
  return content;
}

[[nodiscard]] std::optional<std::filesystem::path> recovery_path(
    const std::filesystem::path& original) {
  for (std::uint32_t suffix = 0; suffix < 1000; ++suffix) {
    std::filesystem::path candidate = original;
    const std::wstring extension =
        suffix == 0 ? std::wstring(L".corrupt") : L".corrupt." + std::to_wstring(suffix);
    candidate += extension;
    const DWORD attributes = GetFileAttributesW(candidate.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES && missing_error(GetLastError())) {
      return candidate;
    }
  }
  return std::nullopt;
}

[[nodiscard]] std::optional<std::filesystem::path> quarantine_corrupt_file(
    const std::filesystem::path& original, ConfigurationStoreError& error) {
  const auto destination = recovery_path(original);
  if (!destination.has_value()) {
    error = make_error(ConfigurationStoreErrorCode::recovery_failed, ERROR_ALREADY_EXISTS,
                       "No available corrupt-file recovery name was found.");
    return std::nullopt;
  }
  if (MoveFileExW(original.c_str(), destination->c_str(), MOVEFILE_WRITE_THROUGH) == FALSE) {
    error = make_error(ConfigurationStoreErrorCode::recovery_failed, GetLastError(),
                       "Could not preserve the corrupt configuration file.");
    return std::nullopt;
  }
  return destination;
}

struct CreatedTemporaryFile {
  std::filesystem::path path;
  UniqueHandle handle;
};

[[nodiscard]] std::optional<CreatedTemporaryFile> create_temporary_file(
    const std::filesystem::path& destination, ConfigurationStoreError& error) {
  const std::filesystem::path directory = destination.parent_path();
  const std::wstring filename = destination.filename().native();
  for (int attempt = 0; attempt < 16; ++attempt) {
    const std::uint64_t counter = temporary_counter.fetch_add(1, std::memory_order_relaxed);
    const std::filesystem::path path =
        directory / (filename + L".tmp." + std::to_wstring(GetCurrentProcessId()) + L"." +
                     std::to_wstring(counter));
    UniqueHandle handle(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                    FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    if (handle.valid()) {
      return CreatedTemporaryFile{.path = path, .handle = std::move(handle)};
    }
    if (GetLastError() != ERROR_FILE_EXISTS && GetLastError() != ERROR_ALREADY_EXISTS) {
      error = make_error(ConfigurationStoreErrorCode::open_failed, GetLastError(),
                         "Could not create a temporary configuration file.");
      return std::nullopt;
    }
  }
  error = make_error(ConfigurationStoreErrorCode::open_failed, ERROR_FILE_EXISTS,
                     "Could not allocate a unique temporary configuration file.");
  return std::nullopt;
}

[[nodiscard]] bool write_all(const HANDLE file, const std::string_view content,
                             ConfigurationStoreError& error) {
  std::size_t total = 0;
  while (total < content.size()) {
    const std::size_t remaining = content.size() - total;
    const DWORD requested =
        static_cast<DWORD>(std::min<std::size_t>(remaining, std::numeric_limits<DWORD>::max()));
    DWORD written = 0;
    if (WriteFile(file, content.data() + total, requested, &written, nullptr) == FALSE ||
        written == 0) {
      error = make_error(ConfigurationStoreErrorCode::write_failed, GetLastError(),
                         "Could not write the temporary configuration file.");
      return false;
    }
    total += written;
  }
  if (FlushFileBuffers(file) == FALSE) {
    error = make_error(ConfigurationStoreErrorCode::flush_failed, GetLastError(),
                       "Could not flush the temporary configuration file to disk.");
    return false;
  }
  return true;
}

[[nodiscard]] bool atomic_replace(const std::filesystem::path& destination,
                                  const std::filesystem::path& temporary,
                                  ConfigurationStoreError& error) {
  const DWORD attributes = GetFileAttributesW(destination.c_str());
  if (attributes != INVALID_FILE_ATTRIBUTES) {
    if (ReplaceFileW(destination.c_str(), temporary.c_str(), nullptr,
                     REPLACEFILE_IGNORE_MERGE_ERRORS, nullptr, nullptr) != FALSE) {
      return true;
    }
    const DWORD replace_error = GetLastError();
    if (!missing_error(replace_error)) {
      error = make_error(ConfigurationStoreErrorCode::replace_failed, replace_error,
                         "Could not atomically replace the configuration file.");
      return false;
    }
  }

  if (MoveFileExW(temporary.c_str(), destination.c_str(),
                  MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) == FALSE) {
    error = make_error(ConfigurationStoreErrorCode::replace_failed, GetLastError(),
                       "Could not atomically install the configuration file.");
    return false;
  }
  return true;
}

}  // namespace

ConfigurationStore::ConfigurationStore(std::filesystem::path path) : path_(std::move(path)) {}

const std::filesystem::path& ConfigurationStore::path() const noexcept {
  return path_;
}

ConfigurationLoadResult ConfigurationStore::load() const {
  const DWORD attributes = GetFileAttributesW(path_.c_str());
  if (attributes == INVALID_FILE_ATTRIBUTES && missing_error(GetLastError())) {
    return {.disposition = ConfigurationLoadDisposition::missing_defaults};
  }

  ConfigurationStoreError read_error;
  auto content = read_file(path_, read_error);
  if (!content.has_value()) {
    return {.disposition = ConfigurationLoadDisposition::missing_defaults,
            .error = std::move(read_error)};
  }

  ConfigurationDecodeResult decoded = decode_configuration(*content);
  if (decoded) {
    return {
        .document = std::move(*decoded.document),
        .disposition = ConfigurationLoadDisposition::loaded,
    };
  }

  ConfigurationLoadResult result{
      .disposition = ConfigurationLoadDisposition::corrupt_defaults,
      .codec_error = std::move(decoded.error),
  };
  ConfigurationStoreError recovery_error;
  result.recovered_corrupt_path = quarantine_corrupt_file(path_, recovery_error);
  if (!result.recovered_corrupt_path.has_value()) {
    result.error = std::move(recovery_error);
  }
  return result;
}

ConfigurationSaveResult ConfigurationStore::save(const ConfigurationDocument& document) const {
  ConfigurationEncodeResult encoded = encode_configuration(document);
  if (!encoded) {
    return {
        .saved = false,
        .codec_error = std::move(encoded.error),
        .error = make_error(ConfigurationStoreErrorCode::invalid_configuration, ERROR_SUCCESS,
                            "Invalid configuration was not written."),
    };
  }

  const std::filesystem::path directory = path_.parent_path();
  if (!directory.empty()) {
    std::error_code directory_error;
    std::filesystem::create_directories(directory, directory_error);
    if (directory_error) {
      return {
          .error = make_error(ConfigurationStoreErrorCode::create_directory_failed,
                              static_cast<DWORD>(directory_error.value()),
                              "Could not create the configuration directory."),
      };
    }
  }

  ConfigurationStoreError io_error;
  auto created = create_temporary_file(path_, io_error);
  if (!created.has_value()) {
    return {.error = std::move(io_error)};
  }
  TemporaryFile temporary(created->path);
  if (!write_all(created->handle.get(), encoded.text, io_error)) {
    return {.error = std::move(io_error)};
  }
  created->handle.reset();
  if (!atomic_replace(path_, temporary.path(), io_error)) {
    return {.error = std::move(io_error)};
  }
  temporary.release();
  return {.saved = true};
}

}  // namespace naddle::config
