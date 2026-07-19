#include <Windows.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <naddle/library/catalog_store.hpp>
#include <string>

namespace {

using namespace std::chrono_literals;

[[nodiscard]] naddle::library::ClipRecord make_clip(const std::filesystem::path& media_path) {
  using namespace naddle::library;
  const Timestamp captured{100s};
  return ClipRecord{
      .id = *ClipId::parse("00000000-0000-0000-0000-000000000001"),
      .title = "Catalog diagnostic clip",
      .media_path = media_path,
      .media_size_bytes = 16,
      .duration = 45s,
      .game_id = "diagnostic",
      .game_name = "Diagnostic Game",
      .captured_at = captured,
      .saved_at = captured + 45s,
      .last_modified_at = captured + 45s,
      .tags = {"diagnostic"},
      .favorite = true,
      .media_health = MediaHealth::available,
      .edits = NonDestructiveEdits{.trim_out = 45s},
  };
}

}  // namespace

int main() {
  using namespace naddle::library;
  const std::filesystem::path temporary =
      std::filesystem::temp_directory_path() /
      ("naddle-catalog-doctor-" + std::to_string(GetCurrentProcessId()));
  std::error_code cleanup_error;
  std::filesystem::remove_all(temporary, cleanup_error);
  std::filesystem::create_directories(temporary);

  const auto media_path = temporary / "preserved-media.mkv";
  {
    std::ofstream media(media_path, std::ios::binary);
    media << "diagnostic media";
  }
  CatalogStore store(temporary / "catalog.nadc");
  const auto created = store.load_or_create();
  std::cout << "Missing recovery: " << to_string(created.state) << '\n';

  ClipCatalog catalog;
  const auto inserted = catalog.upsert(make_clip(media_path));
  std::cout << "Upsert: " << to_string(inserted.mutation) << ", revision " << inserted.revision
            << '\n';
  const auto saved = store.save(catalog.snapshot());
  const auto loaded = store.load_or_create();
  std::cout << "Atomic save: " << (saved.saved ? "passed" : saved.detail) << '\n'
            << "Round trip: "
            << (loaded.snapshot && *loaded.snapshot == catalog.snapshot() ? "passed" : "failed")
            << '\n';

  {
    std::ofstream corrupt(store.path(), std::ios::binary | std::ios::trunc);
    corrupt << "intentional doctor corruption";
  }
  const auto recovered = store.load_or_create();
  std::cout << "Corrupt recovery: " << to_string(recovered.state) << '\n';
  if (recovered.quarantine_path) {
    std::cout << "Quarantine: " << recovered.quarantine_path->string() << '\n';
  }
  const bool passed = created.succeeded() && inserted.committed() && saved.saved &&
                      loaded.succeeded() && recovered.succeeded() &&
                      recovered.state == CatalogLoadState::quarantined_corrupt &&
                      std::filesystem::exists(media_path);
  std::cout << "Original media preserved: " << (std::filesystem::exists(media_path) ? "yes" : "no")
            << '\n'
            << "Catalog storage diagnostic: " << (passed ? "passed" : "failed") << '\n';

  std::filesystem::remove_all(temporary, cleanup_error);
  return passed ? EXIT_SUCCESS : EXIT_FAILURE;
}
