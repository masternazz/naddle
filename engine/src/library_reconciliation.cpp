#include <algorithm>
#include <cctype>
#include <map>
#include <naddle/library/reconciliation.hpp>
#include <ranges>
#include <set>
#include <tuple>

namespace naddle::library {
namespace {

struct IndexedObservation {
  const ObservedMediaFile* file{};
  std::string path_key;
  bool consumed{};
};

[[nodiscard]] std::string optional_id_value(const std::optional<ClipId>& id) {
  return id ? id->value() : std::string{};
}

void append_action(ReconciliationPlan& plan, const ReconciliationActionKind kind,
                   std::optional<ClipId> clip_id, const std::filesystem::path& path,
                   const std::uint64_t size, const ReconciliationReason reason,
                   std::optional<std::filesystem::path> previous_path = std::nullopt) {
  plan.actions.push_back(ReconciliationAction{
      .kind = kind,
      .clip_id = std::move(clip_id),
      .path = path,
      .previous_path = std::move(previous_path),
      .observed_size_bytes = size,
      .reason = reason,
  });
}

[[nodiscard]] IndexedObservation* select_exact_id_match(
    std::vector<IndexedObservation>& observations, const ClipRecord& clip,
    const std::string& catalog_path_key) {
  for (auto& observation : observations) {
    if (observation.consumed || !observation.file->embedded_clip_id ||
        *observation.file->embedded_clip_id != clip.id) {
      continue;
    }
    if (observation.path_key == catalog_path_key) {
      return &observation;
    }
  }
  return nullptr;
}

[[nodiscard]] IndexedObservation* select_moved_id_match(
    std::vector<IndexedObservation>& observations, const ClipRecord& clip) {
  const auto found = std::ranges::find_if(observations, [&clip](const auto& observation) {
    return !observation.consumed && observation.file->embedded_clip_id &&
           *observation.file->embedded_clip_id == clip.id;
  });
  return found == observations.end() ? nullptr : &*found;
}

[[nodiscard]] IndexedObservation* select_unambiguous_path_match(
    std::vector<IndexedObservation>& observations, const std::string& catalog_path_key) {
  const auto found =
      std::ranges::find_if(observations, [&catalog_path_key](const auto& observation) {
        return !observation.consumed && !observation.file->embedded_clip_id &&
               observation.path_key == catalog_path_key;
      });
  return found == observations.end() ? nullptr : &*found;
}

void sort_plan(ReconciliationPlan& plan) {
  std::ranges::sort(plan.actions, [](const auto& left, const auto& right) {
    return std::tuple(left.kind, optional_id_value(left.clip_id), canonical_path_key(left.path),
                      left.previous_path ? canonical_path_key(*left.previous_path) : std::string{},
                      left.observed_size_bytes, left.reason) <
           std::tuple(
               right.kind, optional_id_value(right.clip_id), canonical_path_key(right.path),
               right.previous_path ? canonical_path_key(*right.previous_path) : std::string{},
               right.observed_size_bytes, right.reason);
  });
}

}  // namespace

std::string canonical_path_key(const std::filesystem::path& path) {
  std::string key = path.lexically_normal().generic_string();
  std::ranges::transform(key, key.begin(), [](const unsigned char character) {
    return character >= 'A' && character <= 'Z' ? static_cast<char>(character - 'A' + 'a')
                                                : static_cast<char>(character);
  });
  return key;
}

ReconciliationPlan plan_reconciliation(const std::span<const ClipRecord> catalog,
                                       const std::span<const ObservedMediaFile> observed_files) {
  ReconciliationPlan plan;

  std::vector<const ClipRecord*> sorted_catalog;
  sorted_catalog.reserve(catalog.size());
  for (const auto& clip : catalog) {
    sorted_catalog.push_back(&clip);
  }
  std::ranges::sort(sorted_catalog, {}, [](const ClipRecord* clip) { return clip->id; });

  std::vector<IndexedObservation> observations;
  observations.reserve(observed_files.size());
  for (const auto& file : observed_files) {
    observations.push_back(
        IndexedObservation{.file = &file, .path_key = canonical_path_key(file.path)});
  }
  std::ranges::sort(observations, [](const auto& left, const auto& right) {
    return std::tuple(left.path_key, optional_id_value(left.file->embedded_clip_id),
                      left.file->size_bytes) <
           std::tuple(right.path_key, optional_id_value(right.file->embedded_clip_id),
                      right.file->size_bytes);
  });

  std::map<std::string, std::size_t> catalog_path_counts;
  std::map<std::string, std::size_t> observation_path_counts;
  std::set<ClipId> catalog_ids;
  for (const auto* clip : sorted_catalog) {
    ++catalog_path_counts[canonical_path_key(clip->media_path)];
    catalog_ids.insert(clip->id);
  }
  for (const auto& observation : observations) {
    ++observation_path_counts[observation.path_key];
  }

  for (const auto* clip : sorted_catalog) {
    const std::string catalog_path_key = canonical_path_key(clip->media_path);
    IndexedObservation* match = select_exact_id_match(observations, *clip, catalog_path_key);
    bool path_is_ambiguous = false;
    if (match == nullptr) {
      path_is_ambiguous = catalog_path_counts[catalog_path_key] > 1 ||
                          observation_path_counts[catalog_path_key] > 1;
      if (!path_is_ambiguous) {
        match = select_unambiguous_path_match(observations, catalog_path_key);
      }
    }
    if (match == nullptr && !path_is_ambiguous) {
      match = select_moved_id_match(observations, *clip);
    }

    if (match == nullptr && path_is_ambiguous) {
      append_action(plan, ReconciliationActionKind::review_conflict, clip->id, clip->media_path,
                    clip->media_size_bytes, ReconciliationReason::ambiguous_catalog_path);
      continue;
    }
    if (match == nullptr) {
      if (clip->media_health != MediaHealth::missing) {
        append_action(plan, ReconciliationActionKind::mark_missing, clip->id, clip->media_path,
                      clip->media_size_bytes, ReconciliationReason::catalog_file_not_observed);
      }
      continue;
    }

    match->consumed = true;
    if (match->path_key != catalog_path_key) {
      append_action(plan, ReconciliationActionKind::relocate_media, clip->id, match->file->path,
                    match->file->size_bytes, ReconciliationReason::moved_file_with_stable_id,
                    clip->media_path);
    }
    if (clip->media_health == MediaHealth::missing) {
      append_action(plan, ReconciliationActionKind::mark_available, clip->id, match->file->path,
                    match->file->size_bytes, ReconciliationReason::file_became_available);
    }
    if (clip->media_size_bytes != match->file->size_bytes) {
      append_action(plan, ReconciliationActionKind::update_media_size, clip->id, match->file->path,
                    match->file->size_bytes, ReconciliationReason::file_size_changed);
    }
  }

  for (const auto& observation : observations) {
    if (observation.consumed) {
      continue;
    }
    const bool known_embedded_id = observation.file->embedded_clip_id &&
                                   catalog_ids.contains(*observation.file->embedded_clip_id);
    const bool known_path = catalog_path_counts.contains(observation.path_key);
    const bool duplicate_path = observation_path_counts[observation.path_key] > 1;
    if (observation.path_key.empty()) {
      append_action(plan, ReconciliationActionKind::review_conflict,
                    observation.file->embedded_clip_id, observation.file->path,
                    observation.file->size_bytes, ReconciliationReason::invalid_observed_path);
    } else if (known_embedded_id) {
      append_action(plan, ReconciliationActionKind::review_conflict,
                    observation.file->embedded_clip_id, observation.file->path,
                    observation.file->size_bytes, ReconciliationReason::duplicate_embedded_id);
    } else if (known_path) {
      append_action(plan, ReconciliationActionKind::review_conflict,
                    observation.file->embedded_clip_id, observation.file->path,
                    observation.file->size_bytes, ReconciliationReason::conflicting_embedded_id);
    } else if (duplicate_path) {
      append_action(plan, ReconciliationActionKind::review_conflict,
                    observation.file->embedded_clip_id, observation.file->path,
                    observation.file->size_bytes, ReconciliationReason::duplicate_observed_path);
    } else {
      append_action(plan, ReconciliationActionKind::import_orphan,
                    observation.file->embedded_clip_id, observation.file->path,
                    observation.file->size_bytes, ReconciliationReason::uncataloged_file);
    }
  }

  sort_plan(plan);
  return plan;
}

std::string_view to_string(const ReconciliationActionKind kind) {
  switch (kind) {
    case ReconciliationActionKind::review_conflict:
      return "review conflict";
    case ReconciliationActionKind::relocate_media:
      return "relocate media";
    case ReconciliationActionKind::mark_available:
      return "mark available";
    case ReconciliationActionKind::update_media_size:
      return "update media size";
    case ReconciliationActionKind::mark_missing:
      return "mark missing";
    case ReconciliationActionKind::import_orphan:
      return "import orphan";
    default:
      return "unknown";
  }
}

std::string_view to_string(const ReconciliationReason reason) {
  switch (reason) {
    case ReconciliationReason::ambiguous_catalog_path:
      return "ambiguous catalog path";
    case ReconciliationReason::duplicate_observed_path:
      return "duplicate observed path";
    case ReconciliationReason::duplicate_embedded_id:
      return "duplicate embedded clip ID";
    case ReconciliationReason::conflicting_embedded_id:
      return "path conflicts with embedded clip ID";
    case ReconciliationReason::invalid_observed_path:
      return "invalid observed path";
    case ReconciliationReason::moved_file_with_stable_id:
      return "stable clip ID found at a new path";
    case ReconciliationReason::file_became_available:
      return "missing file became available";
    case ReconciliationReason::file_size_changed:
      return "observed file size changed";
    case ReconciliationReason::catalog_file_not_observed:
      return "catalog file was not observed";
    case ReconciliationReason::uncataloged_file:
      return "file is not in the catalog";
    default:
      return "unknown";
  }
}

}  // namespace naddle::library
