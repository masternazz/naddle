#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <naddle/library/model.hpp>
#include <ranges>
#include <string_view>

namespace {

using namespace std::chrono_literals;
using naddle::library::ValidationCode;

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

[[nodiscard]] naddle::library::ClipRecord valid_clip() {
  using namespace naddle::library;
  const Timestamp captured{1'000s};
  return ClipRecord{
      .id = *ClipId::parse("00000000-0000-0000-0000-000000000001"),
      .title = "Ranked comeback",
      .media_path = std::filesystem::path("H:/Naddle/Clips/comeback.mkv"),
      .media_size_bytes = 10'000,
      .duration = 60s,
      .game_id = "arena",
      .game_name = "Arena Game",
      .captured_at = captured,
      .saved_at = captured + 60s,
      .last_modified_at = captured + 61s,
      .audio_tracks =
          {
              AudioTrackMetadata{.id = 1,
                                 .stream_index = 1,
                                 .role = AudioTrackRole::game,
                                 .name = "Game",
                                 .channel_count = 2,
                                 .sample_rate = 48'000},
              AudioTrackMetadata{.id = 2,
                                 .stream_index = 2,
                                 .role = AudioTrackRole::microphone,
                                 .name = "Microphone",
                                 .channel_count = 1,
                                 .sample_rate = 48'000},
          },
      .tags = {"ranked", "team play"},
      .favorite = true,
      .thumbnail_state = ThumbnailState::ready,
      .thumbnail_path = std::filesystem::path("H:/Naddle/Thumbs/comeback.jpg"),
      .media_health = MediaHealth::available,
      .edits = NonDestructiveEdits{.trim_out = 60s},
  };
}

[[nodiscard]] bool has_issue(const naddle::library::ClipRecord& clip, const ValidationCode code) {
  const auto issues = naddle::library::validate_clip(clip);
  return std::ranges::any_of(issues, [code](const auto& issue) { return issue.code == code; });
}

void stable_ids_are_canonical() {
  using naddle::library::ClipId;
  const auto uppercase = ClipId::parse("ABCDEF01-2345-6789-ABCD-EF0123456789");
  expect_true(uppercase.has_value(), "uppercase UUID accepted");
  if (uppercase) {
    expect_equal(uppercase->value(), std::string("abcdef01-2345-6789-abcd-ef0123456789"),
                 "UUID canonicalized");
  }
  expect_true(!ClipId::parse("not-an-id"), "malformed UUID rejected");
  expect_true(!ClipId::parse("00000000-0000-0000-0000-000000000000"), "nil UUID rejected");
  expect_true(!ClipId::parse("abcdef012345-6789-abcd-ef0123456789"), "UUID hyphens enforced");
}

void valid_model_and_tags() {
  const auto clip = valid_clip();
  expect_true(naddle::library::is_valid(clip), "baseline clip valid");
  expect_equal(naddle::library::normalize_tag("  Team\t PLAY  "), std::string("team play"),
               "tag whitespace and case normalized");
  expect_equal(naddle::library::normalize_tags({" Zed ", "alpha", "ALPHA", ""}),
               std::vector<std::string>({"alpha", "zed"}), "tags sorted and deduplicated");
}

void core_metadata_validation() {
  auto clip = valid_clip();
  clip.title = " ";
  expect_true(has_issue(clip, ValidationCode::empty_title), "empty title rejected");
  clip = valid_clip();
  clip.media_path = "relative.mkv";
  expect_true(has_issue(clip, ValidationCode::invalid_media_path), "relative path rejected");
  clip = valid_clip();
  clip.media_size_bytes = 0;
  expect_true(has_issue(clip, ValidationCode::invalid_media_size), "zero available size rejected");
  clip.media_health = naddle::library::MediaHealth::missing;
  expect_true(!has_issue(clip, ValidationCode::invalid_media_size),
              "missing media retains optional zero size");
  clip = valid_clip();
  clip.duration = 0ms;
  expect_true(has_issue(clip, ValidationCode::invalid_duration), "zero duration rejected");
  clip = valid_clip();
  clip.game_name.clear();
  expect_true(has_issue(clip, ValidationCode::invalid_game), "empty game rejected");
  clip = valid_clip();
  clip.saved_at = clip.captured_at - 1ms;
  expect_true(has_issue(clip, ValidationCode::invalid_timestamps), "timestamp order rejected");
}

void audio_track_validation() {
  auto clip = valid_clip();
  clip.audio_tracks[0].id = 0;
  expect_true(has_issue(clip, ValidationCode::invalid_track_id), "zero track ID rejected");
  clip = valid_clip();
  clip.audio_tracks[1].id = clip.audio_tracks[0].id;
  expect_true(has_issue(clip, ValidationCode::duplicate_track_id), "duplicate track ID rejected");
  clip = valid_clip();
  clip.audio_tracks[1].stream_index = clip.audio_tracks[0].stream_index;
  expect_true(has_issue(clip, ValidationCode::duplicate_stream_index),
              "duplicate stream index rejected");
  clip = valid_clip();
  clip.audio_tracks[0].name.clear();
  expect_true(has_issue(clip, ValidationCode::invalid_track_name), "empty track name rejected");
  clip = valid_clip();
  clip.audio_tracks[0].sample_rate = 1;
  expect_true(has_issue(clip, ValidationCode::invalid_track_format), "track format rejected");
}

void presentation_metadata_validation() {
  auto clip = valid_clip();
  clip.tags.push_back("Ranked");
  expect_true(has_issue(clip, ValidationCode::invalid_tag), "noncanonical tag rejected");
  clip = valid_clip();
  clip.tags.push_back("ranked");
  expect_true(has_issue(clip, ValidationCode::duplicate_tag), "duplicate tag rejected");
  clip = valid_clip();
  std::ranges::reverse(clip.tags);
  expect_true(has_issue(clip, ValidationCode::invalid_tag), "unsorted canonical tags rejected");
  clip = valid_clip();
  clip.tags.assign(33, "same");
  expect_true(has_issue(clip, ValidationCode::too_many_tags), "tag count bounded");
  clip = valid_clip();
  clip.thumbnail_path.reset();
  expect_true(has_issue(clip, ValidationCode::invalid_thumbnail), "ready thumbnail requires path");
  clip = valid_clip();
  clip.thumbnail_state = naddle::library::ThumbnailState::absent;
  expect_true(has_issue(clip, ValidationCode::invalid_thumbnail),
              "nonready thumbnail cannot retain path");
}

void edits_are_non_destructive_and_validated() {
  auto clip = valid_clip();
  clip.edits.trim_in = 10s;
  clip.edits.trim_out = 50s;
  expect_true(has_issue(clip, ValidationCode::invalid_edit_revision),
              "edited clip requires revision");
  clip.edits.revision = 1;
  expect_true(naddle::library::is_valid(clip), "valid trim accepted");
  expect_equal(clip.duration, 60s, "trim does not mutate source duration");

  clip = valid_clip();
  clip.edits.trim_out = 61s;
  expect_true(has_issue(clip, ValidationCode::invalid_trim), "trim beyond duration rejected");
  clip = valid_clip();
  clip.edits = {.revision = 1, .trim_out = 60s, .track_edits = {{.track_id = 99, .gain_db = 0.0}}};
  expect_true(has_issue(clip, ValidationCode::unknown_edited_track),
              "unknown edited track rejected");
  clip.edits.track_edits = {{.track_id = 1}, {.track_id = 1}};
  expect_true(has_issue(clip, ValidationCode::duplicate_track_edit),
              "duplicate track edit rejected");
  clip.edits.track_edits = {{.track_id = 1, .gain_db = std::nan("")}};
  expect_true(has_issue(clip, ValidationCode::invalid_gain), "non-finite gain rejected");
  clip.edits.track_edits = {{.track_id = 1, .gain_db = 25.0}};
  expect_true(has_issue(clip, ValidationCode::invalid_gain), "gain range bounded");
}

void solo_mute_and_gain_are_resolved() {
  auto clip = valid_clip();
  clip.edits = {.revision = 2,
                .trim_out = 60s,
                .track_edits = {
                    {.track_id = 1, .solo = true, .gain_db = -3.5},
                    {.track_id = 2, .muted = true},
                }};
  const auto game = naddle::library::effective_track_mix(clip, 1);
  const auto microphone = naddle::library::effective_track_mix(clip, 2);
  expect_true(game && game->audible && game->solo, "solo track audible");
  expect_true(microphone && !microphone->audible && microphone->muted,
              "muted nonsolo track inaudible");
  if (game) {
    expect_equal(game->gain_db, -3.5, "track gain retained");
  }
  expect_true(!naddle::library::effective_track_mix(clip, 99), "unknown track has no mix");
}

}  // namespace

int main() {
  stable_ids_are_canonical();
  valid_model_and_tags();
  core_metadata_validation();
  audio_track_validation();
  presentation_metadata_validation();
  edits_are_non_destructive_and_validated();
  solo_mute_and_gain_are_resolved();

  if (failures == 0) {
    std::cout << "All Naddle library model tests passed.\n";
    return EXIT_SUCCESS;
  }
  std::cerr << failures << " library model test(s) failed.\n";
  return EXIT_FAILURE;
}
