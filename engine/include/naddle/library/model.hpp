#pragma once

#include <chrono>
#include <compare>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace naddle::library {

class ClipId final {
 public:
  [[nodiscard]] static std::optional<ClipId> parse(std::string_view text);

  [[nodiscard]] const std::string& value() const;
  auto operator<=>(const ClipId&) const = default;

 private:
  explicit ClipId(std::string canonical_value);
  std::string value_;
};

using Timestamp = std::chrono::sys_time<std::chrono::milliseconds>;
using TrackId = std::uint32_t;

enum class MediaHealth {
  available,
  missing,
  corrupt,
};

enum class ThumbnailState {
  absent,
  queued,
  ready,
  failed,
};

enum class AudioTrackRole {
  game,
  microphone,
  voice_chat,
  music,
  system,
  combined,
  unknown,
};

struct AudioTrackMetadata {
  TrackId id{};
  std::uint32_t stream_index{};
  AudioTrackRole role{AudioTrackRole::unknown};
  std::string name;
  std::uint16_t channel_count{};
  std::uint32_t sample_rate{};
  bool isolated{true};

  bool operator==(const AudioTrackMetadata&) const = default;
};

struct TrackEdit {
  TrackId track_id{};
  bool muted{};
  bool solo{};
  double gain_db{};

  bool operator==(const TrackEdit&) const = default;
};

struct NonDestructiveEdits {
  std::uint64_t revision{};
  std::chrono::milliseconds trim_in{};
  std::chrono::milliseconds trim_out{};
  std::vector<TrackEdit> track_edits;

  bool operator==(const NonDestructiveEdits&) const = default;
};

struct ClipRecord {
  ClipId id;
  std::string title;
  std::filesystem::path media_path;
  std::uint64_t media_size_bytes{};
  std::chrono::milliseconds duration{};
  std::string game_id;
  std::string game_name;
  Timestamp captured_at{};
  Timestamp saved_at{};
  Timestamp last_modified_at{};
  std::vector<AudioTrackMetadata> audio_tracks;
  std::vector<std::string> tags;
  bool favorite{};
  ThumbnailState thumbnail_state{ThumbnailState::absent};
  std::optional<std::filesystem::path> thumbnail_path;
  MediaHealth media_health{MediaHealth::available};
  NonDestructiveEdits edits;

  bool operator==(const ClipRecord&) const = default;
};

enum class ValidationCode {
  empty_title,
  invalid_media_path,
  invalid_media_size,
  invalid_duration,
  invalid_game,
  invalid_timestamps,
  invalid_track_id,
  duplicate_track_id,
  duplicate_stream_index,
  invalid_track_name,
  invalid_track_format,
  invalid_tag,
  duplicate_tag,
  too_many_tags,
  invalid_thumbnail,
  invalid_trim,
  invalid_edit_revision,
  unknown_edited_track,
  duplicate_track_edit,
  invalid_gain,
};

struct ValidationIssue {
  ValidationCode code;
  std::string field;
  std::string message;

  bool operator==(const ValidationIssue&) const = default;
};

struct EffectiveTrackMix {
  TrackId track_id{};
  bool audible{true};
  bool muted{};
  bool solo{};
  double gain_db{};
};

[[nodiscard]] std::vector<ValidationIssue> validate_clip(const ClipRecord& clip);
[[nodiscard]] bool is_valid(const ClipRecord& clip);

// Tags are stored as trimmed, lowercase ASCII where applicable. Empty results are invalid.
[[nodiscard]] std::string normalize_tag(std::string_view tag);
[[nodiscard]] std::vector<std::string> normalize_tags(const std::vector<std::string>& tags);

[[nodiscard]] std::optional<EffectiveTrackMix> effective_track_mix(const ClipRecord& clip,
                                                                   TrackId track_id);

[[nodiscard]] std::string_view to_string(MediaHealth health);
[[nodiscard]] std::string_view to_string(ThumbnailState state);
[[nodiscard]] std::string_view to_string(AudioTrackRole role);
[[nodiscard]] std::string_view to_string(ValidationCode code);

}  // namespace naddle::library
