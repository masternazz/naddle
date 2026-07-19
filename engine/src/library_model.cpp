#include <algorithm>
#include <cctype>
#include <cmath>
#include <naddle/library/model.hpp>
#include <ranges>
#include <set>
#include <utility>

namespace naddle::library {
namespace {

constexpr std::size_t maximum_title_length = 200;
constexpr std::size_t maximum_game_text_length = 200;
constexpr std::size_t maximum_track_name_length = 100;
constexpr std::size_t maximum_tag_length = 48;
constexpr std::size_t maximum_tag_count = 32;
constexpr double minimum_gain_db = -96.0;
constexpr double maximum_gain_db = 24.0;

[[nodiscard]] bool is_hex(const char character) {
  return (character >= '0' && character <= '9') || (character >= 'a' && character <= 'f') ||
         (character >= 'A' && character <= 'F');
}

[[nodiscard]] bool blank(const std::string_view text) {
  return std::ranges::all_of(
      text, [](const unsigned char character) { return std::isspace(character) != 0; });
}

void add_issue(std::vector<ValidationIssue>& issues, const ValidationCode code, std::string field,
               std::string message) {
  issues.push_back(
      ValidationIssue{.code = code, .field = std::move(field), .message = std::move(message)});
}

[[nodiscard]] const TrackEdit* find_track_edit(const ClipRecord& clip, const TrackId track_id) {
  const auto found = std::ranges::find(clip.edits.track_edits, track_id, &TrackEdit::track_id);
  return found == clip.edits.track_edits.end() ? nullptr : &*found;
}

}  // namespace

ClipId::ClipId(std::string canonical_value) : value_(std::move(canonical_value)) {}

std::optional<ClipId> ClipId::parse(const std::string_view text) {
  if (text.size() != 36) {
    return std::nullopt;
  }
  constexpr std::size_t hyphens[] = {8, 13, 18, 23};
  std::string canonical;
  canonical.reserve(text.size());
  bool any_nonzero = false;
  for (std::size_t index = 0; index < text.size(); ++index) {
    const bool is_hyphen = std::ranges::find(hyphens, index) != std::end(hyphens);
    if (is_hyphen) {
      if (text[index] != '-') {
        return std::nullopt;
      }
      canonical.push_back('-');
      continue;
    }
    if (!is_hex(text[index])) {
      return std::nullopt;
    }
    const char lowered = text[index] >= 'A' && text[index] <= 'F'
                             ? static_cast<char>(text[index] - 'A' + 'a')
                             : text[index];
    canonical.push_back(lowered);
    any_nonzero = any_nonzero || lowered != '0';
  }
  if (!any_nonzero) {
    return std::nullopt;
  }
  return ClipId(std::move(canonical));
}

const std::string& ClipId::value() const {
  return value_;
}

std::string normalize_tag(const std::string_view tag) {
  std::size_t begin = 0;
  while (begin < tag.size() && std::isspace(static_cast<unsigned char>(tag[begin])) != 0) {
    ++begin;
  }
  std::size_t end = tag.size();
  while (end > begin && std::isspace(static_cast<unsigned char>(tag[end - 1])) != 0) {
    --end;
  }
  if (begin == end) {
    return {};
  }

  std::string normalized;
  normalized.reserve(end - begin);
  bool previous_space = false;
  for (std::size_t index = begin; index < end; ++index) {
    const unsigned char character = static_cast<unsigned char>(tag[index]);
    if (std::isspace(character) != 0) {
      if (!previous_space) {
        normalized.push_back(' ');
      }
      previous_space = true;
      continue;
    }
    normalized.push_back(character >= 'A' && character <= 'Z'
                             ? static_cast<char>(character - 'A' + 'a')
                             : static_cast<char>(character));
    previous_space = false;
  }
  return normalized;
}

std::vector<std::string> normalize_tags(const std::vector<std::string>& tags) {
  std::vector<std::string> normalized;
  normalized.reserve(tags.size());
  for (const auto& tag : tags) {
    std::string value = normalize_tag(tag);
    if (!value.empty() && value.size() <= maximum_tag_length) {
      normalized.push_back(std::move(value));
    }
  }
  std::ranges::sort(normalized);
  const auto unique_end = std::ranges::unique(normalized).begin();
  normalized.erase(unique_end, normalized.end());
  if (normalized.size() > maximum_tag_count) {
    normalized.resize(maximum_tag_count);
  }
  return normalized;
}

std::vector<ValidationIssue> validate_clip(const ClipRecord& clip) {
  std::vector<ValidationIssue> issues;
  if (clip.title.empty() || blank(clip.title) || clip.title.size() > maximum_title_length) {
    add_issue(issues, ValidationCode::empty_title, "title",
              "Title must contain between 1 and 200 bytes.");
  }
  if (clip.media_path.empty() || !clip.media_path.is_absolute()) {
    add_issue(issues, ValidationCode::invalid_media_path, "media_path",
              "Media path must be absolute and non-empty.");
  }
  if (clip.media_health == MediaHealth::available && clip.media_size_bytes == 0) {
    add_issue(issues, ValidationCode::invalid_media_size, "media_size_bytes",
              "Available media must have a nonzero file size.");
  }
  if (clip.duration <= std::chrono::milliseconds::zero()) {
    add_issue(issues, ValidationCode::invalid_duration, "duration",
              "Duration must be greater than zero.");
  }
  if (clip.game_name.empty() || blank(clip.game_name) ||
      clip.game_name.size() > maximum_game_text_length ||
      clip.game_id.size() > maximum_game_text_length) {
    add_issue(issues, ValidationCode::invalid_game, "game",
              "Game name is required and game fields are limited to 200 bytes.");
  }
  if (clip.captured_at > clip.saved_at || clip.saved_at > clip.last_modified_at) {
    add_issue(issues, ValidationCode::invalid_timestamps, "timestamps",
              "Timestamps must be ordered captured, saved, then modified.");
  }

  std::set<TrackId> track_ids;
  std::set<std::uint32_t> stream_indices;
  for (std::size_t index = 0; index < clip.audio_tracks.size(); ++index) {
    const auto& track = clip.audio_tracks[index];
    const std::string prefix = "audio_tracks[" + std::to_string(index) + "]";
    if (track.id == 0) {
      add_issue(issues, ValidationCode::invalid_track_id, prefix + ".id",
                "Track ID zero is reserved.");
    } else if (!track_ids.insert(track.id).second) {
      add_issue(issues, ValidationCode::duplicate_track_id, prefix + ".id",
                "Track IDs must be unique within a clip.");
    }
    if (!stream_indices.insert(track.stream_index).second) {
      add_issue(issues, ValidationCode::duplicate_stream_index, prefix + ".stream_index",
                "Audio stream indices must be unique within a clip.");
    }
    if (track.name.empty() || blank(track.name) || track.name.size() > maximum_track_name_length) {
      add_issue(issues, ValidationCode::invalid_track_name, prefix + ".name",
                "Track name must contain between 1 and 100 bytes.");
    }
    if (track.channel_count == 0 || track.channel_count > 64 || track.sample_rate < 8'000 ||
        track.sample_rate > 768'000) {
      add_issue(issues, ValidationCode::invalid_track_format, prefix + ".format",
                "Track format must use 1-64 channels and an 8-768 kHz sample rate.");
    }
  }

  if (clip.tags.size() > maximum_tag_count) {
    add_issue(issues, ValidationCode::too_many_tags, "tags", "A clip can have at most 32 tags.");
  }
  std::set<std::string> seen_tags;
  for (std::size_t index = 0; index < clip.tags.size(); ++index) {
    const auto& tag = clip.tags[index];
    if (tag.empty() || tag.size() > maximum_tag_length || normalize_tag(tag) != tag) {
      add_issue(issues, ValidationCode::invalid_tag, "tags[" + std::to_string(index) + "]",
                "Tags must be canonical, non-empty, and at most 48 bytes.");
    } else if (!seen_tags.insert(tag).second) {
      add_issue(issues, ValidationCode::duplicate_tag, "tags[" + std::to_string(index) + "]",
                "Tags must be unique.");
    }
  }
  if (!std::ranges::is_sorted(clip.tags)) {
    add_issue(issues, ValidationCode::invalid_tag, "tags",
              "Tags must be stored in ascending canonical order.");
  }

  if ((clip.thumbnail_state == ThumbnailState::ready && !clip.thumbnail_path) ||
      (clip.thumbnail_state != ThumbnailState::ready && clip.thumbnail_path) ||
      (clip.thumbnail_path &&
       (clip.thumbnail_path->empty() || !clip.thumbnail_path->is_absolute()))) {
    add_issue(issues, ValidationCode::invalid_thumbnail, "thumbnail",
              "A ready thumbnail requires an absolute path.");
  }

  if (clip.edits.trim_in < std::chrono::milliseconds::zero() ||
      clip.edits.trim_out <= clip.edits.trim_in || clip.edits.trim_out > clip.duration) {
    add_issue(issues, ValidationCode::invalid_trim, "edits.trim",
              "Trim points must satisfy 0 <= in < out <= duration.");
  }
  const bool has_edits = clip.edits.trim_in != std::chrono::milliseconds::zero() ||
                         clip.edits.trim_out != clip.duration || !clip.edits.track_edits.empty();
  if (has_edits && clip.edits.revision == 0) {
    add_issue(issues, ValidationCode::invalid_edit_revision, "edits.revision",
              "Edited clips require a nonzero revision.");
  }

  std::set<TrackId> edited_tracks;
  for (std::size_t index = 0; index < clip.edits.track_edits.size(); ++index) {
    const auto& edit = clip.edits.track_edits[index];
    const std::string prefix = "edits.track_edits[" + std::to_string(index) + "]";
    if (!track_ids.contains(edit.track_id)) {
      add_issue(issues, ValidationCode::unknown_edited_track, prefix + ".track_id",
                "Track edit refers to a track not present in this clip.");
    }
    if (!edited_tracks.insert(edit.track_id).second) {
      add_issue(issues, ValidationCode::duplicate_track_edit, prefix + ".track_id",
                "Each track can have at most one edit.");
    }
    if (!std::isfinite(edit.gain_db) || edit.gain_db < minimum_gain_db ||
        edit.gain_db > maximum_gain_db) {
      add_issue(issues, ValidationCode::invalid_gain, prefix + ".gain_db",
                "Track gain must be finite and between -96 dB and +24 dB.");
    }
  }
  return issues;
}

bool is_valid(const ClipRecord& clip) {
  return validate_clip(clip).empty();
}

std::optional<EffectiveTrackMix> effective_track_mix(const ClipRecord& clip,
                                                     const TrackId track_id) {
  if (std::ranges::find(clip.audio_tracks, track_id, &AudioTrackMetadata::id) ==
      clip.audio_tracks.end()) {
    return std::nullopt;
  }

  const TrackEdit* edit = find_track_edit(clip, track_id);
  const bool any_solo = std::ranges::any_of(clip.edits.track_edits, &TrackEdit::solo);
  const bool muted = edit != nullptr && edit->muted;
  const bool solo = edit != nullptr && edit->solo;
  return EffectiveTrackMix{
      .track_id = track_id,
      .audible = !muted && (!any_solo || solo),
      .muted = muted,
      .solo = solo,
      .gain_db = edit != nullptr ? edit->gain_db : 0.0,
  };
}

std::string_view to_string(const MediaHealth health) {
  switch (health) {
    case MediaHealth::available:
      return "available";
    case MediaHealth::missing:
      return "missing";
    case MediaHealth::corrupt:
      return "corrupt";
    default:
      return "unknown";
  }
}

std::string_view to_string(const ThumbnailState state) {
  switch (state) {
    case ThumbnailState::absent:
      return "absent";
    case ThumbnailState::queued:
      return "queued";
    case ThumbnailState::ready:
      return "ready";
    case ThumbnailState::failed:
      return "failed";
    default:
      return "unknown";
  }
}

std::string_view to_string(const AudioTrackRole role) {
  switch (role) {
    case AudioTrackRole::game:
      return "game";
    case AudioTrackRole::microphone:
      return "microphone";
    case AudioTrackRole::voice_chat:
      return "voice chat";
    case AudioTrackRole::music:
      return "music";
    case AudioTrackRole::system:
      return "system";
    case AudioTrackRole::combined:
      return "combined";
    case AudioTrackRole::unknown:
    default:
      return "unknown";
  }
}

std::string_view to_string(const ValidationCode code) {
  switch (code) {
    case ValidationCode::empty_title:
      return "empty title";
    case ValidationCode::invalid_media_path:
      return "invalid media path";
    case ValidationCode::invalid_media_size:
      return "invalid media size";
    case ValidationCode::invalid_duration:
      return "invalid duration";
    case ValidationCode::invalid_game:
      return "invalid game";
    case ValidationCode::invalid_timestamps:
      return "invalid timestamps";
    case ValidationCode::invalid_track_id:
      return "invalid track ID";
    case ValidationCode::duplicate_track_id:
      return "duplicate track ID";
    case ValidationCode::duplicate_stream_index:
      return "duplicate stream index";
    case ValidationCode::invalid_track_name:
      return "invalid track name";
    case ValidationCode::invalid_track_format:
      return "invalid track format";
    case ValidationCode::invalid_tag:
      return "invalid tag";
    case ValidationCode::duplicate_tag:
      return "duplicate tag";
    case ValidationCode::too_many_tags:
      return "too many tags";
    case ValidationCode::invalid_thumbnail:
      return "invalid thumbnail";
    case ValidationCode::invalid_trim:
      return "invalid trim";
    case ValidationCode::invalid_edit_revision:
      return "invalid edit revision";
    case ValidationCode::unknown_edited_track:
      return "unknown edited track";
    case ValidationCode::duplicate_track_edit:
      return "duplicate track edit";
    case ValidationCode::invalid_gain:
      return "invalid gain";
    default:
      return "unknown";
  }
}

}  // namespace naddle::library
