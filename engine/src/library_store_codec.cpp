#include <algorithm>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <naddle/library/catalog_store.hpp>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace naddle::library {
namespace {

constexpr std::uint32_t catalog_magic = 0x4344414E;  // "NADC" little-endian.
constexpr std::uint16_t catalog_header_size = 32;
constexpr std::size_t maximum_record_size = 1U * 1024U * 1024U;
constexpr std::size_t maximum_text_size = 4'096;
constexpr std::size_t maximum_audio_tracks = 64;
constexpr std::size_t maximum_track_edits = 64;

[[nodiscard]] bool valid_utf8(const std::string_view text) {
  std::size_t index = 0;
  while (index < text.size()) {
    const auto first = static_cast<unsigned char>(text[index]);
    if (first <= 0x7F) {
      if (first == 0) {
        return false;
      }
      ++index;
      continue;
    }

    std::size_t continuation_count = 0;
    std::uint32_t code_point = 0;
    if (first >= 0xC2 && first <= 0xDF) {
      continuation_count = 1;
      code_point = first & 0x1F;
    } else if (first >= 0xE0 && first <= 0xEF) {
      continuation_count = 2;
      code_point = first & 0x0F;
    } else if (first >= 0xF0 && first <= 0xF4) {
      continuation_count = 3;
      code_point = first & 0x07;
    } else {
      return false;
    }
    if (index + continuation_count >= text.size()) {
      return false;
    }
    for (std::size_t offset = 1; offset <= continuation_count; ++offset) {
      const auto continuation = static_cast<unsigned char>(text[index + offset]);
      if ((continuation & 0xC0) != 0x80) {
        return false;
      }
      code_point = (code_point << 6) | (continuation & 0x3F);
    }
    if ((continuation_count == 2 && code_point < 0x800) ||
        (continuation_count == 3 && code_point < 0x10000) || code_point > 0x10FFFF ||
        (code_point >= 0xD800 && code_point <= 0xDFFF)) {
      return false;
    }
    index += continuation_count + 1;
  }
  return true;
}

void append_utf8(std::string& output, const std::uint32_t code_point) {
  if (code_point <= 0x7F) {
    output.push_back(static_cast<char>(code_point));
  } else if (code_point <= 0x7FF) {
    output.push_back(static_cast<char>(0xC0 | (code_point >> 6)));
    output.push_back(static_cast<char>(0x80 | (code_point & 0x3F)));
  } else if (code_point <= 0xFFFF) {
    output.push_back(static_cast<char>(0xE0 | (code_point >> 12)));
    output.push_back(static_cast<char>(0x80 | ((code_point >> 6) & 0x3F)));
    output.push_back(static_cast<char>(0x80 | (code_point & 0x3F)));
  } else {
    output.push_back(static_cast<char>(0xF0 | (code_point >> 18)));
    output.push_back(static_cast<char>(0x80 | ((code_point >> 12) & 0x3F)));
    output.push_back(static_cast<char>(0x80 | ((code_point >> 6) & 0x3F)));
    output.push_back(static_cast<char>(0x80 | (code_point & 0x3F)));
  }
}

[[nodiscard]] std::optional<std::string> path_to_utf8(const std::filesystem::path& path) {
  static_assert(sizeof(wchar_t) == 2, "Naddle's catalog path codec currently targets Windows.");
  const std::wstring& native = path.native();
  std::string encoded;
  encoded.reserve(native.size());
  for (std::size_t index = 0; index < native.size(); ++index) {
    const auto first = static_cast<std::uint32_t>(native[index]);
    if (first >= 0xD800 && first <= 0xDBFF) {
      if (index + 1 >= native.size()) {
        return std::nullopt;
      }
      const auto second = static_cast<std::uint32_t>(native[++index]);
      if (second < 0xDC00 || second > 0xDFFF) {
        return std::nullopt;
      }
      append_utf8(encoded, 0x10000 + ((first - 0xD800) << 10) + (second - 0xDC00));
    } else if (first >= 0xDC00 && first <= 0xDFFF) {
      return std::nullopt;
    } else {
      append_utf8(encoded, first);
    }
  }
  return encoded;
}

[[nodiscard]] std::filesystem::path utf8_to_path(const std::string_view text) {
  static_assert(sizeof(wchar_t) == 2, "Naddle's catalog path codec currently targets Windows.");
  std::wstring native;
  native.reserve(text.size());
  std::size_t index = 0;
  while (index < text.size()) {
    const auto first = static_cast<unsigned char>(text[index++]);
    std::uint32_t code_point = first;
    std::size_t continuation_count = 0;
    if (first >= 0xC2 && first <= 0xDF) {
      code_point = first & 0x1F;
      continuation_count = 1;
    } else if (first >= 0xE0 && first <= 0xEF) {
      code_point = first & 0x0F;
      continuation_count = 2;
    } else if (first >= 0xF0) {
      code_point = first & 0x07;
      continuation_count = 3;
    }
    for (std::size_t offset = 0; offset < continuation_count; ++offset) {
      code_point = (code_point << 6) | (static_cast<unsigned char>(text[index++]) & 0x3F);
    }
    if (code_point <= 0xFFFF) {
      native.push_back(static_cast<wchar_t>(code_point));
    } else {
      code_point -= 0x10000;
      native.push_back(static_cast<wchar_t>(0xD800 + (code_point >> 10)));
      native.push_back(static_cast<wchar_t>(0xDC00 + (code_point & 0x3FF)));
    }
  }
  return std::filesystem::path(native);
}

class Writer final {
 public:
  template <typename Integer>
  void integer(const Integer value) {
    static_assert(std::is_unsigned_v<Integer>);
    for (std::size_t index = 0; index < sizeof(Integer); ++index) {
      bytes_.push_back(static_cast<std::byte>((value >> (index * 8)) & 0xFF));
    }
  }

  void signed_integer(const std::int64_t value) {
    integer(std::bit_cast<std::uint64_t>(value));
  }

  [[nodiscard]] bool text(const std::string_view value, const std::size_t maximum,
                          std::string& error) {
    if (value.size() > maximum || value.size() > std::numeric_limits<std::uint32_t>::max()) {
      error = "Text field exceeds its encoded size limit.";
      return false;
    }
    if (!valid_utf8(value)) {
      error = "Text field is not strict UTF-8 or contains a null byte.";
      return false;
    }
    integer(static_cast<std::uint32_t>(value.size()));
    for (const char character : value) {
      bytes_.push_back(static_cast<std::byte>(character));
    }
    return true;
  }

  void append(const std::span<const std::byte> bytes) {
    bytes_.insert(bytes_.end(), bytes.begin(), bytes.end());
  }

  [[nodiscard]] const std::vector<std::byte>& bytes() const {
    return bytes_;
  }
  [[nodiscard]] std::vector<std::byte> take() {
    return std::move(bytes_);
  }

 private:
  std::vector<std::byte> bytes_;
};

class Reader final {
 public:
  explicit Reader(const std::span<const std::byte> bytes) : bytes_(bytes) {}

  template <typename Integer>
  [[nodiscard]] bool integer(Integer& value) {
    static_assert(std::is_unsigned_v<Integer>);
    if (remaining() < sizeof(Integer)) {
      detail_ = "Record ended inside an integer field.";
      return false;
    }
    value = 0;
    for (std::size_t index = 0; index < sizeof(Integer); ++index) {
      value |= static_cast<Integer>(std::to_integer<unsigned int>(bytes_[position_ + index]))
               << (index * 8);
    }
    position_ += sizeof(Integer);
    return true;
  }

  [[nodiscard]] bool signed_integer(std::int64_t& value) {
    std::uint64_t bits = 0;
    if (!integer(bits)) {
      return false;
    }
    value = std::bit_cast<std::int64_t>(bits);
    return true;
  }

  [[nodiscard]] bool text(std::string& value, const std::size_t maximum) {
    std::uint32_t size = 0;
    if (!integer(size)) {
      return false;
    }
    if (size > maximum) {
      detail_ = "Encoded text exceeds its field limit.";
      return false;
    }
    if (remaining() < size) {
      detail_ = "Record ended inside a text field.";
      return false;
    }
    value.clear();
    value.reserve(size);
    for (std::size_t index = 0; index < size; ++index) {
      value.push_back(static_cast<char>(std::to_integer<unsigned char>(bytes_[position_ + index])));
    }
    position_ += size;
    if (!valid_utf8(value)) {
      utf8_error_ = true;
      detail_ = "Encoded text is not strict UTF-8 or contains a null byte.";
      return false;
    }
    return true;
  }

  [[nodiscard]] std::optional<std::span<const std::byte>> block(const std::size_t size) {
    if (remaining() < size) {
      detail_ = "Encoded block exceeds the remaining record bytes.";
      return std::nullopt;
    }
    const auto result = bytes_.subspan(position_, size);
    position_ += size;
    return result;
  }

  [[nodiscard]] std::size_t remaining() const {
    return bytes_.size() - position_;
  }
  [[nodiscard]] bool done() const {
    return position_ == bytes_.size();
  }
  [[nodiscard]] bool utf8_error() const {
    return utf8_error_;
  }
  [[nodiscard]] const std::string& detail() const {
    return detail_;
  }

 private:
  std::span<const std::byte> bytes_;
  std::size_t position_{};
  bool utf8_error_{};
  std::string detail_;
};

[[nodiscard]] std::uint32_t checksum(const std::span<const std::byte> bytes) {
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

[[nodiscard]] std::optional<std::vector<std::byte>> encode_record(const ClipRecord& clip,
                                                                  std::string& error) {
  Writer output;
  const auto media_path = path_to_utf8(clip.media_path);
  if (!media_path) {
    error = "Media path is not valid UTF-16 and cannot be encoded as UTF-8.";
    return std::nullopt;
  }
  if (!output.text(clip.id.value(), 36, error) ||
      !output.text(clip.title, maximum_text_size, error) ||
      !output.text(*media_path, maximum_text_size, error)) {
    return std::nullopt;
  }
  output.integer(clip.media_size_bytes);
  output.integer(static_cast<std::uint64_t>(clip.duration.count()));
  if (!output.text(clip.game_id, maximum_text_size, error) ||
      !output.text(clip.game_name, maximum_text_size, error)) {
    return std::nullopt;
  }
  output.signed_integer(clip.captured_at.time_since_epoch().count());
  output.signed_integer(clip.saved_at.time_since_epoch().count());
  output.signed_integer(clip.last_modified_at.time_since_epoch().count());

  if (clip.audio_tracks.size() > maximum_audio_tracks) {
    error = "Clip exceeds the 64 audio-track catalog limit.";
    return std::nullopt;
  }
  output.integer(static_cast<std::uint32_t>(clip.audio_tracks.size()));
  for (const auto& track : clip.audio_tracks) {
    output.integer(track.id);
    output.integer(track.stream_index);
    output.integer(static_cast<std::uint8_t>(track.role));
    output.integer(static_cast<std::uint8_t>(track.isolated ? 1 : 0));
    output.integer(track.channel_count);
    output.integer(track.sample_rate);
    if (!output.text(track.name, maximum_text_size, error)) {
      return std::nullopt;
    }
  }

  output.integer(static_cast<std::uint32_t>(clip.tags.size()));
  for (const auto& tag : clip.tags) {
    if (!output.text(tag, maximum_text_size, error)) {
      return std::nullopt;
    }
  }
  output.integer(static_cast<std::uint8_t>(clip.favorite ? 1 : 0));
  output.integer(static_cast<std::uint8_t>(clip.thumbnail_state));
  output.integer(static_cast<std::uint8_t>(clip.thumbnail_path ? 1 : 0));
  output.integer(static_cast<std::uint8_t>(clip.media_health));
  if (clip.thumbnail_path) {
    const auto thumbnail_path = path_to_utf8(*clip.thumbnail_path);
    if (!thumbnail_path || !output.text(*thumbnail_path, maximum_text_size, error)) {
      if (error.empty()) {
        error = "Thumbnail path is not valid UTF-16 and cannot be encoded as UTF-8.";
      }
      return std::nullopt;
    }
  }

  output.integer(clip.edits.revision);
  output.integer(static_cast<std::uint64_t>(clip.edits.trim_in.count()));
  output.integer(static_cast<std::uint64_t>(clip.edits.trim_out.count()));
  if (clip.edits.track_edits.size() > maximum_track_edits) {
    error = "Clip exceeds the 64 track-edit catalog limit.";
    return std::nullopt;
  }
  output.integer(static_cast<std::uint32_t>(clip.edits.track_edits.size()));
  for (const auto& edit : clip.edits.track_edits) {
    output.integer(edit.track_id);
    output.integer(static_cast<std::uint8_t>(edit.muted ? 1 : 0));
    output.integer(static_cast<std::uint8_t>(edit.solo ? 1 : 0));
    output.integer(std::uint16_t{0});
    output.integer(std::bit_cast<std::uint64_t>(edit.gain_db));
  }
  if (output.bytes().size() > maximum_record_size) {
    error = "Encoded clip record exceeds one MiB.";
    return std::nullopt;
  }
  return output.take();
}

struct DecodeRecordResult {
  std::optional<ClipRecord> clip;
  CatalogCodecError error{CatalogCodecError::invalid_record};
  std::string detail;
};

[[nodiscard]] DecodeRecordResult decode_record(const std::span<const std::byte> bytes) {
  Reader input(bytes);
  std::string id_text;
  std::string title;
  std::string media_path;
  std::uint64_t media_size = 0;
  std::uint64_t duration = 0;
  std::string game_id;
  std::string game_name;
  std::int64_t captured_at = 0;
  std::int64_t saved_at = 0;
  std::int64_t modified_at = 0;
  if (!input.text(id_text, 36) || !input.text(title, maximum_text_size) ||
      !input.text(media_path, maximum_text_size) || !input.integer(media_size) ||
      !input.integer(duration) || !input.text(game_id, maximum_text_size) ||
      !input.text(game_name, maximum_text_size) || !input.signed_integer(captured_at) ||
      !input.signed_integer(saved_at) || !input.signed_integer(modified_at)) {
    return DecodeRecordResult{.error = input.utf8_error() ? CatalogCodecError::invalid_utf8
                                                          : CatalogCodecError::invalid_record,
                              .detail = input.detail()};
  }
  const auto id = ClipId::parse(id_text);
  if (!id || duration > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
    return DecodeRecordResult{.detail = "Clip ID or duration is invalid."};
  }

  std::uint32_t track_count = 0;
  if (!input.integer(track_count) || track_count > maximum_audio_tracks) {
    return DecodeRecordResult{.detail = "Audio-track count exceeds its limit."};
  }
  std::vector<AudioTrackMetadata> tracks;
  tracks.reserve(track_count);
  for (std::uint32_t index = 0; index < track_count; ++index) {
    std::uint32_t track_id = 0;
    std::uint32_t stream_index = 0;
    std::uint8_t role = 0;
    std::uint8_t isolated = 0;
    std::uint16_t channels = 0;
    std::uint32_t sample_rate = 0;
    std::string name;
    if (!input.integer(track_id) || !input.integer(stream_index) || !input.integer(role) ||
        !input.integer(isolated) || !input.integer(channels) || !input.integer(sample_rate) ||
        !input.text(name, maximum_text_size) ||
        role > static_cast<std::uint8_t>(AudioTrackRole::unknown) || isolated > 1) {
      return DecodeRecordResult{
          .error = input.utf8_error() ? CatalogCodecError::invalid_utf8
                                      : CatalogCodecError::invalid_record,
          .detail = input.detail().empty() ? "Audio track is invalid." : input.detail()};
    }
    tracks.push_back(AudioTrackMetadata{
        .id = track_id,
        .stream_index = stream_index,
        .role = static_cast<AudioTrackRole>(role),
        .name = std::move(name),
        .channel_count = channels,
        .sample_rate = sample_rate,
        .isolated = isolated != 0,
    });
  }

  std::uint32_t tag_count = 0;
  if (!input.integer(tag_count) || tag_count > 32) {
    return DecodeRecordResult{.detail = "Tag count exceeds its limit."};
  }
  std::vector<std::string> tags;
  tags.reserve(tag_count);
  for (std::uint32_t index = 0; index < tag_count; ++index) {
    std::string tag;
    if (!input.text(tag, maximum_text_size)) {
      return DecodeRecordResult{.error = input.utf8_error() ? CatalogCodecError::invalid_utf8
                                                            : CatalogCodecError::invalid_record,
                                .detail = input.detail()};
    }
    tags.push_back(std::move(tag));
  }

  std::uint8_t favorite = 0;
  std::uint8_t thumbnail_state = 0;
  std::uint8_t has_thumbnail_path = 0;
  std::uint8_t media_health = 0;
  if (!input.integer(favorite) || !input.integer(thumbnail_state) ||
      !input.integer(has_thumbnail_path) || !input.integer(media_health) || favorite > 1 ||
      has_thumbnail_path > 1 ||
      thumbnail_state > static_cast<std::uint8_t>(ThumbnailState::failed) ||
      media_health > static_cast<std::uint8_t>(MediaHealth::corrupt)) {
    return DecodeRecordResult{.detail = "Clip state flags are invalid."};
  }
  std::optional<std::filesystem::path> thumbnail_path;
  if (has_thumbnail_path != 0) {
    std::string encoded_path;
    if (!input.text(encoded_path, maximum_text_size)) {
      return DecodeRecordResult{.error = input.utf8_error() ? CatalogCodecError::invalid_utf8
                                                            : CatalogCodecError::invalid_record,
                                .detail = input.detail()};
    }
    thumbnail_path = utf8_to_path(encoded_path);
  }

  std::uint64_t edit_revision = 0;
  std::uint64_t trim_in = 0;
  std::uint64_t trim_out = 0;
  std::uint32_t edit_count = 0;
  if (!input.integer(edit_revision) || !input.integer(trim_in) || !input.integer(trim_out) ||
      !input.integer(edit_count) || edit_count > maximum_track_edits ||
      trim_in > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) ||
      trim_out > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
    return DecodeRecordResult{.detail = "Non-destructive edit header is invalid."};
  }
  std::vector<TrackEdit> track_edits;
  track_edits.reserve(edit_count);
  for (std::uint32_t index = 0; index < edit_count; ++index) {
    std::uint32_t track_id = 0;
    std::uint8_t muted = 0;
    std::uint8_t solo = 0;
    std::uint16_t reserved = 0;
    std::uint64_t gain_bits = 0;
    if (!input.integer(track_id) || !input.integer(muted) || !input.integer(solo) ||
        !input.integer(reserved) || !input.integer(gain_bits) || muted > 1 || solo > 1 ||
        reserved != 0) {
      return DecodeRecordResult{.detail = "Track edit is invalid."};
    }
    track_edits.push_back(TrackEdit{
        .track_id = track_id,
        .muted = muted != 0,
        .solo = solo != 0,
        .gain_db = std::bit_cast<double>(gain_bits),
    });
  }
  if (!input.done()) {
    return DecodeRecordResult{.detail = "Clip record contains trailing bytes."};
  }

  ClipRecord clip{
      .id = *id,
      .title = std::move(title),
      .media_path = utf8_to_path(media_path),
      .media_size_bytes = media_size,
      .duration = std::chrono::milliseconds(static_cast<std::int64_t>(duration)),
      .game_id = std::move(game_id),
      .game_name = std::move(game_name),
      .captured_at = Timestamp(std::chrono::milliseconds(captured_at)),
      .saved_at = Timestamp(std::chrono::milliseconds(saved_at)),
      .last_modified_at = Timestamp(std::chrono::milliseconds(modified_at)),
      .audio_tracks = std::move(tracks),
      .tags = std::move(tags),
      .favorite = favorite != 0,
      .thumbnail_state = static_cast<ThumbnailState>(thumbnail_state),
      .thumbnail_path = std::move(thumbnail_path),
      .media_health = static_cast<MediaHealth>(media_health),
      .edits =
          NonDestructiveEdits{
              .revision = edit_revision,
              .trim_in = std::chrono::milliseconds(static_cast<std::int64_t>(trim_in)),
              .trim_out = std::chrono::milliseconds(static_cast<std::int64_t>(trim_out)),
              .track_edits = std::move(track_edits),
          },
  };
  const auto issues = validate_clip(clip);
  if (!issues.empty()) {
    return DecodeRecordResult{.detail = "Decoded clip failed domain validation: " +
                                        issues.front().message};
  }
  return DecodeRecordResult{.clip = std::move(clip), .error = CatalogCodecError::none};
}

}  // namespace

bool CatalogEncodeResult::succeeded() const {
  return error == CatalogCodecError::none;
}

bool CatalogDecodeResult::succeeded() const {
  return snapshot.has_value() && error == CatalogCodecError::none;
}

CatalogEncodeResult encode_catalog(const CatalogSnapshot& snapshot) {
  if (snapshot.clips.size() > maximum_catalog_clips) {
    return CatalogEncodeResult{.error = CatalogCodecError::catalog_too_large,
                               .detail = "Catalog exceeds the clip-count limit."};
  }
  const auto validation = validate_catalog_snapshot(snapshot);
  if (!validation.empty()) {
    return CatalogEncodeResult{.error = CatalogCodecError::invalid_snapshot,
                               .detail = validation.front().message};
  }

  std::vector<ClipRecord> sorted_clips = snapshot.clips;
  std::ranges::sort(sorted_clips, {}, &ClipRecord::id);
  Writer payload;
  for (const auto& clip : sorted_clips) {
    std::string record_error;
    std::optional<std::vector<std::byte>> record;
    try {
      record = encode_record(clip, record_error);
    } catch (const std::filesystem::filesystem_error&) {
      return CatalogEncodeResult{.error = CatalogCodecError::invalid_utf8,
                                 .detail = "A catalog path could not be converted to UTF-8."};
    }
    if (!record) {
      const CatalogCodecError error = record_error.find("UTF-8") != std::string::npos
                                          ? CatalogCodecError::invalid_utf8
                                          : CatalogCodecError::invalid_record;
      return CatalogEncodeResult{.error = error, .detail = std::move(record_error)};
    }
    payload.integer(static_cast<std::uint32_t>(record->size()));
    payload.append(*record);
    if (catalog_header_size + payload.bytes().size() > maximum_catalog_file_size) {
      return CatalogEncodeResult{.error = CatalogCodecError::catalog_too_large,
                                 .detail = "Encoded catalog exceeds 64 MiB."};
    }
  }

  Writer file;
  file.integer(catalog_magic);
  file.integer(catalog_format_version);
  file.integer(catalog_header_size);
  file.integer(snapshot.revision);
  file.integer(static_cast<std::uint32_t>(sorted_clips.size()));
  file.integer(static_cast<std::uint64_t>(payload.bytes().size()));
  file.integer(checksum(payload.bytes()));
  file.append(payload.bytes());
  return CatalogEncodeResult{.bytes = file.take()};
}

CatalogDecodeResult decode_catalog(const std::span<const std::byte> bytes) {
  if (bytes.size() > maximum_catalog_file_size) {
    return CatalogDecodeResult{.error = CatalogCodecError::catalog_too_large,
                               .detail = "Catalog exceeds 64 MiB."};
  }
  if (bytes.size() < catalog_header_size) {
    return CatalogDecodeResult{.error = CatalogCodecError::truncated,
                               .detail = "Catalog is shorter than its fixed header."};
  }

  Reader header(bytes.first(catalog_header_size));
  std::uint32_t magic = 0;
  std::uint16_t version = 0;
  std::uint16_t header_size = 0;
  std::uint64_t revision = 0;
  std::uint32_t record_count = 0;
  std::uint64_t payload_size = 0;
  std::uint32_t expected_checksum = 0;
  if (!header.integer(magic) || !header.integer(version) || !header.integer(header_size) ||
      !header.integer(revision) || !header.integer(record_count) || !header.integer(payload_size) ||
      !header.integer(expected_checksum)) {
    return CatalogDecodeResult{.error = CatalogCodecError::truncated,
                               .detail = "Catalog header is incomplete."};
  }
  if (magic != catalog_magic) {
    return CatalogDecodeResult{.error = CatalogCodecError::bad_magic,
                               .detail = "Catalog magic is not NADC."};
  }
  if (version != catalog_format_version || header_size != catalog_header_size) {
    return CatalogDecodeResult{.error = CatalogCodecError::unsupported_version,
                               .detail = "Catalog format or header version is unsupported."};
  }
  if (record_count > maximum_catalog_clips) {
    return CatalogDecodeResult{.error = CatalogCodecError::catalog_too_large,
                               .detail = "Catalog record count exceeds its limit."};
  }
  if (payload_size != bytes.size() - catalog_header_size) {
    return CatalogDecodeResult{.error = CatalogCodecError::size_mismatch,
                               .detail = "Catalog payload size does not match the file."};
  }

  const auto payload = bytes.subspan(catalog_header_size);
  if (checksum(payload) != expected_checksum) {
    return CatalogDecodeResult{.error = CatalogCodecError::checksum_mismatch,
                               .detail = "Catalog payload checksum does not match."};
  }

  Reader records(payload);
  CatalogSnapshot snapshot{.revision = revision};
  snapshot.clips.reserve(record_count);
  std::set<ClipId> ids;
  for (std::uint32_t index = 0; index < record_count; ++index) {
    std::uint32_t record_size = 0;
    if (!records.integer(record_size) || record_size > maximum_record_size) {
      return CatalogDecodeResult{.error = CatalogCodecError::invalid_record,
                                 .detail = "Clip record length is invalid."};
    }
    const auto record_bytes = records.block(record_size);
    if (!record_bytes) {
      return CatalogDecodeResult{.error = CatalogCodecError::truncated, .detail = records.detail()};
    }
    DecodeRecordResult record;
    try {
      record = decode_record(*record_bytes);
    } catch (const std::filesystem::filesystem_error&) {
      return CatalogDecodeResult{.error = CatalogCodecError::invalid_utf8,
                                 .detail = "A catalog path could not be decoded from UTF-8."};
    }
    if (!record.clip) {
      return CatalogDecodeResult{.error = record.error, .detail = std::move(record.detail)};
    }
    if (!ids.insert(record.clip->id).second) {
      return CatalogDecodeResult{.error = CatalogCodecError::duplicate_clip_id,
                                 .detail = "Catalog contains a duplicate clip ID."};
    }
    snapshot.clips.push_back(std::move(*record.clip));
  }
  if (!records.done()) {
    return CatalogDecodeResult{.error = CatalogCodecError::size_mismatch,
                               .detail = "Catalog payload contains trailing bytes."};
  }
  const auto validation = validate_catalog_snapshot(snapshot);
  if (!validation.empty()) {
    return CatalogDecodeResult{.error = CatalogCodecError::invalid_record,
                               .detail = validation.front().message};
  }
  std::ranges::sort(snapshot.clips, {}, &ClipRecord::id);
  return CatalogDecodeResult{.snapshot = std::move(snapshot)};
}

std::string_view to_string(const CatalogCodecError error) {
  switch (error) {
    case CatalogCodecError::none:
      return "none";
    case CatalogCodecError::invalid_snapshot:
      return "invalid snapshot";
    case CatalogCodecError::catalog_too_large:
      return "catalog too large";
    case CatalogCodecError::truncated:
      return "truncated";
    case CatalogCodecError::bad_magic:
      return "bad magic";
    case CatalogCodecError::unsupported_version:
      return "unsupported version";
    case CatalogCodecError::size_mismatch:
      return "size mismatch";
    case CatalogCodecError::checksum_mismatch:
      return "checksum mismatch";
    case CatalogCodecError::invalid_record:
      return "invalid record";
    case CatalogCodecError::duplicate_clip_id:
      return "duplicate clip ID";
    case CatalogCodecError::invalid_utf8:
      return "invalid UTF-8";
    default:
      return "unknown";
  }
}

}  // namespace naddle::library
