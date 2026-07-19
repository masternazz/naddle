#pragma once

#include <cstdint>
#include <filesystem>
#include <naddle/library/model.hpp>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace naddle::library {

struct ObservedMediaFile {
  std::filesystem::path path;
  std::uint64_t size_bytes{};
  // Supplied only when a sidecar or filename parser can establish an ID without decoding media.
  std::optional<ClipId> embedded_clip_id;

  bool operator==(const ObservedMediaFile&) const = default;
};

enum class ReconciliationActionKind {
  review_conflict,
  relocate_media,
  mark_available,
  update_media_size,
  mark_missing,
  import_orphan,
};

enum class ReconciliationReason {
  ambiguous_catalog_path,
  duplicate_observed_path,
  duplicate_embedded_id,
  conflicting_embedded_id,
  invalid_observed_path,
  moved_file_with_stable_id,
  file_became_available,
  file_size_changed,
  catalog_file_not_observed,
  uncataloged_file,
};

struct ReconciliationAction {
  ReconciliationActionKind kind{ReconciliationActionKind::review_conflict};
  // Target catalog ID, or suggested stable ID for an orphan when one was observed.
  std::optional<ClipId> clip_id;
  std::filesystem::path path;
  std::optional<std::filesystem::path> previous_path;
  std::uint64_t observed_size_bytes{};
  ReconciliationReason reason{ReconciliationReason::invalid_observed_path};

  bool operator==(const ReconciliationAction&) const = default;
};

struct ReconciliationPlan {
  // Actions are sorted into a stable order and contain no filesystem mutations themselves.
  std::vector<ReconciliationAction> actions;

  bool operator==(const ReconciliationPlan&) const = default;
};

// Windows library paths are compared lexically, separator-normalized, and ASCII case-insensitively.
// No filesystem access or canonical/symlink resolution occurs in this pure planning function.
[[nodiscard]] std::string canonical_path_key(const std::filesystem::path& path);
[[nodiscard]] ReconciliationPlan plan_reconciliation(
    std::span<const ClipRecord> catalog, std::span<const ObservedMediaFile> observed_files);

[[nodiscard]] std::string_view to_string(ReconciliationActionKind kind);
[[nodiscard]] std::string_view to_string(ReconciliationReason reason);

}  // namespace naddle::library
