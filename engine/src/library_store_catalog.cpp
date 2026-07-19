#include <algorithm>
#include <limits>
#include <naddle/library/catalog.hpp>
#include <ranges>
#include <set>
#include <utility>

namespace naddle::library {
namespace {

[[nodiscard]] auto find_clip(std::vector<ClipRecord>& clips, const ClipId& id) {
  return std::ranges::lower_bound(clips, id, {}, &ClipRecord::id);
}

[[nodiscard]] auto find_clip(const std::vector<ClipRecord>& clips, const ClipId& id) {
  return std::ranges::lower_bound(clips, id, {}, &ClipRecord::id);
}

}  // namespace

bool CatalogMutationResult::committed() const {
  return mutation == CatalogMutation::inserted || mutation == CatalogMutation::updated ||
         mutation == CatalogMutation::removed;
}

bool ClipCatalog::advance_revision() {
  if (revision_ == std::numeric_limits<std::uint64_t>::max()) {
    return false;
  }
  ++revision_;
  return true;
}

CatalogMutationResult ClipCatalog::upsert(ClipRecord clip) {
  std::vector<ValidationIssue> issues = validate_clip(clip);
  if (!issues.empty()) {
    return CatalogMutationResult{.mutation = CatalogMutation::rejected,
                                 .revision = revision(),
                                 .validation_issues = std::move(issues),
                                 .detail = "Clip validation failed."};
  }

  std::lock_guard lock(mutex_);
  auto found = find_clip(clips_, clip.id);
  if (found != clips_.end() && found->id == clip.id && *found == clip) {
    return CatalogMutationResult{.mutation = CatalogMutation::unchanged, .revision = revision_};
  }
  if (!advance_revision()) {
    return CatalogMutationResult{.mutation = CatalogMutation::rejected,
                                 .revision = revision_,
                                 .detail = "Catalog revision is exhausted."};
  }
  if (found != clips_.end() && found->id == clip.id) {
    *found = std::move(clip);
    return CatalogMutationResult{.mutation = CatalogMutation::updated, .revision = revision_};
  }
  clips_.insert(found, std::move(clip));
  return CatalogMutationResult{.mutation = CatalogMutation::inserted, .revision = revision_};
}

CatalogMutationResult ClipCatalog::remove(const ClipId& id) {
  std::lock_guard lock(mutex_);
  const auto found = find_clip(clips_, id);
  if (found == clips_.end() || found->id != id) {
    return CatalogMutationResult{.mutation = CatalogMutation::unchanged, .revision = revision_};
  }
  if (!advance_revision()) {
    return CatalogMutationResult{.mutation = CatalogMutation::rejected,
                                 .revision = revision_,
                                 .detail = "Catalog revision is exhausted."};
  }
  clips_.erase(found);
  return CatalogMutationResult{.mutation = CatalogMutation::removed, .revision = revision_};
}

CatalogMutationResult ClipCatalog::restore(const CatalogSnapshot& snapshot) {
  std::vector<CatalogValidationIssue> issues = validate_catalog_snapshot(snapshot);
  if (!issues.empty()) {
    return CatalogMutationResult{.mutation = CatalogMutation::rejected,
                                 .revision = revision(),
                                 .catalog_validation_issues = std::move(issues),
                                 .detail = "Persisted catalog validation failed."};
  }

  std::vector<ClipRecord> sorted = snapshot.clips;
  std::ranges::sort(sorted, {}, &ClipRecord::id);
  std::lock_guard lock(mutex_);
  if (snapshot.revision < revision_) {
    return CatalogMutationResult{.mutation = CatalogMutation::rejected,
                                 .revision = revision_,
                                 .detail = "Persisted revision would move the catalog backward."};
  }
  if (snapshot.revision == revision_ && sorted == clips_) {
    return CatalogMutationResult{.mutation = CatalogMutation::unchanged, .revision = revision_};
  }
  if (snapshot.revision == revision_) {
    return CatalogMutationResult{
        .mutation = CatalogMutation::rejected,
        .revision = revision_,
        .detail = "The same catalog revision cannot represent different content."};
  }
  clips_ = std::move(sorted);
  revision_ = snapshot.revision;
  return CatalogMutationResult{.mutation = CatalogMutation::updated, .revision = revision_};
}

CatalogSnapshot ClipCatalog::snapshot() const {
  std::lock_guard lock(mutex_);
  return CatalogSnapshot{.revision = revision_, .clips = clips_};
}

std::vector<ClipId> ClipCatalog::query(const ClipQuery& query) const {
  std::lock_guard lock(mutex_);
  return query_clips(clips_, query);
}

std::optional<ClipRecord> ClipCatalog::find(const ClipId& id) const {
  std::lock_guard lock(mutex_);
  const auto found = find_clip(clips_, id);
  if (found == clips_.end() || found->id != id) {
    return std::nullopt;
  }
  return *found;
}

std::uint64_t ClipCatalog::revision() const {
  std::lock_guard lock(mutex_);
  return revision_;
}

std::size_t ClipCatalog::size() const {
  std::lock_guard lock(mutex_);
  return clips_.size();
}

std::vector<CatalogValidationIssue> validate_catalog_snapshot(const CatalogSnapshot& snapshot) {
  std::vector<CatalogValidationIssue> issues;
  if (snapshot.clips.size() > maximum_catalog_clips) {
    issues.push_back(CatalogValidationIssue{
        .code = CatalogValidationCode::too_many_clips,
        .field = "clips",
        .message = "Catalog exceeds the 100,000 clip limit.",
    });
  }
  std::set<ClipId> ids;
  for (std::size_t index = 0; index < snapshot.clips.size(); ++index) {
    auto clip_issues = validate_clip(snapshot.clips[index]);
    for (auto& issue : clip_issues) {
      issues.push_back(CatalogValidationIssue{
          .code = CatalogValidationCode::invalid_clip,
          .field = "clips[" + std::to_string(index) + "]." + issue.field,
          .message = std::move(issue.message),
      });
    }
    if (!ids.insert(snapshot.clips[index].id).second) {
      issues.push_back(CatalogValidationIssue{
          .code = CatalogValidationCode::duplicate_clip_id,
          .field = "clips[" + std::to_string(index) + "].id",
          .message = "Catalog clip IDs must be unique.",
      });
    }
  }
  if (!snapshot.clips.empty() && snapshot.revision == 0) {
    issues.push_back(CatalogValidationIssue{
        .code = CatalogValidationCode::invalid_revision,
        .field = "revision",
        .message = "A non-empty catalog requires a nonzero revision.",
    });
  }
  return issues;
}

std::string_view to_string(const CatalogValidationCode code) {
  switch (code) {
    case CatalogValidationCode::invalid_clip:
      return "invalid clip";
    case CatalogValidationCode::duplicate_clip_id:
      return "duplicate clip ID";
    case CatalogValidationCode::invalid_revision:
      return "invalid revision";
    case CatalogValidationCode::too_many_clips:
      return "too many clips";
    default:
      return "unknown";
  }
}

std::string_view to_string(const CatalogMutation mutation) {
  switch (mutation) {
    case CatalogMutation::inserted:
      return "inserted";
    case CatalogMutation::updated:
      return "updated";
    case CatalogMutation::removed:
      return "removed";
    case CatalogMutation::unchanged:
      return "unchanged";
    case CatalogMutation::rejected:
      return "rejected";
    default:
      return "unknown";
  }
}

}  // namespace naddle::library
