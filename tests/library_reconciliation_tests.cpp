#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <naddle/library/reconciliation.hpp>
#include <ranges>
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

[[nodiscard]] naddle::library::ClipRecord make_clip(
    const int id, const std::filesystem::path& path, const std::uint64_t size,
    const naddle::library::MediaHealth health = naddle::library::MediaHealth::available) {
  using namespace naddle::library;
  const auto clip_id = ClipId::parse("00000000-0000-0000-0000-00000000000" + std::to_string(id));
  return ClipRecord{
      .id = *clip_id,
      .title = "Clip " + std::to_string(id),
      .media_path = path,
      .media_size_bytes = size,
      .duration = 30s,
      .game_name = "Game",
      .captured_at = Timestamp{std::chrono::seconds(id)},
      .saved_at = Timestamp{std::chrono::seconds(id)} + 30s,
      .last_modified_at = Timestamp{std::chrono::seconds(id)} + 30s,
      .media_health = health,
      .edits = NonDestructiveEdits{.trim_out = 30s},
  };
}

void expected_orphan_missing_and_recovery_actions() {
  using namespace naddle::library;
  const auto id_one = ClipId::parse("00000000-0000-0000-0000-000000000001");
  const auto id_three = ClipId::parse("00000000-0000-0000-0000-000000000003");
  std::vector<ClipRecord> catalog = {
      make_clip(1, "H:/Clips/A.mkv", 100),
      make_clip(2, "H:/Clips/B.mkv", 200),
      make_clip(3, "H:/Clips/C-old.mkv", 300, MediaHealth::missing),
      make_clip(4, "H:/Clips/D.mkv", 400, MediaHealth::corrupt),
  };
  std::vector<ObservedMediaFile> files = {
      {.path = "h:/clips/a.mkv", .size_bytes = 100},
      {.path = "H:/Recovered/C.mkv", .size_bytes = 333, .embedded_clip_id = id_three},
      {.path = "H:/Clips/D.mkv", .size_bytes = 400},
      {.path = "H:/Clips/E.mkv", .size_bytes = 500},
      {.path = "H:/Copies/A.mkv", .size_bytes = 100, .embedded_clip_id = id_one},
  };

  const auto plan = plan_reconciliation(catalog, files);
  expect_equal(plan.actions.size(), std::size_t{6}, "complete reconciliation action count");
  if (plan.actions.size() == 6) {
    expect_equal(plan.actions[0].kind, ReconciliationActionKind::review_conflict,
                 "duplicate stable ID reviewed");
    expect_equal(plan.actions[0].reason, ReconciliationReason::duplicate_embedded_id,
                 "duplicate ID reason");
    expect_equal(plan.actions[1].kind, ReconciliationActionKind::relocate_media,
                 "moved stable ID relocated");
    expect_equal(plan.actions[2].kind, ReconciliationActionKind::mark_available,
                 "returned file marked available");
    expect_equal(plan.actions[3].kind, ReconciliationActionKind::update_media_size,
                 "changed size refreshed");
    expect_equal(plan.actions[4].kind, ReconciliationActionKind::mark_missing,
                 "absent catalog file marked missing");
    expect_equal(plan.actions[5].kind, ReconciliationActionKind::import_orphan, "orphan imported");
  }

  std::ranges::reverse(catalog);
  std::ranges::reverse(files);
  expect_equal(plan_reconciliation(catalog, files), plan,
               "reconciliation independent of input order");
}

void conflicts_are_planned_without_guessing() {
  using namespace naddle::library;
  const std::vector<ClipRecord> catalog = {
      make_clip(1, "H:/Clips/shared.mkv", 100),
      make_clip(2, "h:/clips/SHARED.mkv", 100),
  };
  const std::vector<ObservedMediaFile> files = {
      {.path = "H:/Clips/shared.mkv", .size_bytes = 100},
      {.path = "H:/Orphans/duplicate.mkv", .size_bytes = 1},
      {.path = "h:/orphans/DUPLICATE.mkv", .size_bytes = 1},
  };
  const auto plan = plan_reconciliation(catalog, files);
  expect_equal(plan.actions.size(), std::size_t{5}, "ambiguous actions emitted");
  expect_true(std::ranges::all_of(plan.actions,
                                  [](const auto& action) {
                                    return action.kind == ReconciliationActionKind::review_conflict;
                                  }),
              "ambiguous files never auto-mutated");
}

void canonical_paths_are_windows_stable() {
  expect_equal(naddle::library::canonical_path_key("H:\\Clips\\..\\Clips\\ACE.MKV"),
               std::string("h:/clips/ace.mkv"), "path separators, dots, and case normalized");
}

}  // namespace

int main() {
  expected_orphan_missing_and_recovery_actions();
  conflicts_are_planned_without_guessing();
  canonical_paths_are_windows_stable();

  if (failures == 0) {
    std::cout << "All Naddle library reconciliation tests passed.\n";
    return EXIT_SUCCESS;
  }
  std::cerr << failures << " library reconciliation test(s) failed.\n";
  return EXIT_FAILURE;
}
