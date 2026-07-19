#include <Windows.h>

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <naddle/storage/replay_manifest_store.hpp>
#include <string_view>

namespace {

int failures = 0;

void expect(const bool condition, const std::string_view name) {
  if (!condition) {
    std::cerr << "FAILED: " << name << '\n';
    ++failures;
  }
}

naddle::replay::ReplayManifest sample_manifest() {
  using namespace std::chrono_literals;
  return {
      .format_version = 1,
      .next_segment_id = 3,
      .last_segment_start = 2s,
      .last_segment_end = 4s,
      .segments =
          {
              {
                  .id = 1,
                  .path = L"buffer/segment-one.mkv",
                  .range = {.start = 0s, .end = 2s},
                  .byte_size = 1'000,
                  .state = naddle::replay::SegmentState::Ready,
              },
              {
                  .id = 2,
                  .path = L"buffer/segment-two.mkv",
                  .range = {.start = 2s, .end = 4s},
                  .byte_size = 2'000,
                  .state = naddle::replay::SegmentState::Ready,
              },
          },
  };
}

std::filesystem::path make_test_directory() {
  wchar_t buffer[MAX_PATH]{};
  const DWORD length = GetTempPathW(MAX_PATH, buffer);
  std::filesystem::path directory =
      length > 0 ? std::filesystem::path(buffer) : std::filesystem::current_path();
  directory /= L"naddle-manifest-tests-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
               std::to_wstring(GetTickCount64());
  std::filesystem::create_directories(directory);
  return directory;
}

}  // namespace

int main() {
  const auto original = sample_manifest();
  const auto encoded = naddle::storage::encode_replay_manifest(original);
  const auto decoded = naddle::storage::decode_replay_manifest(encoded);
  expect(decoded.error == naddle::storage::ManifestStoreError::none, "manifest decodes");
  expect(decoded.manifest.next_segment_id == original.next_segment_id, "next ID round trips");
  expect(decoded.manifest.segments.size() == 2, "segments round trip");
  expect(decoded.manifest.segments[1].path == original.segments[1].path, "path round trips");
  expect(decoded.manifest.segments[1].byte_size == 2'000, "byte size round trips");

  auto corrupted = encoded;
  corrupted[0] = std::byte{'X'};
  expect(naddle::storage::decode_replay_manifest(corrupted).error ==
             naddle::storage::ManifestStoreError::invalid_data,
         "bad signature rejected");
  expect(naddle::storage::decode_replay_manifest(
             std::span<const std::byte>(encoded).first(encoded.size() - 1))
                 .error == naddle::storage::ManifestStoreError::invalid_data,
         "truncated manifest rejected");

  const auto directory = make_test_directory();
  const auto path = directory / L"replay.manifest";
  expect(naddle::storage::save_replay_manifest_atomic(path, original) ==
             naddle::storage::ManifestStoreError::none,
         "first atomic save succeeds");
  const auto loaded = naddle::storage::load_replay_manifest(path);
  expect(loaded.error == naddle::storage::ManifestStoreError::none, "saved manifest loads");
  expect(loaded.manifest.segments.size() == 2, "loaded segment count");

  auto replacement = original;
  replacement.next_segment_id = 4;
  replacement.segments.pop_back();
  replacement.last_segment_start = std::chrono::seconds{0};
  replacement.last_segment_end = std::chrono::seconds{2};
  expect(naddle::storage::save_replay_manifest_atomic(path, replacement) ==
             naddle::storage::ManifestStoreError::none,
         "atomic replacement succeeds");
  const auto reloaded = naddle::storage::load_replay_manifest(path);
  expect(reloaded.error == naddle::storage::ManifestStoreError::none, "replacement manifest loads");
  expect(reloaded.manifest.next_segment_id == 4, "replacement data observed");
  expect(reloaded.manifest.segments.size() == 1, "old data replaced");

  std::error_code cleanup_error;
  std::filesystem::remove_all(directory, cleanup_error);

  if (failures == 0) {
    std::cout << "All Naddle replay manifest store tests passed.\n";
    return EXIT_SUCCESS;
  }
  return EXIT_FAILURE;
}
