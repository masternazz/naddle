#pragma once

#include <naddle/library/model.hpp>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace naddle::library {

enum class ClipSortField {
  captured_at,
  saved_at,
  last_modified_at,
  title,
  game_name,
  duration,
  media_size,
};

enum class SortDirection {
  ascending,
  descending,
};

struct ClipQuery {
  // Whitespace-separated search terms are ANDed across title, game, tags, and filename.
  std::string search_text;
  std::vector<std::string> required_tags;
  std::optional<std::string> game_id;
  std::optional<bool> favorite;
  std::vector<MediaHealth> media_health;
  std::optional<Timestamp> captured_at_or_after;
  std::optional<Timestamp> captured_before;
  ClipSortField sort_field{ClipSortField::captured_at};
  SortDirection sort_direction{SortDirection::descending};
};

// Returns IDs by value so results remain safe if a UI refresh replaces the source snapshot.
// Primary-field ties always use ascending ClipId, independent of the selected direction.
[[nodiscard]] std::vector<ClipId> query_clips(std::span<const ClipRecord> clips,
                                              const ClipQuery& query);

[[nodiscard]] std::string normalize_search_text(std::string_view text);
[[nodiscard]] std::string_view to_string(ClipSortField field);
[[nodiscard]] std::string_view to_string(SortDirection direction);

}  // namespace naddle::library
