#include <Windows.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <limits>
#include <naddle/storage/replay_manifest_store.hpp>
#include <string_view>
#include <type_traits>

namespace naddle::storage {
namespace {

constexpr std::array<std::byte, 8> kMagic = {
    std::byte{'N'}, std::byte{'A'}, std::byte{'D'}, std::byte{'R'},
    std::byte{'E'}, std::byte{'P'}, std::byte{'0'}, std::byte{'1'},
};
constexpr std::size_t kMaximumManifestBytes = 64 * 1024 * 1024;
constexpr std::uint32_t kMaximumSegments = 1'000'000;
constexpr std::uint32_t kMaximumPathBytes = 32 * 1024;

template <typename Value>
  requires(std::is_unsigned_v<Value>)
void append_unsigned(std::vector<std::byte>& output, const Value value) {
  for (std::size_t index = 0; index < sizeof(Value); ++index) {
    output.push_back(std::byte{static_cast<unsigned char>(value >> (index * 8))});
  }
}

void append_signed(std::vector<std::byte>& output, const std::int64_t value) {
  append_unsigned(output, std::bit_cast<std::uint64_t>(value));
}

class ByteReader final {
 public:
  explicit ByteReader(const std::span<const std::byte> bytes) : bytes_(bytes) {}

  template <typename Value>
    requires(std::is_unsigned_v<Value>)
  [[nodiscard]] bool read_unsigned(Value& value) {
    if (remaining() < sizeof(Value)) {
      return false;
    }
    value = 0;
    for (std::size_t index = 0; index < sizeof(Value); ++index) {
      value |= static_cast<Value>(std::to_integer<unsigned char>(bytes_[position_ + index]))
               << (index * 8);
    }
    position_ += sizeof(Value);
    return true;
  }

  [[nodiscard]] bool read_signed(std::int64_t& value) {
    std::uint64_t encoded = 0;
    if (!read_unsigned(encoded)) {
      return false;
    }
    value = std::bit_cast<std::int64_t>(encoded);
    return true;
  }

  [[nodiscard]] bool read_bytes(const std::size_t count, std::span<const std::byte>& output) {
    if (remaining() < count) {
      return false;
    }
    output = bytes_.subspan(position_, count);
    position_ += count;
    return true;
  }

  [[nodiscard]] std::size_t remaining() const {
    return bytes_.size() - position_;
  }

 private:
  std::span<const std::byte> bytes_;
  std::size_t position_{};
};

[[nodiscard]] std::uint8_t encode_state(const replay::SegmentState state) {
  switch (state) {
    case replay::SegmentState::Writing:
      return 0;
    case replay::SegmentState::Ready:
      return 1;
    case replay::SegmentState::PendingDeletion:
      return 2;
  }
  return std::numeric_limits<std::uint8_t>::max();
}

[[nodiscard]] bool decode_state(const std::uint8_t encoded, replay::SegmentState& state) {
  switch (encoded) {
    case 0:
      state = replay::SegmentState::Writing;
      return true;
    case 1:
      state = replay::SegmentState::Ready;
      return true;
    case 2:
      state = replay::SegmentState::PendingDeletion;
      return true;
    default:
      return false;
  }
}

[[nodiscard]] ManifestDecodeResult invalid(std::string detail) {
  return {
      .error = ManifestStoreError::invalid_data,
      .detail = std::move(detail),
  };
}

[[nodiscard]] std::filesystem::path temporary_path_for(const std::filesystem::path& target) {
  std::wstring suffix = L".tmp." + std::to_wstring(GetCurrentProcessId()) + L"." +
                        std::to_wstring(GetCurrentThreadId()) + L"." +
                        std::to_wstring(GetTickCount64());
  auto temporary = target;
  temporary += suffix;
  return temporary;
}

[[nodiscard]] ManifestStoreError write_file(const std::filesystem::path& path,
                                            const std::span<const std::byte> bytes) {
  const HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                  FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_WRITE_THROUGH, nullptr);
  if (file == INVALID_HANDLE_VALUE) {
    return ManifestStoreError::input_output;
  }

  std::size_t written_total = 0;
  bool succeeded = true;
  while (written_total < bytes.size()) {
    const std::size_t remaining = bytes.size() - written_total;
    const DWORD request =
        static_cast<DWORD>(std::min<std::size_t>(remaining, std::numeric_limits<DWORD>::max()));
    DWORD written = 0;
    if (!WriteFile(file, bytes.data() + written_total, request, &written, nullptr) ||
        written == 0) {
      succeeded = false;
      break;
    }
    written_total += written;
  }

  if (succeeded) {
    succeeded = FlushFileBuffers(file) != FALSE;
  }
  if (!CloseHandle(file)) {
    succeeded = false;
  }
  return succeeded ? ManifestStoreError::none : ManifestStoreError::input_output;
}

}  // namespace

std::vector<std::byte> encode_replay_manifest(const replay::ReplayManifest& manifest) {
  std::vector<std::byte> output;
  output.reserve(64 + manifest.segments.size() * 96);
  output.insert(output.end(), kMagic.begin(), kMagic.end());
  append_unsigned(output, manifest.format_version);
  append_unsigned(output, manifest.next_segment_id);

  std::uint8_t flags = 0;
  if (manifest.last_segment_start.has_value()) {
    flags |= 0x01;
  }
  if (manifest.last_segment_end.has_value()) {
    flags |= 0x02;
  }
  append_unsigned(output, flags);
  if (manifest.last_segment_start.has_value()) {
    append_signed(output, manifest.last_segment_start->count());
  }
  if (manifest.last_segment_end.has_value()) {
    append_signed(output, manifest.last_segment_end->count());
  }

  append_unsigned(output, static_cast<std::uint32_t>(manifest.segments.size()));
  for (const auto& segment : manifest.segments) {
    append_unsigned(output, segment.id);
    append_unsigned(output, encode_state(segment.state));
    append_signed(output, segment.range.start.count());
    append_signed(output, segment.range.end.count());
    append_unsigned(output, segment.byte_size);

    const std::u8string utf8_path = segment.path.generic_u8string();
    append_unsigned(output, static_cast<std::uint32_t>(utf8_path.size()));
    for (const char8_t character : utf8_path) {
      output.push_back(std::byte{static_cast<unsigned char>(character)});
    }
  }
  return output;
}

ManifestDecodeResult decode_replay_manifest(const std::span<const std::byte> bytes) {
  if (bytes.size() > kMaximumManifestBytes) {
    return {.error = ManifestStoreError::too_large, .detail = "Manifest exceeds 64 MiB."};
  }

  ByteReader reader(bytes);
  std::span<const std::byte> magic;
  if (!reader.read_bytes(kMagic.size(), magic) || !std::ranges::equal(magic, kMagic)) {
    return invalid("Manifest signature is invalid.");
  }

  replay::ReplayManifest manifest;
  std::uint8_t flags = 0;
  if (!reader.read_unsigned(manifest.format_version) ||
      !reader.read_unsigned(manifest.next_segment_id) || !reader.read_unsigned(flags) ||
      (flags & ~0x03) != 0) {
    return invalid("Manifest header is truncated or invalid.");
  }

  std::int64_t timestamp = 0;
  if ((flags & 0x01) != 0) {
    if (!reader.read_signed(timestamp)) {
      return invalid("Manifest start watermark is truncated.");
    }
    manifest.last_segment_start = replay::MonotonicTime{timestamp};
  }
  if ((flags & 0x02) != 0) {
    if (!reader.read_signed(timestamp)) {
      return invalid("Manifest end watermark is truncated.");
    }
    manifest.last_segment_end = replay::MonotonicTime{timestamp};
  }

  std::uint32_t segment_count = 0;
  if (!reader.read_unsigned(segment_count) || segment_count > kMaximumSegments) {
    return invalid("Manifest segment count is invalid.");
  }
  manifest.segments.reserve(segment_count);

  for (std::uint32_t index = 0; index < segment_count; ++index) {
    replay::SegmentMetadata segment;
    std::uint8_t state = 0;
    std::int64_t start = 0;
    std::int64_t end = 0;
    std::uint32_t path_length = 0;

    if (!reader.read_unsigned(segment.id) || !reader.read_unsigned(state) ||
        !reader.read_signed(start) || !reader.read_signed(end) ||
        !reader.read_unsigned(segment.byte_size) || !reader.read_unsigned(path_length) ||
        path_length > kMaximumPathBytes) {
      return invalid("Manifest segment record is truncated or invalid.");
    }
    if (!decode_state(state, segment.state)) {
      return invalid("Manifest contains an unknown segment state.");
    }

    std::span<const std::byte> path_bytes;
    if (!reader.read_bytes(path_length, path_bytes)) {
      return invalid("Manifest segment path is truncated.");
    }
    std::u8string path;
    path.reserve(path_length);
    for (const std::byte value : path_bytes) {
      path.push_back(static_cast<char8_t>(std::to_integer<unsigned char>(value)));
    }

    segment.path = std::filesystem::path(path);
    segment.range = {
        .start = replay::MonotonicTime{start},
        .end = replay::MonotonicTime{end},
    };
    manifest.segments.push_back(std::move(segment));
  }

  if (reader.remaining() != 0) {
    return invalid("Manifest contains unexpected trailing data.");
  }

  replay::ReplayBuffer validator;
  if (validator.restore_manifest(manifest) != replay::ReplayError::None) {
    return invalid("Manifest violates replay-buffer invariants.");
  }

  return {
      .error = ManifestStoreError::none,
      .manifest = std::move(manifest),
  };
}

ManifestStoreError save_replay_manifest_atomic(const std::filesystem::path& path,
                                               const replay::ReplayManifest& manifest) {
  if (path.empty()) {
    return ManifestStoreError::input_output;
  }
  if (manifest.segments.size() > kMaximumSegments) {
    return ManifestStoreError::too_large;
  }
  for (const auto& segment : manifest.segments) {
    if (segment.path.generic_u8string().size() > kMaximumPathBytes) {
      return ManifestStoreError::too_large;
    }
  }
  replay::ReplayBuffer validator;
  if (validator.restore_manifest(manifest) != replay::ReplayError::None) {
    return ManifestStoreError::invalid_data;
  }

  const auto bytes = encode_replay_manifest(manifest);
  if (bytes.size() > kMaximumManifestBytes) {
    return ManifestStoreError::too_large;
  }

  const auto temporary = temporary_path_for(path);
  const ManifestStoreError write_result = write_file(temporary, bytes);
  if (write_result != ManifestStoreError::none) {
    DeleteFileW(temporary.c_str());
    return write_result;
  }

  const DWORD attributes = GetFileAttributesW(path.c_str());
  const bool target_exists = attributes != INVALID_FILE_ATTRIBUTES;
  const BOOL replaced = target_exists
                            ? ReplaceFileW(path.c_str(), temporary.c_str(), nullptr,
                                           REPLACEFILE_WRITE_THROUGH, nullptr, nullptr)
                            : MoveFileExW(temporary.c_str(), path.c_str(),
                                          MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
  if (!replaced) {
    DeleteFileW(temporary.c_str());
    return ManifestStoreError::input_output;
  }
  return ManifestStoreError::none;
}

ManifestDecodeResult load_replay_manifest(const std::filesystem::path& path) {
  const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                  OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) {
    return {
        .error = GetLastError() == ERROR_FILE_NOT_FOUND ? ManifestStoreError::not_found
                                                        : ManifestStoreError::input_output,
        .detail = "Manifest file could not be opened.",
    };
  }

  LARGE_INTEGER size{};
  if (!GetFileSizeEx(file, &size) || size.QuadPart < 0 ||
      size.QuadPart > static_cast<LONGLONG>(kMaximumManifestBytes)) {
    CloseHandle(file);
    return {
        .error = size.QuadPart > static_cast<LONGLONG>(kMaximumManifestBytes)
                     ? ManifestStoreError::too_large
                     : ManifestStoreError::input_output,
        .detail = "Manifest size is unavailable or exceeds the limit.",
    };
  }

  std::vector<std::byte> bytes(static_cast<std::size_t>(size.QuadPart));
  std::size_t read_total = 0;
  bool succeeded = true;
  while (read_total < bytes.size()) {
    const DWORD request = static_cast<DWORD>(
        std::min<std::size_t>(bytes.size() - read_total, std::numeric_limits<DWORD>::max()));
    DWORD read = 0;
    if (!ReadFile(file, bytes.data() + read_total, request, &read, nullptr) || read == 0) {
      succeeded = false;
      break;
    }
    read_total += read;
  }
  if (!CloseHandle(file)) {
    succeeded = false;
  }
  if (!succeeded) {
    return {
        .error = ManifestStoreError::input_output,
        .detail = "Manifest file could not be read completely.",
    };
  }
  return decode_replay_manifest(bytes);
}

}  // namespace naddle::storage
