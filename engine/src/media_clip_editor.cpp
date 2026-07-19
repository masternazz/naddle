#include <algorithm>
#include <naddle/media/clip_editor.hpp>
#include <naddle/media/matroska_muxer.hpp>
#include <naddle/media/matroska_reader.hpp>
#include <naddle/media/matroska_validator.hpp>
#include <naddle/media/packet.hpp>
#include <optional>
#include <utility>

namespace naddle::media {
namespace {

constexpr std::string_view avc_codec_id = "V_MPEG4/ISO/AVC";

void append_start_code(std::vector<std::byte>& output) {
  output.push_back(std::byte{0});
  output.push_back(std::byte{0});
  output.push_back(std::byte{0});
  output.push_back(std::byte{1});
}

// Rewrites AVCC (four-byte length-prefixed NAL units) as Annex-B (start-code delimited).
[[nodiscard]] std::optional<std::vector<std::byte>> avcc_to_annex_b(
    const std::vector<std::byte>& payload) {
  std::vector<std::byte> output;
  std::size_t position = 0;
  while (position + 4 <= payload.size()) {
    std::uint32_t length = 0;
    for (std::size_t index = 0; index < 4; ++index) {
      length = (length << 8) | std::to_integer<std::uint8_t>(payload[position + index]);
    }
    position += 4;
    if (length == 0 || length > payload.size() - position) {
      return std::nullopt;
    }
    append_start_code(output);
    output.insert(output.end(), payload.begin() + static_cast<std::ptrdiff_t>(position),
                  payload.begin() + static_cast<std::ptrdiff_t>(position + length));
    position += length;
  }
  return position == payload.size() ? std::optional{std::move(output)} : std::nullopt;
}

// Extracts the SPS and PPS from an AVCDecoderConfigurationRecord as Annex-B NAL units.
[[nodiscard]] std::optional<std::vector<std::byte>> parameter_sets_annex_b(
    const std::vector<std::byte>& codec_private) {
  if (codec_private.size() < 6) {
    return std::nullopt;
  }
  std::vector<std::byte> output;
  std::size_t position = 5;
  const auto append_set = [&]() -> bool {
    if (position + 2 > codec_private.size()) {
      return false;
    }
    const std::size_t length = (std::to_integer<std::size_t>(codec_private[position]) << 8) |
                               std::to_integer<std::size_t>(codec_private[position + 1]);
    position += 2;
    if (length == 0 || position + length > codec_private.size()) {
      return false;
    }
    append_start_code(output);
    output.insert(output.end(), codec_private.begin() + static_cast<std::ptrdiff_t>(position),
                  codec_private.begin() + static_cast<std::ptrdiff_t>(position + length));
    position += length;
    return true;
  };

  const auto sps_count = std::to_integer<std::uint8_t>(codec_private[position]) & 0x1F;
  ++position;
  for (int index = 0; index < sps_count; ++index) {
    if (!append_set()) {
      return std::nullopt;
    }
  }
  if (position >= codec_private.size()) {
    return std::nullopt;
  }
  const auto pps_count = std::to_integer<std::uint8_t>(codec_private[position]);
  ++position;
  for (int index = 0; index < pps_count; ++index) {
    if (!append_set()) {
      return std::nullopt;
    }
  }
  return output;
}

[[nodiscard]] std::optional<PcmSampleFormat> pcm_format_of(const ReaderTrack& track) {
  if (track.codec_id == "A_PCM/FLOAT/IEEE") {
    return PcmSampleFormat::float_32_le;
  }
  if (track.codec_id == "A_PCM/INT/LIT") {
    switch (track.bit_depth) {
      case 16:
        return PcmSampleFormat::signed_16_le;
      case 24:
        return PcmSampleFormat::signed_24_le;
      case 32:
        return PcmSampleFormat::signed_32_le;
      default:
        return std::nullopt;
    }
  }
  return std::nullopt;
}

[[nodiscard]] ClipTrimResult fail(const ClipTrimError error, std::string detail) {
  return ClipTrimResult{.error = error, .detail = std::move(detail)};
}

}  // namespace

std::string_view to_string(const ClipTrimError error) noexcept {
  switch (error) {
    case ClipTrimError::none:
      return "none";
    case ClipTrimError::read_failed:
      return "read-failed";
    case ClipTrimError::no_video_track:
      return "no-video-track";
    case ClipTrimError::missing_parameter_sets:
      return "missing-parameter-sets";
    case ClipTrimError::empty_selection:
      return "empty-selection";
    case ClipTrimError::mux_failed:
      return "mux-failed";
    case ClipTrimError::validation_failed:
      return "validation-failed";
  }
  return "unknown";
}

ClipTrimResult trim_clip(const ClipTrimRequest& request) {
  const auto contents = read_matroska_file(request.input);
  if (!contents.ok) {
    return fail(ClipTrimError::read_failed, contents.error);
  }

  const auto video = std::ranges::find_if(contents.tracks, [](const ReaderTrack& track) {
    return track.type == 1 && track.codec_id == avc_codec_id;
  });
  if (video == contents.tracks.end()) {
    return fail(ClipTrimError::no_video_track, "The clip has no H.264 video track.");
  }
  const auto sps_pps = parameter_sets_annex_b(video->codec_private);
  if (!sps_pps.has_value()) {
    return fail(ClipTrimError::missing_parameter_sets,
                "The clip's H.264 parameter sets could not be read.");
  }

  // Snap the start back to the last video keyframe at or before trim_in.
  std::optional<std::chrono::nanoseconds> clip_zero;
  for (const ReaderBlock& block : contents.blocks) {
    if (block.track_number == video->number && block.keyframe &&
        block.timestamp <= request.trim_in) {
      clip_zero = block.timestamp;
    }
  }
  if (!clip_zero.has_value()) {
    for (const ReaderBlock& block : contents.blocks) {
      if (block.track_number == video->number && block.keyframe) {
        clip_zero = block.timestamp;
        break;
      }
    }
  }
  if (!clip_zero.has_value()) {
    return fail(ClipTrimError::empty_selection, "The clip has no keyframe to start from.");
  }
  const auto end = request.trim_out > *clip_zero ? request.trim_out
                                                 : std::chrono::nanoseconds::max();

  // Build the muxer configuration from the source tracks.
  MatroskaMuxerConfig config;
  config.final_path = request.output;
  config.video = {.id = static_cast<TrackId>(video->number),
                  .pixel_width = video->pixel_width,
                  .pixel_height = video->pixel_height,
                  .default_frame_duration = std::chrono::nanoseconds{16'666'666}};
  for (const ReaderTrack& track : contents.tracks) {
    if (track.type != 2) {
      continue;
    }
    const auto format = pcm_format_of(track);
    if (!format.has_value()) {
      continue;
    }
    config.audio_tracks.push_back({.id = static_cast<TrackId>(track.number),
                                   .name = track.name,
                                   .format = *format,
                                   .sample_rate = track.sample_rate,
                                   .channel_count = track.channel_count});
  }

  // Collect the kept blocks, rebased to the keyframe-aligned zero and returned to Annex-B.
  std::vector<EncodedPacket> packets;
  bool first_video = true;
  for (const ReaderBlock& block : contents.blocks) {
    if (block.timestamp < *clip_zero || block.timestamp > end) {
      continue;
    }
    const auto rebased = block.timestamp - *clip_zero;
    if (block.track_number == video->number) {
      auto annex_b = avcc_to_annex_b(block.payload);
      if (!annex_b.has_value()) {
        return fail(ClipTrimError::read_failed, "A video block could not be converted to Annex-B.");
      }
      if (first_video) {
        std::vector<std::byte> with_headers = *sps_pps;
        with_headers.insert(with_headers.end(), annex_b->begin(), annex_b->end());
        annex_b = std::move(with_headers);
        first_video = false;
      }
      packets.push_back({.track_id = static_cast<TrackId>(video->number),
                         .timestamp = rebased,
                         .duration = {},
                         .data = std::move(*annex_b),
                         .keyframe = block.keyframe});
    } else {
      const auto track = std::ranges::find_if(contents.tracks, [&](const ReaderTrack& candidate) {
        return candidate.number == block.track_number && candidate.type == 2;
      });
      if (track == contents.tracks.end()) {
        continue;
      }
      const auto format = pcm_format_of(*track);
      if (!format.has_value() || track->sample_rate == 0 || track->channel_count == 0) {
        continue;
      }
      const std::size_t frame_size = pcm_bytes_per_sample(*format) * track->channel_count;
      if (frame_size == 0 || block.payload.empty() || block.payload.size() % frame_size != 0) {
        continue;
      }
      const std::uint64_t frames = block.payload.size() / frame_size;
      const std::uint64_t duration_ns =
          (frames * 1'000'000'000ULL + track->sample_rate / 2) / track->sample_rate;
      packets.push_back({.track_id = static_cast<TrackId>(block.track_number),
                         .timestamp = rebased,
                         .duration = std::chrono::nanoseconds{static_cast<std::int64_t>(duration_ns)},
                         .data = block.payload,
                         .keyframe = false});
    }
  }
  if (first_video) {
    return fail(ClipTrimError::empty_selection, "The selected range contains no video.");
  }

  // Video durations come from the spacing to the next kept video packet so nothing overlaps.
  std::optional<std::size_t> previous_video;
  for (std::size_t index = 0; index < packets.size(); ++index) {
    if (packets[index].track_id != static_cast<TrackId>(video->number)) {
      continue;
    }
    if (previous_video.has_value()) {
      packets[*previous_video].duration =
          packets[index].timestamp - packets[*previous_video].timestamp;
    }
    previous_video = index;
  }
  if (previous_video.has_value()) {
    packets[*previous_video].duration = config.video.default_frame_duration;
  }

  MatroskaSegmentMuxer muxer(std::move(config));
  auto muxer_result = muxer.start();
  if (!muxer_result.succeeded) {
    return fail(ClipTrimError::mux_failed, "Trim muxer failed to start: " + muxer_result.detail);
  }
  for (const EncodedPacket& packet : packets) {
    if (packet.track_id == static_cast<TrackId>(video->number) &&
        packet.duration <= std::chrono::nanoseconds::zero()) {
      continue;  // A zero-length trailing video packet is dropped rather than rejected.
    }
    muxer_result = muxer.write_packet(packet);
    if (!muxer_result.succeeded) {
      muxer.abort();
      return fail(ClipTrimError::mux_failed, "Trim muxer rejected a packet: " + muxer_result.detail);
    }
  }
  muxer_result = muxer.finalize();
  if (!muxer_result.succeeded) {
    return fail(ClipTrimError::mux_failed, "Trim finalize failed: " + muxer_result.detail);
  }

  const auto report = validate_matroska_segment(request.output);
  if (!report.valid) {
    return fail(ClipTrimError::validation_failed, "Trimmed clip failed validation: " + report.detail);
  }
  return ClipTrimResult{.succeeded = true,
                        .detail = "Clip trimmed and validated.",
                        .path = request.output,
                        .duration = std::chrono::nanoseconds{static_cast<std::int64_t>(
                            report.duration_ns)}};
}

}  // namespace naddle::media
