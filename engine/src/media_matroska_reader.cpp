#include <bit>
#include <cstdio>
#include <naddle/media/matroska_reader.hpp>
#include <optional>
#include <span>
#include <system_error>
#include <utility>

namespace naddle::media {
namespace {

struct Element {
  std::uint32_t id{};
  std::size_t content{};
  std::size_t end{};
};

[[nodiscard]] std::size_t vint_length(const std::uint8_t first, const std::size_t maximum) {
  for (std::size_t length = 1; length <= maximum; ++length) {
    if ((first & (std::uint8_t{0x80} >> (length - 1))) != 0) {
      return length;
    }
  }
  return 0;
}

// Reads one EBML element header starting at cursor, advancing cursor past the element's payload.
[[nodiscard]] std::optional<Element> read_element(const std::span<const std::byte> bytes,
                                                  std::size_t& cursor, const std::size_t parent_end) {
  if (cursor >= parent_end || parent_end > bytes.size()) {
    return std::nullopt;
  }
  const std::size_t id_length = vint_length(std::to_integer<std::uint8_t>(bytes[cursor]), 4);
  if (id_length == 0 || cursor + id_length > parent_end) {
    return std::nullopt;
  }
  std::uint32_t id = 0;
  for (std::size_t index = 0; index < id_length; ++index) {
    id = (id << 8) | std::to_integer<std::uint8_t>(bytes[cursor + index]);
  }
  cursor += id_length;
  if (cursor >= parent_end) {
    return std::nullopt;
  }
  const std::uint8_t first_size = std::to_integer<std::uint8_t>(bytes[cursor]);
  const std::size_t size_length = vint_length(first_size, 8);
  if (size_length == 0 || cursor + size_length > parent_end) {
    return std::nullopt;
  }
  const std::uint8_t value_mask =
      static_cast<std::uint8_t>((std::uint8_t{1} << (8 - size_length)) - 1);
  std::uint64_t size = first_size & value_mask;
  for (std::size_t index = 1; index < size_length; ++index) {
    size = (size << 8) | std::to_integer<std::uint8_t>(bytes[cursor + index]);
  }
  const std::uint64_t unknown_value = (std::uint64_t{1} << (7 * size_length)) - 1;
  if (size == unknown_value) {
    return std::nullopt;
  }
  cursor += size_length;
  if (size > parent_end - cursor) {
    return std::nullopt;
  }
  const std::size_t content = cursor;
  cursor = content + static_cast<std::size_t>(size);
  return Element{.id = id, .content = content, .end = cursor};
}

[[nodiscard]] std::uint64_t read_uint(const std::span<const std::byte> bytes,
                                      const Element& element) {
  std::uint64_t value = 0;
  for (std::size_t position = element.content; position < element.end; ++position) {
    value = (value << 8) | std::to_integer<std::uint8_t>(bytes[position]);
  }
  return value;
}

[[nodiscard]] double read_float(const std::span<const std::byte> bytes, const Element& element) {
  const std::size_t length = element.end - element.content;
  if (length == 8) {
    std::uint64_t encoded = 0;
    for (std::size_t position = element.content; position < element.end; ++position) {
      encoded = (encoded << 8) | std::to_integer<std::uint8_t>(bytes[position]);
    }
    return std::bit_cast<double>(encoded);
  }
  if (length == 4) {
    std::uint32_t encoded = 0;
    for (std::size_t position = element.content; position < element.end; ++position) {
      encoded = (encoded << 8) | std::to_integer<std::uint8_t>(bytes[position]);
    }
    return static_cast<double>(std::bit_cast<float>(encoded));
  }
  return 0.0;
}

[[nodiscard]] std::string read_string(const std::span<const std::byte> bytes,
                                      const Element& element) {
  std::string value;
  for (std::size_t position = element.content; position < element.end; ++position) {
    const char character = static_cast<char>(std::to_integer<unsigned char>(bytes[position]));
    if (character == '\0') {
      break;
    }
    value.push_back(character);
  }
  return value;
}

void parse_track_entry(const std::span<const std::byte> bytes, const Element& entry,
                       std::vector<ReaderTrack>& tracks) {
  ReaderTrack track;
  std::size_t cursor = entry.content;
  while (cursor < entry.end) {
    const auto child = read_element(bytes, cursor, entry.end);
    if (!child.has_value()) {
      return;
    }
    switch (child->id) {
      case 0xD7:
        track.number = read_uint(bytes, *child);
        break;
      case 0x83:
        track.type = static_cast<std::uint8_t>(read_uint(bytes, *child));
        break;
      case 0x86:
        track.codec_id = read_string(bytes, *child);
        break;
      case 0x536E:
        track.name = read_string(bytes, *child);
        break;
      case 0x63A2:
        track.codec_private.assign(bytes.begin() + static_cast<std::ptrdiff_t>(child->content),
                                   bytes.begin() + static_cast<std::ptrdiff_t>(child->end));
        break;
      case 0xE0: {  // Video settings.
        std::size_t video_cursor = child->content;
        while (video_cursor < child->end) {
          const auto property = read_element(bytes, video_cursor, child->end);
          if (!property.has_value()) {
            break;
          }
          if (property->id == 0xB0) {
            track.pixel_width = static_cast<std::uint32_t>(read_uint(bytes, *property));
          } else if (property->id == 0xBA) {
            track.pixel_height = static_cast<std::uint32_t>(read_uint(bytes, *property));
          }
        }
        break;
      }
      case 0xE1: {  // Audio settings.
        std::size_t audio_cursor = child->content;
        while (audio_cursor < child->end) {
          const auto property = read_element(bytes, audio_cursor, child->end);
          if (!property.has_value()) {
            break;
          }
          if (property->id == 0xB5) {
            track.sample_rate = static_cast<std::uint32_t>(read_float(bytes, *property));
          } else if (property->id == 0x9F) {
            track.channel_count = static_cast<std::uint16_t>(read_uint(bytes, *property));
          } else if (property->id == 0x6264) {
            track.bit_depth = static_cast<std::uint16_t>(read_uint(bytes, *property));
          }
        }
        break;
      }
      default:
        break;
    }
  }
  tracks.push_back(std::move(track));
}

[[nodiscard]] bool parse_cluster(const std::span<const std::byte> bytes, const Element& cluster,
                                 const std::uint64_t timestamp_scale_ns, MatroskaContents& contents,
                                 std::string& error) {
  std::uint64_t cluster_timestamp = 0;
  std::size_t cursor = cluster.content;
  while (cursor < cluster.end) {
    const auto child = read_element(bytes, cursor, cluster.end);
    if (!child.has_value()) {
      error = "A cluster child element is malformed.";
      return false;
    }
    if (child->id == 0xE7) {
      cluster_timestamp = read_uint(bytes, *child);
    } else if (child->id == 0xA3) {  // SimpleBlock.
      std::size_t block_cursor = child->content;
      if (block_cursor >= child->end) {
        error = "An empty SimpleBlock was found.";
        return false;
      }
      const std::size_t track_length =
          vint_length(std::to_integer<std::uint8_t>(bytes[block_cursor]), 8);
      if (track_length == 0 || block_cursor + track_length + 3 > child->end) {
        error = "A SimpleBlock header is truncated.";
        return false;
      }
      const std::uint8_t track_mask =
          static_cast<std::uint8_t>((std::uint8_t{1} << (8 - track_length)) - 1);
      std::uint64_t track_number =
          std::to_integer<std::uint8_t>(bytes[block_cursor]) & track_mask;
      for (std::size_t index = 1; index < track_length; ++index) {
        track_number = (track_number << 8) | std::to_integer<std::uint8_t>(bytes[block_cursor + index]);
      }
      block_cursor += track_length;
      const auto high = std::to_integer<std::uint8_t>(bytes[block_cursor]);
      const auto low = std::to_integer<std::uint8_t>(bytes[block_cursor + 1]);
      const auto relative = static_cast<std::int16_t>((high << 8) | low);
      const std::uint8_t flags = std::to_integer<std::uint8_t>(bytes[block_cursor + 2]);
      block_cursor += 3;
      if ((flags & 0x06) != 0) {  // Lacing bits.
        error = "Laced SimpleBlocks are not supported.";
        return false;
      }
      const std::int64_t absolute_units =
          static_cast<std::int64_t>(cluster_timestamp) + relative;
      ReaderBlock block;
      block.track_number = track_number;
      block.timestamp = std::chrono::nanoseconds{absolute_units *
                                                 static_cast<std::int64_t>(timestamp_scale_ns)};
      block.keyframe = (flags & 0x80) != 0;
      block.payload.assign(bytes.begin() + static_cast<std::ptrdiff_t>(block_cursor),
                           bytes.begin() + static_cast<std::ptrdiff_t>(child->end));
      contents.blocks.push_back(std::move(block));
    }
  }
  return true;
}

}  // namespace

MatroskaContents read_matroska_file(const std::filesystem::path& path,
                                    const std::uint64_t maximum_bytes) {
  MatroskaContents contents;

  std::error_code size_error;
  const auto size = std::filesystem::file_size(path, size_error);
  if (size_error) {
    contents.error = "The clip file could not be inspected.";
    return contents;
  }
  if (size > maximum_bytes) {
    contents.error = "The clip file is larger than the reader limit.";
    return contents;
  }

  std::FILE* file = nullptr;
  if (_wfopen_s(&file, path.wstring().c_str(), L"rb") != 0 || file == nullptr) {
    contents.error = "The clip file could not be opened.";
    return contents;
  }
  std::vector<std::byte> bytes(static_cast<std::size_t>(size));
  const std::size_t read = std::fread(bytes.data(), 1, bytes.size(), file);
  std::fclose(file);
  if (read != bytes.size()) {
    contents.error = "The clip file could not be fully read.";
    return contents;
  }

  const std::span<const std::byte> view(bytes);
  std::size_t cursor = 0;
  const auto header = read_element(view, cursor, bytes.size());
  if (!header.has_value() || header->id != 0x1A45DFA3) {
    contents.error = "The file is not a Matroska segment.";
    return contents;
  }
  const auto segment = read_element(view, cursor, bytes.size());
  if (!segment.has_value() || segment->id != 0x18538067) {
    contents.error = "The Matroska segment element is missing.";
    return contents;
  }

  std::size_t segment_cursor = segment->content;
  while (segment_cursor < segment->end) {
    const auto child = read_element(view, segment_cursor, segment->end);
    if (!child.has_value()) {
      contents.error = "A segment child element is malformed.";
      return contents;
    }
    if (child->id == 0x1549A966) {  // Info.
      std::size_t info_cursor = child->content;
      while (info_cursor < child->end) {
        const auto property = read_element(view, info_cursor, child->end);
        if (!property.has_value()) {
          break;
        }
        if (property->id == 0x2AD7B1) {
          contents.timestamp_scale_ns = read_uint(view, *property);
        }
      }
    } else if (child->id == 0x1654AE6B) {  // Tracks.
      std::size_t tracks_cursor = child->content;
      while (tracks_cursor < child->end) {
        const auto entry = read_element(view, tracks_cursor, child->end);
        if (!entry.has_value()) {
          break;
        }
        if (entry->id == 0xAE) {
          parse_track_entry(view, *entry, contents.tracks);
        }
      }
    } else if (child->id == 0x1F43B675) {  // Cluster.
      if (!parse_cluster(view, *child, contents.timestamp_scale_ns, contents, contents.error)) {
        return contents;
      }
    }
  }

  contents.ok = true;
  return contents;
}

}  // namespace naddle::media
