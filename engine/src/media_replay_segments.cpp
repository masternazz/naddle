#include <algorithm>
#include <naddle/media/matroska_validator.hpp>
#include <naddle/media/replay_segments.hpp>
#include <utility>

namespace naddle::media {

ReplaySegmenter::ReplaySegmenter(ReplaySegmentConfig config, const TrackId video_track_id)
    : config_(config), video_track_id_(video_track_id) {}

bool ReplaySegmenter::push(const std::chrono::nanoseconds global_timestamp,
                           const std::chrono::nanoseconds duration, const bool keyframe,
                           std::vector<std::byte> annex_b) {
  if (duration <= std::chrono::nanoseconds::zero() || annex_b.empty()) {
    last_error_ = "Replay access units require positive duration and non-empty data.";
    return false;
  }
  if (seen_any_ && global_timestamp < last_timestamp_) {
    last_error_ = "Replay access units must be pushed in non-decreasing timestamp order.";
    return false;
  }
  if (!seen_any_ && !keyframe) {
    last_error_ = "The first replay access unit must be a keyframe.";
    return false;
  }
  seen_any_ = true;
  last_timestamp_ = global_timestamp;

  // Open a fresh segment on the first push, and whenever a keyframe arrives once the open segment
  // has reached its target duration. Cutting only on keyframes keeps every segment independently
  // decodable.
  const bool open_is_ripe =
      have_open_ && (global_timestamp - open_.global_start) >= config_.target_segment_duration;
  if (!have_open_ || (keyframe && open_is_ripe)) {
    if (have_open_) {
      close_open_segment();
    }
    open_ = ReplaySegment{.index = next_index_++, .global_start = global_timestamp};
    have_open_ = true;
  }

  const auto local_timestamp = global_timestamp - open_.global_start;
  open_.packets.push_back(EncodedPacket{
      .track_id = video_track_id_,
      .timestamp = local_timestamp,
      .duration = duration,
      .data = std::move(annex_b),
      .keyframe = keyframe,
  });
  open_.duration = local_timestamp + duration;
  newest_end_ = std::max(newest_end_, global_timestamp + duration);
  evict_old_segments();
  return true;
}

void ReplaySegmenter::close_open_segment() {
  if (!have_open_ || open_.packets.empty()) {
    return;
  }
  closed_.push_back(open_);
  newly_closed_.push_back(std::move(open_));
  have_open_ = false;
  open_ = ReplaySegment{};
}

void ReplaySegmenter::evict_old_segments() {
  // Keep any closed segment whose end is within the retention window of the newest content. The
  // open segment is never evicted.
  const auto horizon = newest_end_ > config_.retention
                           ? newest_end_ - config_.retention
                           : std::chrono::nanoseconds::zero();
  std::size_t drop = 0;
  while (drop < closed_.size() &&
         (closed_[drop].global_start + closed_[drop].duration) < horizon) {
    ++drop;
  }
  if (drop != 0) {
    closed_.erase(closed_.begin(), closed_.begin() + static_cast<std::ptrdiff_t>(drop));
  }
}

std::vector<ReplaySegment> ReplaySegmenter::drain_closed_segments() {
  return std::exchange(newly_closed_, {});
}

std::vector<ReplaySegment> ReplaySegmenter::snapshot() const {
  std::vector<ReplaySegment> segments = closed_;
  if (have_open_ && !open_.packets.empty()) {
    segments.push_back(open_);
  }
  return segments;
}

std::optional<std::size_t> select_freeze_start(const std::vector<ReplaySegment>& segments,
                                               const std::chrono::nanoseconds window) {
  if (segments.empty()) {
    return std::nullopt;
  }
  const ReplaySegment& newest = segments.back();
  const auto newest_end = newest.global_start + newest.duration;
  const auto cutoff =
      newest_end > window ? newest_end - window : std::chrono::nanoseconds::zero();
  // Pick the latest segment that still begins at or before the cutoff, so the clip covers the whole
  // requested window while starting on a keyframe.
  std::size_t start = 0;
  for (std::size_t index = 0; index < segments.size(); ++index) {
    if (segments[index].global_start <= cutoff) {
      start = index;
    } else {
      break;
    }
  }
  return start;
}

std::vector<EncodedPacket> assemble_freeze_clip(const std::vector<ReplaySegment>& segments,
                                                const std::size_t start) {
  std::vector<EncodedPacket> clip;
  if (start >= segments.size()) {
    return clip;
  }
  const auto clip_zero = segments[start].global_start;
  for (std::size_t index = start; index < segments.size(); ++index) {
    const ReplaySegment& segment = segments[index];
    const auto segment_offset = segment.global_start - clip_zero;
    for (const EncodedPacket& packet : segment.packets) {
      EncodedPacket shifted = packet;
      shifted.timestamp = segment_offset + packet.timestamp;
      clip.push_back(std::move(shifted));
    }
  }
  return clip;
}

std::string_view to_string(const ReplayFreezeError error) noexcept {
  switch (error) {
    case ReplayFreezeError::none:
      return "none";
    case ReplayFreezeError::empty_buffer:
      return "empty-buffer";
    case ReplayFreezeError::muxer_failed:
      return "muxer-failed";
    case ReplayFreezeError::validation_failed:
      return "validation-failed";
  }
  return "unknown";
}

MuxerResult write_replay_segment(const ReplaySegment& segment, const TrackId video_track_id,
                                 const std::uint32_t width, const std::uint32_t height,
                                 const std::chrono::nanoseconds frame_duration,
                                 const std::filesystem::path& output_path) {
  MatroskaSegmentMuxer muxer({
      .final_path = output_path,
      .video =
          {
              .id = video_track_id,
              .pixel_width = width,
              .pixel_height = height,
              .default_frame_duration = frame_duration,
          },
      .audio_tracks = {},
  });
  auto result = muxer.start();
  if (!result.succeeded) {
    return result;
  }
  for (const EncodedPacket& packet : segment.packets) {
    result = muxer.write_packet(packet);
    if (!result.succeeded) {
      muxer.abort();
      return result;
    }
  }
  return muxer.finalize();
}

ReplayFreezeResult freeze_replay_clip(const std::vector<ReplaySegment>& snapshot,
                                      const TrackId video_track_id, const std::uint32_t width,
                                      const std::uint32_t height,
                                      const std::chrono::nanoseconds frame_duration,
                                      const std::chrono::nanoseconds window,
                                      const std::filesystem::path& output_path) {
  const auto start = select_freeze_start(snapshot, window);
  if (!start.has_value()) {
    return ReplayFreezeResult{.error = ReplayFreezeError::empty_buffer,
                              .detail = "The replay buffer holds no segments to freeze."};
  }
  const auto clip = assemble_freeze_clip(snapshot, *start);
  if (clip.empty()) {
    return ReplayFreezeResult{.error = ReplayFreezeError::empty_buffer,
                              .detail = "The selected replay window contains no packets."};
  }

  MatroskaSegmentMuxer muxer({
      .final_path = output_path,
      .video =
          {
              .id = video_track_id,
              .pixel_width = width,
              .pixel_height = height,
              .default_frame_duration = frame_duration,
          },
      .audio_tracks = {},
  });
  auto muxer_result = muxer.start();
  if (!muxer_result.succeeded) {
    return ReplayFreezeResult{.error = ReplayFreezeError::muxer_failed,
                              .detail = "Freeze muxer failed to start: " + muxer_result.detail};
  }
  for (const EncodedPacket& packet : clip) {
    muxer_result = muxer.write_packet(packet);
    if (!muxer_result.succeeded) {
      muxer.abort();
      return ReplayFreezeResult{.error = ReplayFreezeError::muxer_failed,
                                .detail = "Freeze muxer rejected a packet: " + muxer_result.detail};
    }
  }
  muxer_result = muxer.finalize();
  if (!muxer_result.succeeded) {
    return ReplayFreezeResult{.error = ReplayFreezeError::muxer_failed,
                              .detail = "Freeze finalize failed: " + muxer_result.detail};
  }

  const auto report = validate_matroska_segment(output_path);
  if (!report.valid) {
    return ReplayFreezeResult{.error = ReplayFreezeError::validation_failed,
                              .detail = "Frozen clip failed validation: " + report.detail};
  }

  const auto& last = clip.back();
  return ReplayFreezeResult{
      .succeeded = true,
      .error = ReplayFreezeError::none,
      .detail = "Replay clip frozen and validated.",
      .path = output_path,
      .clip_duration = last.timestamp + last.duration,
      .segment_count = snapshot.size() - *start,
  };
}

}  // namespace naddle::media
