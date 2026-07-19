#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace naddle::replay {

using SegmentId = std::uint64_t;
using MonotonicTime = std::chrono::nanoseconds;

// All ranges are half-open: [start, end). Ready segments must have positive duration.
struct TimeRange {
  MonotonicTime start{};
  MonotonicTime end{};

  [[nodiscard]] bool valid() const noexcept;
  [[nodiscard]] bool overlaps(const TimeRange& other) const noexcept;
};

enum class SegmentState {
  Writing,
  Ready,
  PendingDeletion,
};

struct SegmentMetadata {
  SegmentId id{};
  std::filesystem::path path;
  TimeRange range;
  std::uint64_t byte_size{};
  SegmentState state{SegmentState::Writing};
};

enum class ReplayError {
  None,
  InvalidPath,
  InvalidTimeRange,
  TimeRegression,
  ByteSizeRegression,
  AlreadyWriting,
  NoWritingSegment,
  InvalidState,
  NotFound,
  IdExhausted,
  InvalidManifest,
  BufferNotEmpty,
};

[[nodiscard]] std::string_view replay_error_name(ReplayError error) noexcept;

struct RetentionPolicy {
  // A missing limit disables that constraint. A zero limit is valid and requests immediate
  // retirement. Negative ages are rejected by ReplayBuffer's constructor.
  std::optional<MonotonicTime> maximum_age;
  std::optional<std::uint64_t> maximum_bytes;
  std::uint64_t low_disk_reserve_bytes{};
};

struct BeginSegmentResult {
  ReplayError error{ReplayError::None};
  SegmentId id{};
};

struct DeletionCandidate {
  SegmentId id{};
  std::filesystem::path path;
  std::uint64_t byte_size{};
};

struct CleanupResult {
  // Includes previously scheduled candidates so filesystem deletion can be retried safely.
  std::vector<DeletionCandidate> candidates;
  std::uint64_t scheduled_bytes{};
  std::uint64_t retained_bytes{};
  std::uint64_t projected_retained_bytes{};
  std::uint64_t projected_free_disk_bytes{};
  std::size_t pinned_segments{};
  bool age_limit_satisfied{true};
  bool byte_limit_satisfied{true};
  bool disk_reserve_satisfied{true};
};

struct ReplayStats {
  std::size_t writing_segments{};
  std::size_t ready_segments{};
  std::size_t pending_deletion_segments{};
  std::size_t pinned_segments{};
  std::uint64_t total_bytes{};
  std::uint64_t ready_bytes{};
  std::uint64_t pending_deletion_bytes{};
};

// This is a persistence model, not a filesystem serializer. A storage layer can encode it as JSON,
// SQLite, or another atomic format. On restore, a crashed Writing entry becomes PendingDeletion.
struct ReplayManifest {
  std::uint32_t format_version{1};
  SegmentId next_segment_id{1};
  std::optional<MonotonicTime> last_segment_start;
  std::optional<MonotonicTime> last_segment_end;
  std::vector<SegmentMetadata> segments;
};

namespace detail {
struct SegmentNode;
}  // namespace detail

class ClipSnapshot {
 public:
  ClipSnapshot();
  ClipSnapshot(const ClipSnapshot& other);
  ClipSnapshot& operator=(const ClipSnapshot& other);
  ClipSnapshot(ClipSnapshot&& other) noexcept;
  ClipSnapshot& operator=(ClipSnapshot&& other) noexcept;
  ~ClipSnapshot();

  [[nodiscard]] bool empty() const noexcept;
  [[nodiscard]] std::size_t segment_count() const noexcept;
  [[nodiscard]] TimeRange requested_range() const noexcept;
  [[nodiscard]] std::optional<TimeRange> coverage() const noexcept;
  [[nodiscard]] std::uint64_t total_bytes() const noexcept;
  [[nodiscard]] std::vector<SegmentMetadata> segments() const;

 private:
  friend class ReplayBuffer;

  ClipSnapshot(TimeRange requested, std::vector<std::shared_ptr<const detail::SegmentNode>> pins);

  TimeRange requested_{};
  std::vector<std::shared_ptr<const detail::SegmentNode>> pins_;
};

struct SnapshotResult {
  ReplayError error{ReplayError::None};
  ClipSnapshot snapshot;
};

class ReplayBuffer {
 public:
  explicit ReplayBuffer(RetentionPolicy policy = {});
  ReplayBuffer(const ReplayBuffer&) = delete;
  ReplayBuffer& operator=(const ReplayBuffer&) = delete;
  ReplayBuffer(ReplayBuffer&& other) noexcept;
  ReplayBuffer& operator=(ReplayBuffer&& other) noexcept;
  ~ReplayBuffer();

  // Only one segment may be in Writing state. Paths must be unique among live records.
  [[nodiscard]] BeginSegmentResult begin_segment(std::filesystem::path path, MonotonicTime start);
  [[nodiscard]] ReplayError update_writing(MonotonicTime end, std::uint64_t byte_size);
  [[nodiscard]] ReplayError finalize_writing(MonotonicTime end, std::uint64_t byte_size);

  // Cancellation schedules the incomplete file for deletion; it does not delete the file.
  [[nodiscard]] ReplayError cancel_writing();

  // Takes a reference-counted snapshot of every Ready segment overlapping requested.
  // Writing and PendingDeletion segments are intentionally excluded.
  [[nodiscard]] SnapshotResult take_snapshot(TimeRange requested) const;

  // Schedules only finalized, unpinned segments. The caller deletes candidate paths and then calls
  // acknowledge_deleted. Pending candidates are returned again until acknowledged.
  [[nodiscard]] CleanupResult cleanup(MonotonicTime now, std::uint64_t free_disk_bytes);
  [[nodiscard]] ReplayError acknowledge_deleted(SegmentId id);

  [[nodiscard]] ReplayStats stats() const;
  [[nodiscard]] ReplayManifest manifest() const;

  // Restore is atomic and only succeeds on a pristine buffer. Crashed Writing entries are converted
  // to PendingDeletion so partial media is never exposed as a valid clip.
  [[nodiscard]] ReplayError restore_manifest(const ReplayManifest& manifest);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace naddle::replay
