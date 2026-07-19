#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <limits>
#include <naddle/library/catalog.hpp>
#include <string>
#include <string_view>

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
  const Timestamp captured{std::chrono::seconds(number)};
  return ClipRecord{
      .id = *id,
      .title = "Clip " + std::to_string(number),
      .media_path = std::filesystem::path("H:/Clips/" + std::to_string(number) + ".mkv"),
      .media_size_bytes = static_cast<std::uint64_t>(number) * 100,
      .duration = 30s,
      .game_name = "Game",
      .captured_at = captured,
      .saved_at = captured + 30s,
      .last_modified_at = captured + 30s,
      .media_health = MediaHealth::available,
      .edits = NonDestructiveEdits{.trim_out = 30s},
  };
}

void mutations_are_validated_sorted_and_monotonic() {
  using namespace naddle::library;
  ClipCatalog catalog;
  const auto inserted_two = catalog.upsert(make_clip(2));
  const auto inserted_one = catalog.upsert(make_clip(1));
  expect_equal(inserted_two.mutation, CatalogMutation::inserted, "first insert");
  expect_equal(inserted_one.revision, std::uint64_t{2}, "second insert revision");
  expect_equal(catalog.snapshot().clips.front().id, make_clip(1).id,
               "snapshot sorted by stable ID");
  expect_equal(catalog.query(ClipQuery{.search_text = "clip 2"}),
               std::vector<ClipId>({make_clip(2).id}), "catalog queries its stable snapshot");

  expect_equal(catalog.upsert(make_clip(1)).mutation, CatalogMutation::unchanged,
               "identical upsert is idempotent");
  expect_equal(catalog.revision(), std::uint64_t{2}, "idempotent upsert keeps revision");

  auto updated = make_clip(1);
  updated.title = "Updated";
  updated.last_modified_at += 1s;
  expect_equal(catalog.upsert(updated).mutation, CatalogMutation::updated,
               "changed upsert updates");
  expect_equal(catalog.revision(), std::uint64_t{3}, "update advances revision");

  auto invalid = make_clip(3);
  invalid.title.clear();
  const auto rejected = catalog.upsert(invalid);
  expect_equal(rejected.mutation, CatalogMutation::rejected, "invalid clip rejected");
  expect_true(!rejected.validation_issues.empty(), "clip validation issues returned");
  expect_equal(catalog.revision(), std::uint64_t{3}, "rejection keeps revision");

  expect_equal(catalog.remove(make_clip(3).id).mutation, CatalogMutation::unchanged,
               "missing remove is idempotent");
  expect_equal(catalog.remove(make_clip(2).id).mutation, CatalogMutation::removed,
               "existing record removed");
  expect_equal(catalog.revision(), std::uint64_t{4}, "remove advances revision");
  expect_true(!catalog.find(make_clip(2).id), "removed record absent from snapshot");
}

void restore_never_moves_revision_backward_or_accepts_ambiguity() {
  using namespace naddle::library;
  ClipCatalog catalog;
  const CatalogSnapshot persisted{.revision = 10, .clips = {make_clip(2), make_clip(1)}};
  expect_equal(catalog.restore(persisted).mutation, CatalogMutation::updated,
               "valid persisted snapshot restored");
  expect_equal(catalog.revision(), std::uint64_t{10}, "persisted revision retained");
  expect_equal(catalog.restore(catalog.snapshot()).mutation, CatalogMutation::unchanged,
               "same revision and content unchanged");

  expect_equal(catalog.restore(CatalogSnapshot{.revision = 9, .clips = {make_clip(1)}}).mutation,
               CatalogMutation::rejected, "backward revision rejected");
  expect_equal(catalog.restore(CatalogSnapshot{.revision = 10, .clips = {make_clip(1)}}).mutation,
               CatalogMutation::rejected, "same revision different content rejected");

  const auto duplicate =
      catalog.restore(CatalogSnapshot{.revision = 11, .clips = {make_clip(1), make_clip(1)}});
  expect_equal(duplicate.mutation, CatalogMutation::rejected, "duplicate IDs rejected");
  expect_true(!duplicate.catalog_validation_issues.empty(), "catalog issue returned");
  expect_equal(catalog.revision(), std::uint64_t{10}, "invalid restore keeps content revision");
}

void exhausted_revision_rejects_mutation() {
  using namespace naddle::library;
  ClipCatalog catalog;
  expect_equal(catalog
                   .restore(CatalogSnapshot{.revision = std::numeric_limits<std::uint64_t>::max(),
                                            .clips = {}})
                   .mutation,
               CatalogMutation::updated, "maximum persisted revision restored");
  expect_equal(catalog.upsert(make_clip(1)).mutation, CatalogMutation::rejected,
               "overflowing mutation rejected");
  expect_equal(catalog.size(), std::size_t{0}, "overflow rejection keeps snapshot");
}

}  // namespace

int main() {
  mutations_are_validated_sorted_and_monotonic();
  restore_never_moves_revision_backward_or_accepts_ambiguity();
  exhausted_revision_rejects_mutation();

  if (failures == 0) {
    std::cout << "All Naddle in-memory catalog tests passed.\n";
    return EXIT_SUCCESS;
  }
  std::cerr << failures << " in-memory catalog test(s) failed.\n";
  return EXIT_FAILURE;
}
