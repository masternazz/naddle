#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <naddle/library/model.hpp>
#include <naddle/library/query.hpp>
#include <naddle/library/reconciliation.hpp>
#include <string>
#include <vector>

namespace {

using namespace std::chrono_literals;

[[nodiscard]] naddle::library::ClipRecord make_clip(
    const int number, std::string title, const std::filesystem::path& path,
    const naddle::library::MediaHealth health = naddle::library::MediaHealth::available) {
  using namespace naddle::library;
  const auto id = ClipId::parse("00000000-0000-0000-0000-00000000000" + std::to_string(number));
  const Timestamp captured{std::chrono::seconds(number * 100)};
  return ClipRecord{
      .id = *id,
      .title = std::move(title),
      .media_path = path,
      .media_size_bytes = static_cast<std::uint64_t>(number) * 1'000,
      .duration = 30s,
      .game_id = "arena",
      .game_name = "Arena Game",
      .captured_at = captured,
      .saved_at = captured + 30s,
      .last_modified_at = captured + 30s,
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
      .tags = number == 2 ? std::vector<std::string>{"favorite moment", "ranked"}
                          : std::vector<std::string>{"ranked"},
      .favorite = number == 2,
      .media_health = health,
      .edits = NonDestructiveEdits{.trim_out = 30s},
  };
}

}  // namespace

int main() {
  using namespace naddle::library;
  std::vector<ClipRecord> catalog = {
      make_clip(1, "Opening round", "H:/Naddle/Clips/one.mkv"),
      make_clip(2, "Ranked comeback", "H:/Naddle/Clips/two-old.mkv", MediaHealth::missing),
      make_clip(3, "Final defense", "H:/Naddle/Clips/three.mkv"),
  };

  bool passed = true;
  std::cout << "Catalog validation\n";
  for (const auto& clip : catalog) {
    const auto issues = validate_clip(clip);
    std::cout << "  " << clip.id.value() << ": " << (issues.empty() ? "valid" : "invalid") << '\n';
    passed = passed && issues.empty();
  }

  catalog[1].edits = {
      .revision = 1,
      .trim_in = 5s,
      .trim_out = 25s,
      .track_edits = {{.track_id = 1, .gain_db = -2.0}, {.track_id = 2, .muted = true}},
  };
  const auto microphone = effective_track_mix(catalog[1], 2);
  std::cout << "\nEdit decision\n"
            << "  source duration: " << catalog[1].duration.count() << " ms\n"
            << "  trim: " << catalog[1].edits.trim_in.count() << "-"
            << catalog[1].edits.trim_out.count() << " ms\n"
            << "  microphone audible: " << (microphone && microphone->audible ? "yes" : "no")
            << '\n';
  passed = passed && is_valid(catalog[1]) && microphone && !microphone->audible;

  const auto query_result =
      query_clips(catalog, ClipQuery{.search_text = "arena ranked",
                                     .favorite = true,
                                     .sort_field = ClipSortField::title,
                                     .sort_direction = SortDirection::ascending});
  std::cout << "\nQuery result\n";
  for (const auto& id : query_result) {
    std::cout << "  " << id.value() << '\n';
  }
  passed = passed && query_result.size() == 1 && query_result.front() == catalog[1].id;

  const std::vector<ObservedMediaFile> observed = {
      {.path = "H:/Naddle/Clips/one.mkv", .size_bytes = 1'000},
      {.path = "H:/Naddle/Recovered/two.mkv",
       .size_bytes = 2'100,
       .embedded_clip_id = catalog[1].id},
      {.path = "H:/Naddle/Clips/orphan.mkv", .size_bytes = 9'000},
  };
  const auto plan = plan_reconciliation(catalog, observed);
  std::cout << "\nReconciliation plan\n";
  for (const auto& action : plan.actions) {
    std::cout << "  " << to_string(action.kind) << ": " << action.path.string() << " ("
              << to_string(action.reason) << ")\n";
  }
  passed = passed && plan.actions.size() == 5;

  std::cout << "\nLibrary domain diagnostic: " << (passed ? "passed" : "failed") << '\n';
  return passed ? EXIT_SUCCESS : EXIT_FAILURE;
}
