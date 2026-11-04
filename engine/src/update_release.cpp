#include <naddle/update/release.hpp>

#include <array>
#include <charconv>
#include <string>

namespace naddle::update {
namespace {

[[nodiscard]] std::optional<std::array<unsigned int, 3>> parse_version(
    const std::string_view value) noexcept {
  std::array<unsigned int, 3> parts{};
  std::size_t start = 0;
  for (std::size_t index = 0; index < parts.size(); ++index) {
    const std::size_t end = value.find('.', start);
    if ((index < parts.size() - 1 && end == std::string_view::npos) ||
        (index == parts.size() - 1 && end != std::string_view::npos) || end == start) {
      return std::nullopt;
    }
    const std::string_view text = value.substr(start, (end == std::string_view::npos ? value.size() : end) - start);
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), parts[index]);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size()) return std::nullopt;
    start = end + 1;
  }
  return parts;
}

}  // namespace

std::optional<int> compare_versions(const std::string_view left, const std::string_view right) noexcept {
  const auto parsed_left = parse_version(left);
  const auto parsed_right = parse_version(right);
  if (!parsed_left || !parsed_right) return std::nullopt;
  if (*parsed_left < *parsed_right) return -1;
  if (*parsed_right < *parsed_left) return 1;
  return 0;
}

UpdateDirection select_direction(const std::string_view installed, const std::string_view selected) noexcept {
  const auto comparison = compare_versions(installed, selected);
  if (!comparison) return UpdateDirection::invalid;
  if (*comparison < 0) return UpdateDirection::upgrade;
  if (*comparison > 0) return UpdateDirection::downgrade;
  return UpdateDirection::none;
}

std::optional<ReleaseMetadata> parse_github_release(const std::string_view response) noexcept {
  const auto field = [response](const std::string_view key, const std::size_t offset = 0) {
    const std::string needle = "\"" + std::string(key) + "\":\"";
    const std::size_t start = response.find(needle, offset);
    if (start == std::string_view::npos) return std::string{};
    const std::size_t value = start + needle.size();
    const std::size_t end = response.find('"', value);
    return end == std::string_view::npos ? std::string{} : std::string(response.substr(value, end - value));
  };

  const std::string version = field("tag_name");
  const std::string notes_url = field("html_url");
  if (!compare_versions(version, version).has_value() || notes_url.empty()) return std::nullopt;
  const std::string wanted = "Naddle-" + version + ".zip";
  std::size_t offset = 0;
  while (true) {
    const std::size_t name = response.find("\"name\":\"", offset);
    if (name == std::string_view::npos) return std::nullopt;
    const std::string asset_name = field("name", name);
    if (asset_name == wanted) {
      const std::size_t asset_end = response.find('}', name);
      const std::string package_url = field("browser_download_url", name);
      if (!package_url.empty() && (asset_end == std::string_view::npos ||
                                   response.find("\"browser_download_url\":\"", name) < asset_end)) {
        return ReleaseMetadata{.version = version, .notes_url = notes_url, .package_url = package_url};
      }
      return std::nullopt;
    }
    offset = name + 1;
  }
}

}  // namespace naddle::update
