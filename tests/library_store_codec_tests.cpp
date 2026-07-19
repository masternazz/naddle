#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <naddle/library/catalog_store.hpp>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace std::chrono_literals;

int failures = 0;

void expect_true(const bool condition, const std::string_view name) {
  if (!condition) {
    std::cerr << "FAILED: " << name << '\n';
    ++failures;
  }
}

template <typename Actual, typename Expected>
void expect_equal(const Actual& actual, const Expected& expected, const std::string_view name) {
  if (!(actual == expected)) {
    std::cerr << "FAILED: " << name << '\n';
    ++failures;
  }
}

[[nodiscard]] naddle::library::ClipRecord make_clip(const int number) {
  using namespace naddle::library;
  const auto id = ClipId::parse("00000000-0000-0000-0000-00000000000" + std::to_string(number));
  const Timestamp captured{std::chrono::seconds(number * 10)};
  return ClipRecord{
      .id = *id,
      .title = number == 1 ? "Victory \xCE\xA9" : "Second clip",
      .media_path = std::filesystem::path(std::u8string(u8"H:/Naddle/Clips/clip-\u03a9.mkv")),
      .media_size_bytes = static_cast<std::uint64_t>(number) * 12'345,
      .duration = 90s,
      .game_id = "arena.game",
      .game_name = "Arena Game",
      .captured_at = captured,
      .saved_at = captured + 90s,
      .last_modified_at = captured + 95s,
      .audio_tracks =
          {
              AudioTrackMetadata{.id = 1,
                                 .stream_index = 1,
                                 .role = AudioTrackRole::game,
                                 .name = "Game",
                                 .channel_count = 8,
                                 .sample_rate = 96'000},
              AudioTrackMetadata{.id = 2,
                                 .stream_index = 2,
                                 .role = AudioTrackRole::microphone,
                                 .name = "Microphone",
                                 .channel_count = 1,
                                 .sample_rate = 48'000,
                                 .isolated = true},
          },
      .tags = {"ranked", "team play"},
      .favorite = number == 1,
      .thumbnail_state = ThumbnailState::ready,
      .thumbnail_path = std::filesystem::path("H:/Naddle/Thumbs/clip.jpg"),
      .media_health = MediaHealth::available,
      .edits =
          NonDestructiveEdits{
              .revision = 3,
              .trim_in = 5s,
              .trim_out = 80s,
              .track_edits =
                  {
                      TrackEdit{.track_id = 1, .solo = true, .gain_db = -2.5},
                      TrackEdit{.track_id = 2, .muted = true, .gain_db = 1.25},
                  },
          },
  };
}

void write_u32(std::vector<std::byte>& bytes, const std::size_t offset, const std::uint32_t value) {
  for (std::size_t index = 0; index < 4; ++index) {
    bytes[offset + index] = static_cast<std::byte>((value >> (index * 8)) & 0xFF);
  }
}

[[nodiscard]] std::uint32_t read_u32(const std::vector<std::byte>& bytes,
                                     const std::size_t offset) {
  std::uint32_t value = 0;
  for (std::size_t index = 0; index < 4; ++index) {
    value |= static_cast<std::uint32_t>(std::to_integer<unsigned int>(bytes[offset + index]))
             << (index * 8);
  }
  return value;
}

[[nodiscard]] std::uint32_t crc32(const std::span<const std::byte> bytes) {
  std::uint32_t crc = 0xFFFFFFFFU;
  for (const std::byte byte : bytes) {
    crc ^= std::to_integer<std::uint8_t>(byte);
    for (int bit = 0; bit < 8; ++bit) {
      const std::uint32_t mask = 0U - (crc & 1U);
      crc = (crc >> 1) ^ (0xEDB88320U & mask);
    }
  }
  return ~crc;
}

void refresh_checksum(std::vector<std::byte>& bytes) {
  write_u32(bytes, 28, crc32(std::span(bytes).subspan(32)));
}

void full_model_round_trips_deterministically() {
  using namespace naddle::library;
  CatalogSnapshot unsorted{.revision = 7, .clips = {make_clip(2), make_clip(1)}};
  CatalogSnapshot sorted{.revision = 7, .clips = {make_clip(1), make_clip(2)}};
  const auto first = encode_catalog(unsorted);
  const auto second = encode_catalog(sorted);
  expect_true(first.succeeded() && second.succeeded(), "valid snapshots encode");
  expect_equal(first.bytes, second.bytes, "encoding canonicalizes clip order");

  const auto decoded = decode_catalog(first.bytes);
  expect_true(decoded.succeeded(), "catalog decodes");
  if (decoded.snapshot) {
    expect_equal(*decoded.snapshot, sorted, "every modeled field round trips");
    expect_equal(encode_catalog(*decoded.snapshot).bytes, first.bytes,
                 "decode then encode is byte deterministic");
  }
}

void invalid_snapshots_never_encode() {
  using namespace naddle::library;
  auto clip = make_clip(1);
  clip.title.clear();
  expect_equal(encode_catalog(CatalogSnapshot{.revision = 1, .clips = {clip}}).error,
               CatalogCodecError::invalid_snapshot, "invalid domain record rejected");

  clip = make_clip(1);
  clip.title = std::string("\xC0\xAF", 2);
  expect_equal(encode_catalog(CatalogSnapshot{.revision = 1, .clips = {clip}}).error,
               CatalogCodecError::invalid_utf8, "invalid UTF-8 rejected");

  clip = make_clip(1);
  clip.media_path =
      std::filesystem::path(std::wstring(L"H:\\Clips\\") + static_cast<wchar_t>(0xD800) + L".mkv");
  expect_equal(encode_catalog(CatalogSnapshot{.revision = 1, .clips = {clip}}).error,
               CatalogCodecError::invalid_utf8, "unpaired UTF-16 path surrogate rejected");

  clip = make_clip(1);
  expect_equal(encode_catalog(CatalogSnapshot{.revision = 1, .clips = {clip, clip}}).error,
               CatalogCodecError::invalid_snapshot, "duplicate ID snapshot rejected");
  expect_equal(encode_catalog(CatalogSnapshot{.revision = 0, .clips = {clip}}).error,
               CatalogCodecError::invalid_snapshot, "nonempty zero revision rejected");
}

void malformed_files_fail_strictly() {
  using namespace naddle::library;
  const auto encoded = encode_catalog(CatalogSnapshot{.revision = 1, .clips = {make_clip(1)}});
  expect_true(encoded.succeeded(), "malformed fixture encodes");
  if (!encoded.succeeded()) {
    return;
  }

  expect_equal(decode_catalog(std::span(encoded.bytes).first(8)).error,
               CatalogCodecError::truncated, "truncated header rejected");

  auto modified = encoded.bytes;
  modified[0] = std::byte{0};
  expect_equal(decode_catalog(modified).error, CatalogCodecError::bad_magic,
               "wrong magic rejected");

  modified = encoded.bytes;
  modified[4] = std::byte{2};
  expect_equal(decode_catalog(modified).error, CatalogCodecError::unsupported_version,
               "future version rejected");

  modified = encoded.bytes;
  modified.pop_back();
  expect_equal(decode_catalog(modified).error, CatalogCodecError::size_mismatch,
               "payload length mismatch rejected");

  modified = encoded.bytes;
  modified.back() ^= std::byte{1};
  expect_equal(decode_catalog(modified).error, CatalogCodecError::checksum_mismatch,
               "checksum detects payload corruption");

  modified = encoded.bytes;
  write_u32(modified, 32, 0x00100001U);
  refresh_checksum(modified);
  expect_equal(decode_catalog(modified).error, CatalogCodecError::invalid_record,
               "oversized record rejected before allocation");
}

void duplicate_ids_in_wire_data_are_rejected() {
  using namespace naddle::library;
  const auto encoded =
      encode_catalog(CatalogSnapshot{.revision = 2, .clips = {make_clip(1), make_clip(2)}});
  auto modified = encoded.bytes;
  const std::uint32_t first_record_size = read_u32(modified, 32);
  const std::size_t second_record = 32 + 4 + first_record_size;
  const std::size_t second_id_last_character = second_record + 4 + 4 + 35;
  modified[second_id_last_character] = std::byte{'1'};
  refresh_checksum(modified);
  expect_equal(decode_catalog(modified).error, CatalogCodecError::duplicate_clip_id,
               "duplicate wire ID rejected");
}

}  // namespace

int main() {
  full_model_round_trips_deterministically();
  invalid_snapshots_never_encode();
  malformed_files_fail_strictly();
  duplicate_ids_in_wire_data_are_rejected();

  if (failures == 0) {
    std::cout << "All Naddle library store codec tests passed.\n";
    return EXIT_SUCCESS;
  }
  std::cerr << failures << " library store codec test(s) failed.\n";
  return EXIT_FAILURE;
}
