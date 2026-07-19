#pragma once

#include <cstdint>
#include <mutex>
#include <naddle/library/model.hpp>
#include <naddle/library/query.hpp>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace naddle::library {

inline constexpr std::size_t maximum_catalog_clips = 100'000;

struct CatalogSnapshot {
  std::uint64_t revision{};
  std::vector<ClipRecord> clips;

  bool operator==(const CatalogSnapshot&) const = default;
};

enum class CatalogValidationCode {
  invalid_clip,
  duplicate_clip_id,
  invalid_revision,
  too_many_clips,
};

struct CatalogValidationIssue {
  CatalogValidationCode code{CatalogValidationCode::invalid_clip};
  std::string field;
  std::string message;

  bool operator==(const CatalogValidationIssue&) const = default;
};

enum class CatalogMutation {
  inserted,
  updated,
  removed,
  unchanged,
  rejected,
};

struct CatalogMutationResult {
  CatalogMutation mutation{CatalogMutation::rejected};
  std::uint64_t revision{};
  std::vector<ValidationIssue> validation_issues;
  std::vector<CatalogValidationIssue> catalog_validation_issues;
  std::string detail;

  [[nodiscard]] bool committed() const;
};

class ClipCatalog final {
 public:
  ClipCatalog() = default;

  ClipCatalog(const ClipCatalog&) = delete;
  ClipCatalog& operator=(const ClipCatalog&) = delete;
  ClipCatalog(ClipCatalog&&) = delete;
  ClipCatalog& operator=(ClipCatalog&&) = delete;

  [[nodiscard]] CatalogMutationResult upsert(ClipRecord clip);
  [[nodiscard]] CatalogMutationResult remove(const ClipId& id);

  // Imports a validated persisted snapshot. Revisions may only move forward. An identical snapshot
  // at the current revision is accepted as unchanged.
  [[nodiscard]] CatalogMutationResult restore(const CatalogSnapshot& snapshot);

  [[nodiscard]] CatalogSnapshot snapshot() const;
  [[nodiscard]] std::vector<ClipId> query(const ClipQuery& query) const;
  [[nodiscard]] std::optional<ClipRecord> find(const ClipId& id) const;
  [[nodiscard]] std::uint64_t revision() const;
  [[nodiscard]] std::size_t size() const;

 private:
  [[nodiscard]] bool advance_revision();

  mutable std::mutex mutex_;
  std::uint64_t revision_{};
  std::vector<ClipRecord> clips_;
};

[[nodiscard]] std::vector<CatalogValidationIssue> validate_catalog_snapshot(
    const CatalogSnapshot& snapshot);
[[nodiscard]] std::string_view to_string(CatalogMutation mutation);
[[nodiscard]] std::string_view to_string(CatalogValidationCode code);

}  // namespace naddle::library
