#include <Windows.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <naddle/library/catalog_store.hpp>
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

class TemporaryDirectory final {
 public:
  TemporaryDirectory() {
    path_ = std::filesystem::temp_directory_path() /
            ("naddle-catalog-tests-" + std::to_string(GetCurrentProcessId()));
    std::error_code ignored;
    std::filesystem::remove_all(path_, ignored);
    std::filesystem::create_directories(path_);
  }
  ~TemporaryDirectory() {
    std::error_code ignored;
    std::filesystem::remove_all(path_, ignored);
  }

  [[nodiscard]] const std::filesystem::path& path() const {
    return path_;
  }

 private:
  std::filesystem::path path_;
};

[[nodiscard]] naddle::library::ClipRecord make_clip(const std::filesystem::path& media_path) {
  using namespace naddle::library;
  const Timestamp captured{10s};
  return ClipRecord{
      .id = *ClipId::parse("00000000-0000-0000-0000-000000000001"),
      .title = "Persisted clip",
      .media_path = media_path,
      .media_size_bytes = 5,
      .duration = 30s,
      .game_name = "Game",
      .captured_at = captured,
      .saved_at = captured + 30s,
      .last_modified_at = captured + 30s,
      .media_health = MediaHealth::available,
      .edits = NonDestructiveEdits{.trim_out = 30s},
  };
}

[[nodiscard]] std::vector<char> read_bytes(const std::filesystem::path& path) {
  std::ifstream input(path, std::ios::binary);
  return std::vector<char>(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

void missing_catalog_is_created_and_then_loaded() {
  using namespace naddle::library;
  const TemporaryDirectory temporary;
  const auto catalog_path = temporary.path() / "catalog.nadc";
  CatalogStore store(catalog_path);
  const auto created = store.load_or_create();
  expect_true(created.succeeded(), "missing catalog recovery succeeds");
  expect_equal(created.state, CatalogLoadState::created_empty, "missing catalog state");
  expect_true(std::filesystem::is_regular_file(catalog_path), "empty catalog written");
  expect_equal(store.load_or_create().state, CatalogLoadState::loaded,
               "second load reads created catalog");
}

void valid_catalog_round_trips_and_invalid_save_preserves_it() {
  using namespace naddle::library;
  const TemporaryDirectory temporary;
  const auto media_path = temporary.path() / "clip.mkv";
  {
    std::ofstream media(media_path, std::ios::binary);
    media << "media";
  }
  const auto catalog_path = temporary.path() / "catalog.nadc";
  CatalogStore store(catalog_path);
  const CatalogSnapshot snapshot{.revision = 1, .clips = {make_clip(media_path)}};
  expect_true(store.save(snapshot).saved, "valid snapshot saved atomically");
  const auto original_bytes = read_bytes(catalog_path);
  const auto loaded = store.load_or_create();
  expect_true(loaded.succeeded() && loaded.snapshot && *loaded.snapshot == snapshot,
              "saved snapshot loads exactly");

  auto invalid = snapshot;
  invalid.clips[0].title.clear();
  expect_true(!store.save(invalid).saved, "invalid snapshot rejected before commit");
  expect_equal(read_bytes(catalog_path), original_bytes, "rejected save preserves prior catalog");
  expect_true(std::filesystem::exists(media_path), "catalog save never deletes source media");

  ClipCatalog catalog;
  static_cast<void>(catalog.restore(snapshot));
  static_cast<void>(catalog.remove(snapshot.clips[0].id));
  expect_true(store.save(catalog.snapshot()).saved, "removed record snapshot saved");
  expect_true(std::filesystem::exists(media_path), "removing a record preserves source media");
  expect_equal(read_bytes(media_path), std::vector<char>({'m', 'e', 'd', 'i', 'a'}),
               "source media bytes unchanged");
}

void corrupt_catalog_is_quarantined_without_overwrite() {
  using namespace naddle::library;
  const TemporaryDirectory temporary;
  const auto catalog_path = temporary.path() / "catalog.nadc";
  {
    std::ofstream corrupt(catalog_path, std::ios::binary);
    corrupt << "not a catalog";
  }
  CatalogStore store(catalog_path);
  const auto recovered = store.load_or_create();
  expect_true(recovered.succeeded(), "corrupt catalog recovery succeeds");
  expect_equal(recovered.state, CatalogLoadState::quarantined_corrupt, "corrupt state reported");
  expect_true(recovered.quarantine_path && std::filesystem::exists(*recovered.quarantine_path),
              "corrupt bytes quarantined");
  if (recovered.quarantine_path) {
    expect_equal(
        read_bytes(*recovered.quarantine_path),
        std::vector<char>({'n', 'o', 't', ' ', 'a', ' ', 'c', 'a', 't', 'a', 'l', 'o', 'g'}),
        "quarantine preserves original corrupt bytes");
  }
  expect_true(store.load_or_create().succeeded(), "replacement empty catalog is valid");

  {
    std::ofstream corrupt_again(catalog_path, std::ios::binary | std::ios::trunc);
    corrupt_again << "bad again";
  }
  const auto second = store.load_or_create();
  expect_true(second.quarantine_path && second.quarantine_path != recovered.quarantine_path,
              "quarantine names never overwrite prior recovery");
}

}  // namespace

int main() {
  missing_catalog_is_created_and_then_loaded();
  valid_catalog_round_trips_and_invalid_save_preserves_it();
  corrupt_catalog_is_quarantined_without_overwrite();

  if (failures == 0) {
    std::cout << "All Naddle catalog storage recovery tests passed.\n";
    return EXIT_SUCCESS;
  }
  std::cerr << failures << " catalog storage recovery test(s) failed.\n";
  return EXIT_FAILURE;
}
