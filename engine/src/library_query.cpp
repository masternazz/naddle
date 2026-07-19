#include <algorithm>
#include <cctype>
#include <filesystem>
#include <naddle/library/query.hpp>
#include <ranges>
#include <tuple>

namespace naddle::library {
namespace {

[[nodiscard]] std::vector<std::string> search_terms(const std::string_view text) {
  const std::string normalized = normalize_search_text(text);
  std::vector<std::string> terms;
  std::size_t start = 0;
  while (start < normalized.size()) {
    const std::size_t end = normalized.find(' ', start);
    terms.push_back(normalized.substr(start, end - start));
    if (end == std::string::npos) {
      break;
    }
    start = end + 1;
  }
  return terms;
}

[[nodiscard]] std::string searchable_text(const ClipRecord& clip) {
  std::string text = clip.title + ' ' + clip.game_id + ' ' + clip.game_name + ' ' +
                     clip.media_path.filename().string();
  for (const auto& tag : clip.tags) {
    text += ' ';
    text += tag;
  }
  return normalize_search_text(text);
}

[[nodiscard]] bool contains_all_terms(const std::string& text,
                                      const std::vector<std::string>& terms) {
  return std::ranges::all_of(
      terms, [&text](const auto& term) { return text.find(term) != std::string::npos; });
}

[[nodiscard]] bool has_required_tags(const ClipRecord& clip,
                                     const std::vector<std::string>& required_tags) {
  return std::ranges::all_of(required_tags, [&clip](const auto& required_tag) {
    return std::ranges::find(clip.tags, required_tag) != clip.tags.end();
  });
}

[[nodiscard]] bool matches(const ClipRecord& clip, const ClipQuery& query,
                           const std::vector<std::string>& terms,
                           const std::vector<std::string>& required_tags) {
  if (!terms.empty() && !contains_all_terms(searchable_text(clip), terms)) {
    return false;
  }
  if (!has_required_tags(clip, required_tags)) {
    return false;
  }
  if (query.game_id && clip.game_id != *query.game_id) {
    return false;
  }
  if (query.favorite && clip.favorite != *query.favorite) {
    return false;
  }
  if (!query.media_health.empty() &&
      std::ranges::find(query.media_health, clip.media_health) == query.media_health.end()) {
    return false;
  }
  if (query.captured_at_or_after && clip.captured_at < *query.captured_at_or_after) {
    return false;
  }
  if (query.captured_before && clip.captured_at >= *query.captured_before) {
    return false;
  }
  return true;
}

template <typename Value>
[[nodiscard]] int compare_values(const Value& left, const Value& right) {
  if (left < right) {
    return -1;
  }
  if (right < left) {
    return 1;
  }
  return 0;
}

[[nodiscard]] int compare_primary(const ClipRecord& left, const ClipRecord& right,
                                  const ClipSortField field) {
  switch (field) {
    case ClipSortField::captured_at:
      return compare_values(left.captured_at, right.captured_at);
    case ClipSortField::saved_at:
      return compare_values(left.saved_at, right.saved_at);
    case ClipSortField::last_modified_at:
      return compare_values(left.last_modified_at, right.last_modified_at);
    case ClipSortField::title:
      return compare_values(normalize_search_text(left.title), normalize_search_text(right.title));
    case ClipSortField::game_name:
      return compare_values(normalize_search_text(left.game_name),
                            normalize_search_text(right.game_name));
    case ClipSortField::duration:
      return compare_values(left.duration, right.duration);
    case ClipSortField::media_size:
      return compare_values(left.media_size_bytes, right.media_size_bytes);
    default:
      return 0;
  }
}

}  // namespace

std::string normalize_search_text(const std::string_view text) {
  std::string normalized;
  normalized.reserve(text.size());
  bool previous_space = true;
  for (const unsigned char character : text) {
    if (std::isspace(character) != 0) {
      if (!previous_space) {
        normalized.push_back(' ');
      }
      previous_space = true;
      continue;
    }
    normalized.push_back(character >= 'A' && character <= 'Z'
                             ? static_cast<char>(character - 'A' + 'a')
                             : static_cast<char>(character));
    previous_space = false;
  }
  if (!normalized.empty() && normalized.back() == ' ') {
    normalized.pop_back();
  }
  return normalized;
}

std::vector<ClipId> query_clips(const std::span<const ClipRecord> clips, const ClipQuery& query) {
  const auto terms = search_terms(query.search_text);
  const auto required_tags = normalize_tags(query.required_tags);
  const bool required_tags_valid =
      std::ranges::all_of(query.required_tags, [](const std::string& tag) {
        return !normalize_tags(std::vector<std::string>{tag}).empty();
      });
  if (!required_tags_valid) {
    return {};
  }

  std::vector<const ClipRecord*> matches_query;
  matches_query.reserve(clips.size());
  for (const auto& clip : clips) {
    if (matches(clip, query, terms, required_tags)) {
      matches_query.push_back(&clip);
    }
  }

  std::ranges::sort(matches_query, [&query](const ClipRecord* left, const ClipRecord* right) {
    const int primary = compare_primary(*left, *right, query.sort_field);
    if (primary != 0) {
      return query.sort_direction == SortDirection::ascending ? primary < 0 : primary > 0;
    }
    return left->id < right->id;
  });

  std::vector<ClipId> result;
  result.reserve(matches_query.size());
  std::ranges::transform(matches_query, std::back_inserter(result),
                         [](const ClipRecord* clip) { return clip->id; });
  return result;
}

std::string_view to_string(const ClipSortField field) {
  switch (field) {
    case ClipSortField::captured_at:
      return "captured at";
    case ClipSortField::saved_at:
      return "saved at";
    case ClipSortField::last_modified_at:
      return "last modified";
    case ClipSortField::title:
      return "title";
    case ClipSortField::game_name:
      return "game";
    case ClipSortField::duration:
      return "duration";
    case ClipSortField::media_size:
      return "media size";
    default:
      return "unknown";
  }
}

std::string_view to_string(const SortDirection direction) {
  return direction == SortDirection::ascending ? "ascending" : "descending";
}

}  // namespace naddle::library
