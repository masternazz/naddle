#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <naddle/library/query.hpp>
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

[[nodiscard]] naddle::library::ClipRecord make_clip(const int id, std::string title,
                                                    std::string game_id, std::string game,
                                                    const std::chrono::seconds captured,
                                                    const std::chrono::seconds duration) {
  using namespace naddle::library;
  std::string uuid = "00000000-0000-0000-0000-00000000000" + std::to_string(id);
  const Timestamp captured_at{captured};
  return ClipRecord{
      .id = *ClipId::parse(uuid),
      .title = std::move(title),
      .media_path = std::filesystem::path("H:/Clips/clip" + std::to_string(id) + ".mkv"),
      .media_size_bytes = static_cast<std::uint64_t>(id) * 1'000,
      .duration = duration,
      .game_id = std::move(game_id),
      .game_name = std::move(game),
      .captured_at = captured_at,
      .saved_at = captured_at + duration,
      .last_modified_at = captured_at + duration,
      .tags = id % 2 == 0 ? std::vector<std::string>{"ranked", "team"}
                          : std::vector<std::string>{"casual"},
      .favorite = id == 2 || id == 3,
      .media_health = id == 4 ? MediaHealth::missing
                              : (id == 3 ? MediaHealth::corrupt : MediaHealth::available),
      .edits = NonDestructiveEdits{.trim_out = duration},
  };
}

[[nodiscard]] std::vector<naddle::library::ClipRecord> clips() {
  return {
      make_clip(3, "Ace Defense", "arena", "Arena Game", 30s, 20s),
      make_clip(1, "Quiet exploration", "quest", "Quest World", 10s, 40s),
      make_clip(4, "Ace Attack", "arena", "Arena Game", 40s, 20s),
      make_clip(2, "Ranked comeback", "arena", "Arena Game", 20s, 30s),
  };
}

[[nodiscard]] std::vector<std::string> values(const std::vector<naddle::library::ClipId>& ids) {
  std::vector<std::string> result;
  for (const auto& id : ids) {
    result.push_back(id.value());
  }
  return result;
}

void text_search_ands_terms_across_fields() {
  using namespace naddle::library;
  const auto source = clips();
  const auto result = query_clips(source, ClipQuery{.search_text = "  ARENA   ace "});
  expect_equal(values(result),
               std::vector<std::string>({"00000000-0000-0000-0000-000000000004",
                                         "00000000-0000-0000-0000-000000000003"}),
               "case-insensitive AND search");
  expect_equal(normalize_search_text("  Mixed\t CASE  "), std::string("mixed case"),
               "search normalization");
}

void structured_filters_compose() {
  using namespace naddle::library;
  const auto source = clips();
  ClipQuery query{
      .required_tags = {" RANKED ", "team"},
      .game_id = "arena",
      .favorite = true,
      .media_health = {MediaHealth::available},
      .captured_at_or_after = Timestamp{15s},
      .captured_before = Timestamp{30s},
  };
  const auto result = query_clips(source, query);
  expect_equal(values(result), std::vector<std::string>({"00000000-0000-0000-0000-000000000002"}),
               "combined structured filters");

  query.favorite = false;
  expect_true(query_clips(source, query).empty(), "favorite false filter honored");
  query = ClipQuery{.required_tags = {"   "}};
  expect_true(query_clips(source, query).empty(), "invalid required tag matches nothing");
  query = ClipQuery{.media_health = {MediaHealth::missing, MediaHealth::corrupt}};
  expect_equal(values(query_clips(source, query)),
               std::vector<std::string>({"00000000-0000-0000-0000-000000000004",
                                         "00000000-0000-0000-0000-000000000003"}),
               "missing and corrupt health filter");
}

void sorting_is_stable_and_directional() {
  using namespace naddle::library;
  const auto source = clips();
  auto result = query_clips(source, ClipQuery{});
  expect_equal(
      values(result),
      std::vector<std::string>(
          {"00000000-0000-0000-0000-000000000004", "00000000-0000-0000-0000-000000000003",
           "00000000-0000-0000-0000-000000000002", "00000000-0000-0000-0000-000000000001"}),
      "captured descending default");

  result = query_clips(source, ClipQuery{.sort_field = ClipSortField::duration,
                                         .sort_direction = SortDirection::ascending});
  expect_equal(
      values(result),
      std::vector<std::string>(
          {"00000000-0000-0000-0000-000000000003", "00000000-0000-0000-0000-000000000004",
           "00000000-0000-0000-0000-000000000002", "00000000-0000-0000-0000-000000000001"}),
      "duration ascending with ID tie break");

  result = query_clips(source, ClipQuery{.sort_field = ClipSortField::title,
                                         .sort_direction = SortDirection::ascending});
  expect_equal(values(result).front(), std::string("00000000-0000-0000-0000-000000000004"),
               "title sort normalized");
}

}  // namespace

int main() {
  text_search_ands_terms_across_fields();
  structured_filters_compose();
  sorting_is_stable_and_directional();

  if (failures == 0) {
    std::cout << "All Naddle library query tests passed.\n";
    return EXIT_SUCCESS;
  }
  std::cerr << failures << " library query test(s) failed.\n";
  return EXIT_FAILURE;
}
