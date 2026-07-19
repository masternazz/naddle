#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iomanip>
#include <limits>
#include <naddle/library/catalog_store.hpp>
#include <span>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace naddle::library {
namespace {

std::atomic<std::uint64_t> temporary_sequence{1};

class ScopedHandle final {
 public:
  explicit ScopedHandle(const HANDLE handle = INVALID_HANDLE_VALUE) : handle_(handle) {}
  ~ScopedHandle() {
    if (handle_ != INVALID_HANDLE_VALUE && handle_ != nullptr) {
      CloseHandle(handle_);
    }
  }

  ScopedHandle(const ScopedHandle&) = delete;
  ScopedHandle& operator=(const ScopedHandle&) = delete;

  [[nodiscard]] HANDLE get() const {
    return handle_;
  }

 private:
  HANDLE handle_;
};

[[nodiscard]] std::string windows_error(const std::string_view operation, const DWORD error) {
  std::ostringstream output;
  output << operation << " failed (Win32 0x" << std::hex << std::uppercase << std::setw(8)
         << std::setfill('0') << error << ").";
  return output.str();
}

[[nodiscard]] bool valid_store_path(const std::filesystem::path& path) {
  return !path.empty() && path.is_absolute() && path.has_filename();
}

struct ReadResult {
  std::vector<std::byte> bytes;
  CatalogStoreError error{CatalogStoreError::none};
  std::string detail;
  bool missing{};
};

[[nodiscard]] ReadResult read_catalog_file(const std::filesystem::path& path) {
  const ScopedHandle file(CreateFileW(path.c_str(), GENERIC_READ,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                      nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
  if (file.get() == INVALID_HANDLE_VALUE) {
    const DWORD error = GetLastError();
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) {
      return ReadResult{.missing = true};
    }
    return ReadResult{.error = CatalogStoreError::io_error,
                      .detail = windows_error("Opening the clip catalog", error)};
  }

  LARGE_INTEGER file_size{};
  if (!GetFileSizeEx(file.get(), &file_size) || file_size.QuadPart < 0) {
    return ReadResult{.error = CatalogStoreError::io_error,
                      .detail = windows_error("Reading the clip catalog size", GetLastError())};
  }
  if (static_cast<std::uint64_t>(file_size.QuadPart) > maximum_catalog_file_size) {
    return ReadResult{.error = CatalogStoreError::catalog_too_large,
                      .detail = "Clip catalog exceeds 64 MiB."};
  }

  std::vector<std::byte> bytes(static_cast<std::size_t>(file_size.QuadPart));
  std::size_t position = 0;
  while (position < bytes.size()) {
    const DWORD request = static_cast<DWORD>(
        std::min<std::size_t>(bytes.size() - position, std::numeric_limits<DWORD>::max()));
    DWORD received = 0;
    if (!ReadFile(file.get(), bytes.data() + position, request, &received, nullptr)) {
      return ReadResult{.error = CatalogStoreError::io_error,
                        .detail = windows_error("Reading the clip catalog", GetLastError())};
    }
    if (received == 0) {
      return ReadResult{.error = CatalogStoreError::io_error,
                        .detail = "Clip catalog ended before its reported file size."};
    }
    position += received;
  }
  return ReadResult{.bytes = std::move(bytes)};
}

[[nodiscard]] std::filesystem::path temporary_path_for(const std::filesystem::path& target) {
  std::wstring name = target.filename().wstring();
  name += L".tmp." + std::to_wstring(GetCurrentProcessId()) + L"." +
          std::to_wstring(temporary_sequence.fetch_add(1, std::memory_order_relaxed));
  return target.parent_path() / name;
}

[[nodiscard]] CatalogSaveResult write_atomic(const std::filesystem::path& target,
                                             const std::span<const std::byte> bytes) {
  std::error_code directory_error;
  std::filesystem::create_directories(target.parent_path(), directory_error);
  if (directory_error) {
    return CatalogSaveResult{
        .error = CatalogStoreError::io_error,
        .detail = "Could not create the clip catalog directory: " + directory_error.message()};
  }

  const std::filesystem::path temporary = temporary_path_for(target);
  {
    const ScopedHandle file(CreateFileW(temporary.c_str(), GENERIC_WRITE, FILE_SHARE_DELETE,
                                        nullptr, CREATE_NEW,
                                        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr));
    if (file.get() == INVALID_HANDLE_VALUE) {
      return CatalogSaveResult{
          .error = CatalogStoreError::io_error,
          .detail = windows_error("Creating the temporary clip catalog", GetLastError())};
    }

    std::size_t position = 0;
    while (position < bytes.size()) {
      const DWORD request = static_cast<DWORD>(
          std::min<std::size_t>(bytes.size() - position, std::numeric_limits<DWORD>::max()));
      DWORD written = 0;
      if (!WriteFile(file.get(), bytes.data() + position, request, &written, nullptr) ||
          written == 0) {
        const DWORD error = GetLastError();
        DeleteFileW(temporary.c_str());
        return CatalogSaveResult{.error = CatalogStoreError::io_error,
                                 .detail = windows_error("Writing the clip catalog", error)};
      }
      position += written;
    }
    if (!FlushFileBuffers(file.get())) {
      const DWORD error = GetLastError();
      DeleteFileW(temporary.c_str());
      return CatalogSaveResult{.error = CatalogStoreError::io_error,
                               .detail = windows_error("Flushing the clip catalog", error)};
    }
  }

  const DWORD target_attributes = GetFileAttributesW(target.c_str());
  bool replaced = false;
  DWORD replace_error = ERROR_SUCCESS;
  if (target_attributes != INVALID_FILE_ATTRIBUTES) {
    replaced = ReplaceFileW(target.c_str(), temporary.c_str(), nullptr, REPLACEFILE_WRITE_THROUGH,
                            nullptr, nullptr) != FALSE;
    replace_error = replaced ? ERROR_SUCCESS : GetLastError();
  } else {
    replaced = MoveFileExW(temporary.c_str(), target.c_str(), MOVEFILE_WRITE_THROUGH) != FALSE;
    replace_error = replaced ? ERROR_SUCCESS : GetLastError();
  }
  if (!replaced) {
    DeleteFileW(temporary.c_str());
    return CatalogSaveResult{
        .error = CatalogStoreError::atomic_replace_failed,
        .detail = windows_error("Atomically replacing the clip catalog", replace_error)};
  }
  return CatalogSaveResult{.saved = true};
}

[[nodiscard]] std::optional<std::filesystem::path> quarantine_catalog(
    const std::filesystem::path& catalog_path, std::string& error) {
  constexpr std::uint32_t maximum_attempts = 10'000;
  for (std::uint32_t suffix = 1; suffix <= maximum_attempts; ++suffix) {
    const std::filesystem::path candidate =
        catalog_path.parent_path() /
        (catalog_path.filename().wstring() + L".corrupt." + std::to_wstring(suffix));
    if (GetFileAttributesW(candidate.c_str()) != INVALID_FILE_ATTRIBUTES) {
      continue;
    }
    if (MoveFileExW(catalog_path.c_str(), candidate.c_str(), MOVEFILE_WRITE_THROUGH)) {
      return candidate;
    }
    const DWORD move_error = GetLastError();
    if (move_error != ERROR_ALREADY_EXISTS && move_error != ERROR_FILE_EXISTS) {
      error = windows_error("Quarantining the corrupt clip catalog", move_error);
      return std::nullopt;
    }
  }
  error = "Could not allocate a unique corrupt-catalog quarantine name.";
  return std::nullopt;
}

}  // namespace

bool CatalogLoadResult::succeeded() const {
  return snapshot.has_value() && error == CatalogStoreError::none;
}

CatalogStore::CatalogStore(std::filesystem::path catalog_path) : path_(std::move(catalog_path)) {}

const std::filesystem::path& CatalogStore::path() const {
  return path_;
}

CatalogSaveResult CatalogStore::save(const CatalogSnapshot& snapshot) const {
  if (!valid_store_path(path_)) {
    return CatalogSaveResult{.error = CatalogStoreError::invalid_path,
                             .detail = "Catalog path must be absolute and include a filename."};
  }
  const CatalogEncodeResult encoded = encode_catalog(snapshot);
  if (!encoded.succeeded()) {
    const CatalogStoreError error = encoded.error == CatalogCodecError::catalog_too_large
                                        ? CatalogStoreError::catalog_too_large
                                        : CatalogStoreError::validation_failed;
    return CatalogSaveResult{.error = error, .detail = encoded.detail};
  }
  return write_atomic(path_, encoded.bytes);
}

CatalogLoadResult CatalogStore::load_or_create() const {
  if (!valid_store_path(path_)) {
    return CatalogLoadResult{.error = CatalogStoreError::invalid_path,
                             .detail = "Catalog path must be absolute and include a filename."};
  }

  const ReadResult read = read_catalog_file(path_);
  if (read.missing) {
    const CatalogSnapshot empty;
    const CatalogSaveResult saved = save(empty);
    if (!saved.saved) {
      return CatalogLoadResult{.error = saved.error, .detail = saved.detail};
    }
    return CatalogLoadResult{.snapshot = empty, .state = CatalogLoadState::created_empty};
  }
  if (read.error != CatalogStoreError::none && read.error != CatalogStoreError::catalog_too_large) {
    return CatalogLoadResult{.error = read.error, .detail = read.detail};
  }

  CatalogDecodeResult decoded;
  if (read.error == CatalogStoreError::catalog_too_large) {
    decoded.error = CatalogCodecError::catalog_too_large;
    decoded.detail = read.detail;
  } else {
    decoded = decode_catalog(read.bytes);
  }
  if (decoded.succeeded()) {
    return CatalogLoadResult{.snapshot = std::move(decoded.snapshot),
                             .state = CatalogLoadState::loaded};
  }

  std::string quarantine_error;
  const auto quarantine = quarantine_catalog(path_, quarantine_error);
  if (!quarantine) {
    return CatalogLoadResult{.error = CatalogStoreError::quarantine_failed,
                             .detail = std::move(quarantine_error)};
  }
  const CatalogSnapshot empty;
  const CatalogSaveResult saved = save(empty);
  if (!saved.saved) {
    return CatalogLoadResult{
        .error = saved.error,
        .quarantine_path = quarantine,
        .detail = "Corrupt catalog was quarantined, but recovery failed: " + saved.detail};
  }
  return CatalogLoadResult{.snapshot = empty,
                           .state = CatalogLoadState::quarantined_corrupt,
                           .quarantine_path = quarantine,
                           .detail = "Corrupt catalog was quarantined: " + decoded.detail};
}

std::string_view to_string(const CatalogLoadState state) {
  switch (state) {
    case CatalogLoadState::loaded:
      return "loaded";
    case CatalogLoadState::created_empty:
      return "created empty";
    case CatalogLoadState::quarantined_corrupt:
      return "quarantined corrupt";
    default:
      return "unknown";
  }
}

std::string_view to_string(const CatalogStoreError error) {
  switch (error) {
    case CatalogStoreError::none:
      return "none";
    case CatalogStoreError::invalid_path:
      return "invalid path";
    case CatalogStoreError::validation_failed:
      return "validation failed";
    case CatalogStoreError::io_error:
      return "I/O error";
    case CatalogStoreError::catalog_too_large:
      return "catalog too large";
    case CatalogStoreError::quarantine_failed:
      return "quarantine failed";
    case CatalogStoreError::atomic_replace_failed:
      return "atomic replace failed";
    default:
      return "unknown";
  }
}

}  // namespace naddle::library
