#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <naddle/media/matroska_muxer.hpp>
#include <naddle/media/packet.hpp>
#include <optional>
#include <string>
#include <vector>

namespace naddle::media {

struct ReplaySegmentConfig {
  // A segment is closed at the first keyframe at or after this much elapsed content.
  std::chrono::nanoseconds target_segment_duration{std::chrono::seconds{2}};
  // Closed segments older than this much history behind the newest content are evicted.
  std::chrono::nanoseconds retention{std::chrono::seconds{30}};
};

// One keyframe-aligned span of encoded video. Packets carry segment-local timestamps beginning at
// zero on the opening keyframe, so a segment is independently muxable; global_start places the
// segment on the continuous capture timeline.
struct ReplaySegment {
  std::uint64_t index{};
  std::chrono::nanoseconds global_start{};
  std::chrono::nanoseconds duration{};
  std::vector<EncodedPacket> packets;
};

// Accumulates encoded video access units into keyframe-aligned segments and retains a rolling
// window. Pure and disk-free: it holds packets in memory so a clip can be assembled without
// re-encoding. Not thread-safe.
class ReplaySegmenter final {
 public:
  ReplaySegmenter(ReplaySegmentConfig config, TrackId video_track_id);

  // Appends one access unit at its global (capture-timeline) timestamp. When a keyframe arrives at
  // or after target_segment_duration into the open segment, the open segment closes and a new one
  // begins at this keyframe. The very first access unit must be a keyframe. Returns false with an
  // error if the input violates ordering or the decodable-start rule.
  [[nodiscard]] bool push(std::chrono::nanoseconds global_timestamp,
                          std::chrono::nanoseconds duration, bool keyframe,
                          std::vector<std::byte> annex_b);

  // Segments that closed since the previous drain, in order. The caller flushes these to disk.
  [[nodiscard]] std::vector<ReplaySegment> drain_closed_segments();

  [[nodiscard]] const std::string& last_error() const noexcept { return last_error_; }
  [[nodiscard]] TrackId video_track_id() const noexcept { return video_track_id_; }
  [[nodiscard]] std::chrono::nanoseconds newest_timestamp() const noexcept { return newest_end_; }

  // A snapshot of every retained segment including the still-open one, oldest first. Used to
  // assemble a freeze clip covering recent history.
  [[nodiscard]] std::vector<ReplaySegment> snapshot() const;

 private:
  void close_open_segment();
  void evict_old_segments();

  ReplaySegmentConfig config_;
  TrackId video_track_id_;
  std::string last_error_;
  std::uint64_t next_index_{};
  bool have_open_{};
  ReplaySegment open_;
  std::vector<ReplaySegment> closed_;
  std::vector<ReplaySegment> newly_closed_;
  std::chrono::nanoseconds newest_end_{};
  bool seen_any_{};
  std::chrono::nanoseconds last_timestamp_{};
};

// Chooses the first segment (by index into an oldest-first snapshot) whose coverage lets the clip
// begin on a keyframe no later than window before the newest content. Returns 0 when the retained
// history is shorter than window, so the whole buffer is used. An empty snapshot yields nullopt.
[[nodiscard]] std::optional<std::size_t> select_freeze_start(const std::vector<ReplaySegment>& segments,
                                                             std::chrono::nanoseconds window);

// Concatenates segments[start..] into one muxer-ready packet stream rebased so the chosen segment's
// opening keyframe is timestamp zero, preserving inter-segment spacing. The first packet is the
// keyframe at zero, satisfying the muxer's decodable-start rule.
[[nodiscard]] std::vector<EncodedPacket> assemble_freeze_clip(
    const std::vector<ReplaySegment>& segments, std::size_t start);

enum class ReplayFreezeError {
  none,
  empty_buffer,
  muxer_failed,
  validation_failed,
};

struct ReplayFreezeResult {
  bool succeeded{};
  ReplayFreezeError error{ReplayFreezeError::none};
  std::string detail;
  std::filesystem::path path;
  std::chrono::nanoseconds clip_duration{};
  std::size_t segment_count{};
};

[[nodiscard]] std::string_view to_string(ReplayFreezeError error) noexcept;

// Writes one closed segment to its own finalized .mkv on disk. A segment's packets already begin at
// a segment-local zero keyframe, so each file is independently playable and, once finalized, safe
// against a later crash. Returns the muxer result.
[[nodiscard]] MuxerResult write_replay_segment(const ReplaySegment& segment, TrackId video_track_id,
                                               std::uint32_t width, std::uint32_t height,
                                               std::chrono::nanoseconds frame_duration,
                                               const std::filesystem::path& output_path);

// Re-muxes the covering segments of a snapshot into a single validated .mkv at output_path without
// re-encoding. width/height/frame_duration describe the video track. The snapshot comes from
// ReplaySegmenter::snapshot(); video_track_id must match the segmenter's.
[[nodiscard]] ReplayFreezeResult freeze_replay_clip(const std::vector<ReplaySegment>& snapshot,
                                                    TrackId video_track_id, std::uint32_t width,
                                                    std::uint32_t height,
                                                    std::chrono::nanoseconds frame_duration,
                                                    std::chrono::nanoseconds window,
                                                    const std::filesystem::path& output_path);

}  // namespace naddle::media
