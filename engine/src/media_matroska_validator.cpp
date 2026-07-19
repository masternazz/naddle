#include <naddle/media/matroska_validator.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <naddle/media/h264.hpp>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace naddle::media {
namespace {

constexpr std::uint64_t maximum_duration_ns = 24ULL * 60ULL * 60ULL * 1'000'000'000ULL;

struct Element {
  std::uint32_t id{};
  std::size_t content{};
  std::size_t end{};
};

struct Track {
  std::uint8_t number{};
  std::uint64_t uid{};
  std::uint8_t type{};
  std::string codec_id;
  std::size_t pcm_frame_bytes{};
  std::span<const std::byte> codec_private;
};

struct Block {
  std::span<const std::byte> payload;
};

[[nodiscard]] MatroskaValidationReport invalid(std::string detail) {
  return MatroskaValidationReport{.valid = false, .detail = std::move(detail)};
}

[[nodiscard]] std::size_t vint_length(const std::uint8_t first, const std::size_t maximum) {
  for (std::size_t length = 1; length <= maximum; ++length) {
    if ((first & (std::uint8_t{0x80} >> (length - 1))) != 0) {
      return length;
    }
  }
  return 0;
}

[[nodiscard]] std::optional<Element> read_element(const std::span<const std::byte> bytes,
                                                  std::size_t& cursor,
                                                  const std::size_t parent_end,
                                                  std::string& error) {
  if (cursor >= parent_end || parent_end > bytes.size()) {
    error = "Element begins outside its parent.";
    return std::nullopt;
  }
  const std::size_t id_length =
      vint_length(std::to_integer<std::uint8_t>(bytes[cursor]), 4);
  if (id_length == 0 || cursor + id_length > parent_end) {
    error = "EBML element ID is invalid or truncated.";
    return std::nullopt;
  }
  std::uint32_t id = 0;
  for (std::size_t index = 0; index < id_length; ++index) {
    id = (id << 8) | std::to_integer<std::uint8_t>(bytes[cursor + index]);
  }
  cursor += id_length;
  if (cursor >= parent_end) {
    error = "EBML element size is missing.";
    return std::nullopt;
  }
  const std::uint8_t first_size = std::to_integer<std::uint8_t>(bytes[cursor]);
  const std::size_t size_length = vint_length(first_size, 8);
  if (size_length == 0 || cursor + size_length > parent_end) {
    error = "EBML element size is invalid or truncated.";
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
    error = "Unknown-size EBML elements are not accepted for crash-safe segments.";
    return std::nullopt;
  }
  cursor += size_length;
  if (size > parent_end - cursor) {
    error = "EBML element payload exceeds its parent.";
    return std::nullopt;
  }
  const std::size_t content = cursor;
  const std::size_t end = content + static_cast<std::size_t>(size);
  cursor = end;
  return Element{.id = id, .content = content, .end = end};
}

[[nodiscard]] std::optional<std::uint64_t> read_uint(
    const std::span<const std::byte> bytes, const Element& element) {
  const std::size_t length = element.end - element.content;
  if (length == 0 || length > 8) {
    return std::nullopt;
  }
  std::uint64_t value = 0;
  for (std::size_t position = element.content; position < element.end; ++position) {
    value = (value << 8) | std::to_integer<std::uint8_t>(bytes[position]);
  }
  return value;
}

[[nodiscard]] std::optional<double> read_float64(const std::span<const std::byte> bytes,
                                                 const Element& element) {
  if (element.end - element.content != 8) {
    return std::nullopt;
  }
  std::uint64_t encoded = 0;
  for (std::size_t position = element.content; position < element.end; ++position) {
    encoded = (encoded << 8) | std::to_integer<std::uint8_t>(bytes[position]);
  }
  return std::bit_cast<double>(encoded);
}

[[nodiscard]] std::string read_string(const std::span<const std::byte> bytes,
                                      const Element& element) {
  std::string value;
  value.reserve(element.end - element.content);
  for (std::size_t position = element.content; position < element.end; ++position) {
    value.push_back(static_cast<char>(std::to_integer<unsigned char>(bytes[position])));
  }
  return value;
}

[[nodiscard]] bool valid_avcc_access_unit(const std::span<const std::byte> payload,
                                          bool& contains_idr) {
  contains_idr = false;
  std::size_t position = 0;
  std::size_t nal_count = 0;
  while (position < payload.size()) {
    if (payload.size() - position < 4) {
      return false;
    }
    std::uint32_t size = 0;
    for (std::size_t index = 0; index < 4; ++index) {
      size = (size << 8) | std::to_integer<std::uint8_t>(payload[position + index]);
    }
    position += 4;
    if (size == 0 || size > payload.size() - position) {
      return false;
    }
    const std::uint8_t nal_type =
        std::to_integer<std::uint8_t>(payload[position]) & 0x1F;
    if (nal_type == 0 || nal_type >= 24) {
      return false;
    }
    contains_idr = contains_idr || nal_type == 5;
    position += size;
    ++nal_count;
  }
  return nal_count != 0;
}

[[nodiscard]] bool parse_video(const std::span<const std::byte> bytes,
                               const Element& video, std::string& error) {
  std::uint64_t width = 0;
  std::uint64_t height = 0;
  std::size_t cursor = video.content;
  while (cursor < video.end) {
    const auto child = read_element(bytes, cursor, video.end, error);
    if (!child) {
      return false;
    }
    if (child->id == 0xB0) {
      const auto value = read_uint(bytes, *child);
      if (!value || width != 0) {
        error = "Video PixelWidth is invalid or duplicated.";
        return false;
      }
      width = *value;
    } else if (child->id == 0xBA) {
      const auto value = read_uint(bytes, *child);
      if (!value || height != 0) {
        error = "Video PixelHeight is invalid or duplicated.";
        return false;
      }
      height = *value;
    }
  }
  if (width == 0 || width > 16'384 || height == 0 || height > 16'384) {
    error = "Video dimensions are missing or outside prototype bounds.";
    return false;
  }
  return true;
}

[[nodiscard]] bool parse_audio(const std::span<const std::byte> bytes,
                               const Element& audio, const std::string& codec_id,
                               std::size_t& frame_bytes, std::string& error) {
  double sample_rate = 0.0;
  std::uint64_t channels = 0;
  std::uint64_t bit_depth = 0;
  std::size_t cursor = audio.content;
  while (cursor < audio.end) {
    const auto child = read_element(bytes, cursor, audio.end, error);
    if (!child) {
      return false;
    }
    if (child->id == 0xB5) {
      const auto value = read_float64(bytes, *child);
      if (!value || sample_rate != 0.0) {
        error = "Audio SamplingFrequency is invalid or duplicated.";
        return false;
      }
      sample_rate = *value;
    } else if (child->id == 0x9F) {
      const auto value = read_uint(bytes, *child);
      if (!value || channels != 0) {
        error = "Audio Channels is invalid or duplicated.";
        return false;
      }
      channels = *value;
    } else if (child->id == 0x6264) {
      const auto value = read_uint(bytes, *child);
      if (!value || bit_depth != 0) {
        error = "Audio BitDepth is invalid or duplicated.";
        return false;
      }
      bit_depth = *value;
    }
  }
  const bool integer_codec = codec_id == "A_PCM/INT/LIT";
  const bool float_codec = codec_id == "A_PCM/FLOAT/IEEE";
  const bool valid_depth = (integer_codec && (bit_depth == 16 || bit_depth == 24 || bit_depth == 32)) ||
                           (float_codec && bit_depth == 32);
  if ((!integer_codec && !float_codec) || !std::isfinite(sample_rate) ||
      sample_rate < 8'000.0 || sample_rate > 384'000.0 ||
      std::floor(sample_rate) != sample_rate || channels == 0 || channels > 32 ||
      !valid_depth) {
    error = "PCM codec, sample rate, channels, or bit depth is invalid.";
    return false;
  }
  frame_bytes = static_cast<std::size_t>(channels * (bit_depth / 8));
  return true;
}

[[nodiscard]] bool parse_track(const std::span<const std::byte> bytes,
                               const Element& entry, Track& track, std::string& error) {
  bool have_number = false;
  bool have_uid = false;
  bool have_type = false;
  bool have_codec = false;
  bool have_video = false;
  bool have_audio = false;
  std::size_t cursor = entry.content;
  while (cursor < entry.end) {
    const auto child = read_element(bytes, cursor, entry.end, error);
    if (!child) {
      return false;
    }
    if (child->id == 0xD7) {
      const auto value = read_uint(bytes, *child);
      if (!value || *value == 0 || *value > 126 || have_number) {
        error = "TrackNumber is invalid or duplicated.";
        return false;
      }
      track.number = static_cast<std::uint8_t>(*value);
      have_number = true;
    } else if (child->id == 0x73C5) {
      const auto value = read_uint(bytes, *child);
      if (!value || *value == 0 || have_uid) {
        error = "TrackUID is invalid or duplicated.";
        return false;
      }
      track.uid = *value;
      have_uid = true;
    } else if (child->id == 0x83) {
      const auto value = read_uint(bytes, *child);
      if (!value || (*value != 1 && *value != 2) || have_type) {
        error = "TrackType is invalid or duplicated.";
        return false;
      }
      track.type = static_cast<std::uint8_t>(*value);
      have_type = true;
    } else if (child->id == 0x86) {
      if (have_codec || child->content == child->end) {
        error = "CodecID is empty or duplicated.";
        return false;
      }
      track.codec_id = read_string(bytes, *child);
      have_codec = true;
    } else if (child->id == 0x63A2) {
      if (!track.codec_private.empty() || child->content == child->end) {
        error = "CodecPrivate is empty or duplicated.";
        return false;
      }
      track.codec_private = bytes.subspan(child->content, child->end - child->content);
    } else if (child->id == 0xE0) {
      if (have_video || !parse_video(bytes, *child, error)) {
        if (error.empty()) {
          error = "Video settings are duplicated.";
        }
        return false;
      }
      have_video = true;
    } else if (child->id == 0xE1) {
      if (have_audio) {
        error = "Audio settings are duplicated.";
        return false;
      }
      have_audio = true;
      // Parsed after CodecID and TrackType have been collected.
    }
  }
  if (!have_number || !have_uid || !have_type || !have_codec ||
      (track.type == 1 && (!have_video || have_audio)) ||
      (track.type == 2 && (!have_audio || have_video))) {
    error = "TrackEntry is missing required identity, codec, or media settings.";
    return false;
  }
  if (track.type == 1) {
    std::string avcc_error;
    if (track.codec_id != "V_MPEG4/ISO/AVC" ||
        !validate_avc_decoder_configuration_record(track.codec_private, &avcc_error)) {
      error = "H.264 CodecID or CodecPrivate is invalid: " + avcc_error;
      return false;
    }
  } else {
    cursor = entry.content;
    while (cursor < entry.end) {
      const auto child = read_element(bytes, cursor, entry.end, error);
      if (!child) {
        return false;
      }
      if (child->id == 0xE1 &&
          !parse_audio(bytes, *child, track.codec_id, track.pcm_frame_bytes, error)) {
        return false;
      }
    }
  }
  return true;
}

[[nodiscard]] bool validate_ebml_header(const std::span<const std::byte> bytes,
                                        const Element& header, std::string& error) {
  bool have_doc_type = false;
  bool have_read_version = false;
  std::size_t cursor = header.content;
  while (cursor < header.end) {
    const auto child = read_element(bytes, cursor, header.end, error);
    if (!child) {
      return false;
    }
    if (child->id == 0x4282) {
      if (have_doc_type || read_string(bytes, *child) != "matroska") {
        error = "EBML DocType is not Matroska or is duplicated.";
        return false;
      }
      have_doc_type = true;
    } else if (child->id == 0x4285) {
      const auto value = read_uint(bytes, *child);
      if (!value || *value == 0 || *value > 2 || have_read_version) {
        error = "DocTypeReadVersion is unsupported or duplicated.";
        return false;
      }
      have_read_version = true;
    }
  }
  if (!have_doc_type || !have_read_version) {
    error = "EBML header is missing Matroska compatibility fields.";
    return false;
  }
  return true;
}

}  // namespace

MatroskaValidationReport validate_matroska_segment(const std::filesystem::path& path,
                                                   const std::uint64_t maximum_file_bytes) {
  std::error_code file_error;
  const std::uint64_t file_size = std::filesystem::file_size(path, file_error);
  if (file_error || file_size == 0 || file_size > maximum_file_bytes ||
      file_size > std::numeric_limits<std::size_t>::max()) {
    return invalid("File is missing, empty, or exceeds the validation byte limit.");
  }
  std::vector<std::byte> storage(static_cast<std::size_t>(file_size));
  std::ifstream input(path, std::ios::binary);
  if (!input ||
      !input.read(reinterpret_cast<char*>(storage.data()),
                  static_cast<std::streamsize>(storage.size())) ||
      input.peek() != std::ifstream::traits_type::eof()) {
    return invalid("Could not read the complete Matroska segment.");
  }
  const std::span<const std::byte> bytes(storage);
  std::string error;
  std::size_t cursor = 0;
  const auto header = read_element(bytes, cursor, bytes.size(), error);
  if (!header || header->id != 0x1A45DFA3 || !validate_ebml_header(bytes, *header, error)) {
    return invalid(error.empty() ? "File does not begin with an EBML header." : error);
  }
  const auto segment = read_element(bytes, cursor, bytes.size(), error);
  if (!segment || segment->id != 0x18538067 || segment->end != bytes.size() ||
      cursor != bytes.size()) {
    return invalid(error.empty() ? "Segment size is unfinalized or does not span the file." : error);
  }

  bool have_info = false;
  bool have_tracks = false;
  bool have_scale = false;
  bool have_duration = false;
  std::uint64_t scale = 0;
  double duration = 0.0;
  std::vector<Track> tracks;
  std::vector<Element> clusters;
  cursor = segment->content;
  while (cursor < segment->end) {
    const auto child = read_element(bytes, cursor, segment->end, error);
    if (!child) {
      return invalid(error);
    }
    if (child->id == 0x1549A966) {
      if (have_info) {
        return invalid("Segment Info is duplicated.");
      }
      have_info = true;
      std::size_t info_cursor = child->content;
      while (info_cursor < child->end) {
        const auto info = read_element(bytes, info_cursor, child->end, error);
        if (!info) {
          return invalid(error);
        }
        if (info->id == 0x2AD7B1) {
          const auto value = read_uint(bytes, *info);
          if (!value || have_scale) {
            return invalid("TimestampScale is invalid or duplicated.");
          }
          scale = *value;
          have_scale = true;
        } else if (info->id == 0x4489) {
          const auto value = read_float64(bytes, *info);
          if (!value || have_duration) {
            return invalid("Duration is invalid or duplicated.");
          }
          duration = *value;
          have_duration = true;
        }
      }
    } else if (child->id == 0x1654AE6B) {
      if (have_tracks) {
        return invalid("Tracks element is duplicated.");
      }
      have_tracks = true;
      std::size_t track_cursor = child->content;
      while (track_cursor < child->end) {
        const auto entry = read_element(bytes, track_cursor, child->end, error);
        if (!entry || entry->id != 0xAE) {
          return invalid(error.empty() ? "Tracks contains a non-TrackEntry element." : error);
        }
        Track track;
        if (!parse_track(bytes, *entry, track, error)) {
          return invalid(error);
        }
        tracks.push_back(std::move(track));
      }
    } else if (child->id == 0x1F43B675) {
      clusters.push_back(*child);
    }
  }
  if (!have_info || !have_tracks || !have_scale || scale != 1 || !have_duration ||
      !std::isfinite(duration) || duration <= 0.0 || duration > maximum_duration_ns ||
      tracks.empty() || clusters.empty()) {
    return invalid("Segment metadata, one-nanosecond timebase, tracks, duration, or clusters are missing.");
  }

  std::unordered_map<std::uint8_t, Track> by_number;
  std::unordered_set<std::uint64_t> uids;
  std::size_t video_count = 0;
  std::size_t audio_count = 0;
  for (auto& track : tracks) {
    if (!by_number.emplace(track.number, track).second || !uids.insert(track.uid).second) {
      return invalid("TrackNumber or TrackUID is not unique.");
    }
    if (track.type == 1) {
      ++video_count;
    } else {
      ++audio_count;
    }
  }
  if (video_count != 1 || audio_count > 16) {
    return invalid("Exactly one H.264 video track and at most sixteen PCM tracks are required.");
  }

  std::unordered_map<std::uint8_t, std::uint64_t> previous_timestamp;
  bool first_block = true;
  bool have_previous_cluster = false;
  std::uint64_t previous_cluster = 0;
  std::uint64_t maximum_block_timestamp = 0;
  std::size_t block_count = 0;
  for (const auto& cluster : clusters) {
    std::optional<std::uint64_t> cluster_timecode;
    std::vector<Block> blocks;
    std::size_t cluster_cursor = cluster.content;
    while (cluster_cursor < cluster.end) {
      const auto child = read_element(bytes, cluster_cursor, cluster.end, error);
      if (!child) {
        return invalid(error);
      }
      if (child->id == 0xE7) {
        const auto value = read_uint(bytes, *child);
        if (!value || cluster_timecode) {
          return invalid("Cluster Timecode is invalid or duplicated.");
        }
        cluster_timecode = *value;
      } else if (child->id == 0xA3) {
        blocks.push_back(Block{.payload = bytes.subspan(child->content,
                                                       child->end - child->content)});
      }
    }
    if (!cluster_timecode || *cluster_timecode > maximum_duration_ns || blocks.empty() ||
        (have_previous_cluster && *cluster_timecode < previous_cluster)) {
      return invalid("Cluster timecode is missing, regresses, exceeds bounds, or has no blocks.");
    }
    have_previous_cluster = true;
    previous_cluster = *cluster_timecode;
    for (const auto& block : blocks) {
      if (block.payload.size() < 5) {
        return invalid("SimpleBlock is too short.");
      }
      const std::uint8_t encoded_track = std::to_integer<std::uint8_t>(block.payload[0]);
      if ((encoded_track & 0x80) == 0 || (encoded_track & 0x7F) == 0) {
        return invalid("SimpleBlock TrackNumber must be a one-byte EBML VINT.");
      }
      const std::uint8_t track_number = encoded_track & 0x7F;
      const auto track = by_number.find(track_number);
      if (track == by_number.end()) {
        return invalid("SimpleBlock references an unknown track.");
      }
      const std::uint16_t encoded_relative =
          (static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(block.payload[1])) << 8) |
          std::to_integer<std::uint8_t>(block.payload[2]);
      const std::int16_t relative = std::bit_cast<std::int16_t>(encoded_relative);
      const std::uint8_t flags = std::to_integer<std::uint8_t>(block.payload[3]);
      if ((flags & 0x06) != 0) {
        return invalid("Laced SimpleBlocks are outside the prototype contract.");
      }
      const std::int64_t signed_timestamp =
          static_cast<std::int64_t>(*cluster_timecode) + relative;
      if (signed_timestamp < 0 ||
          static_cast<std::uint64_t>(signed_timestamp) > maximum_duration_ns) {
        return invalid("SimpleBlock timestamp is outside segment bounds.");
      }
      const std::uint64_t timestamp = static_cast<std::uint64_t>(signed_timestamp);
      const auto previous = previous_timestamp.find(track_number);
      if (previous != previous_timestamp.end() && timestamp <= previous->second) {
        return invalid("SimpleBlock timestamps do not increase on their track.");
      }
      previous_timestamp[track_number] = timestamp;
      maximum_block_timestamp = std::max(maximum_block_timestamp, timestamp);
      const bool keyframe = (flags & 0x80) != 0;
      const auto media_payload = block.payload.subspan(4);
      if (track->second.type == 1) {
        bool contains_idr = false;
        if (!valid_avcc_access_unit(media_payload, contains_idr) || keyframe != contains_idr) {
          return invalid("H.264 SimpleBlock framing or IDR keyframe flag is invalid.");
        }
        if (first_block && (!keyframe || timestamp != 0)) {
          return invalid("First SimpleBlock is not a timestamp-zero H.264 IDR.");
        }
      } else {
        if (keyframe || track->second.pcm_frame_bytes == 0 || media_payload.empty() ||
            media_payload.size() % track->second.pcm_frame_bytes != 0) {
          return invalid("PCM SimpleBlock flags or sample-frame alignment is invalid.");
        }
        if (first_block) {
          return invalid("PCM SimpleBlock precedes the initial H.264 IDR.");
        }
      }
      first_block = false;
      ++block_count;
    }
  }
  if (first_block || duration <= static_cast<double>(maximum_block_timestamp)) {
    return invalid("Duration does not extend beyond the final block timestamp.");
  }

  return MatroskaValidationReport{
      .valid = true,
      .detail = "Structurally valid finalized Matroska segment.",
      .video_track_count = video_count,
      .audio_track_count = audio_count,
      .cluster_count = clusters.size(),
      .block_count = block_count,
      .duration_ns = static_cast<std::uint64_t>(std::llround(duration)),
  };
}

}  // namespace naddle::media
