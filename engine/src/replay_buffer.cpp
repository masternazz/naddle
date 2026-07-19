#include <algorithm>
#include <cwctype>
#include <deque>
#include <limits>
#include <mutex>
#include <naddle/replay/replay_buffer.hpp>
#include <stdexcept>
#include <unordered_set>
#include <utility>

namespace naddle::replay {
namespace detail {

struct SegmentNode {
  explicit SegmentNode(SegmentMetadata value) : metadata(std::move(value)) {}

  SegmentMetadata metadata;
};

}  // namespace detail
namespace {

constexpr std::uint32_t kManifestFormatVersion = 1;

struct WideBytes {
  std::uint64_t high{};
  std::uint64_t low{};

  void add(const std::uint64_t value) noexcept {
    const auto previous = low;
    low += value;
    if (low < previous && high != std::numeric_limits<std::uint64_t>::max()) {
      ++high;
    }
  }

  void subtract(const std::uint64_t value) noexcept {
    if (low < value) {
      --high;
    }
    low -= value;
  }

  [[nodiscard]] bool exceeds(const std::uint64_t value) const noexcept {
    return high != 0 || low > value;
  }

  [[nodiscard]] std::uint64_t saturated() const noexcept {
    return high == 0 ? low : std::numeric_limits<std::uint64_t>::max();
  }
};

[[nodiscard]] std::uint64_t saturating_add(const std::uint64_t left,
                                           const std::uint64_t right) noexcept {
  if (right > std::numeric_limits<std::uint64_t>::max() - left) {
    return std::numeric_limits<std::uint64_t>::max();
  }
  return left + right;
}

[[nodiscard]] bool is_expired(const SegmentMetadata& segment, const MonotonicTime now,
                              const std::optional<MonotonicTime> maximum_age) noexcept {
  if (!maximum_age.has_value() || segment.state != SegmentState::Ready || now < segment.range.end) {
    return false;
  }
  return now - segment.range.end >= *maximum_age;
}

[[nodiscard]] std::filesystem::path normalized_path(const std::filesystem::path& path) {
  return path.lexically_normal();
}

using PathKey = std::filesystem::path::string_type;

[[nodiscard]] PathKey path_key(const std::filesystem::path& path) {
  auto key = normalized_path(path).native();
#ifdef _WIN32
  std::ranges::transform(key, key.begin(), [](const wchar_t character) {
    return static_cast<wchar_t>(std::towlower(character));
  });
#endif
  return key;
}

[[nodiscard]] bool path_is_live(const std::deque<std::shared_ptr<detail::SegmentNode>>& segments,
                                const std::shared_ptr<detail::SegmentNode>& writing,
                                const std::filesystem::path& path) {
  const auto key = path_key(path);
  if (writing != nullptr && path_key(writing->metadata.path) == key) {
    return true;
  }

  return std::ranges::any_of(
      segments, [&key](const auto& segment) { return path_key(segment->metadata.path) == key; });
}

}  // namespace

struct ReplayBuffer::Impl {
  explicit Impl(RetentionPolicy value) : policy(std::move(value)) {}

  RetentionPolicy policy;
  mutable std::mutex mutex;
  std::deque<std::shared_ptr<detail::SegmentNode>> segments;
  std::shared_ptr<detail::SegmentNode> writing;
  SegmentId next_id{1};
  std::optional<MonotonicTime> last_start;
  std::optional<MonotonicTime> last_end;
};

bool TimeRange::valid() const noexcept {
  return end > start;
}

bool TimeRange::overlaps(const TimeRange& other) const noexcept {
  return valid() && other.valid() && start < other.end && other.start < end;
}

std::string_view replay_error_name(const ReplayError error) noexcept {
  switch (error) {
    case ReplayError::None:
      return "none";
    case ReplayError::InvalidPath:
      return "invalid_path";
    case ReplayError::InvalidTimeRange:
      return "invalid_time_range";
    case ReplayError::TimeRegression:
      return "time_regression";
    case ReplayError::ByteSizeRegression:
      return "byte_size_regression";
    case ReplayError::AlreadyWriting:
      return "already_writing";
    case ReplayError::NoWritingSegment:
      return "no_writing_segment";
    case ReplayError::InvalidState:
      return "invalid_state";
    case ReplayError::NotFound:
      return "not_found";
    case ReplayError::IdExhausted:
      return "id_exhausted";
    case ReplayError::InvalidManifest:
      return "invalid_manifest";
    case ReplayError::BufferNotEmpty:
      return "buffer_not_empty";
  }
  return "unknown";
}

ClipSnapshot::ClipSnapshot() = default;
ClipSnapshot::ClipSnapshot(const ClipSnapshot& other) = default;
ClipSnapshot& ClipSnapshot::operator=(const ClipSnapshot& other) = default;
ClipSnapshot::ClipSnapshot(ClipSnapshot&& other) noexcept = default;
ClipSnapshot& ClipSnapshot::operator=(ClipSnapshot&& other) noexcept = default;
ClipSnapshot::~ClipSnapshot() = default;

ClipSnapshot::ClipSnapshot(TimeRange requested,
                           std::vector<std::shared_ptr<const detail::SegmentNode>> pins)
    : requested_(requested), pins_(std::move(pins)) {}

bool ClipSnapshot::empty() const noexcept {
  return pins_.empty();
}

std::size_t ClipSnapshot::segment_count() const noexcept {
  return pins_.size();
}

TimeRange ClipSnapshot::requested_range() const noexcept {
  return requested_;
}

std::optional<TimeRange> ClipSnapshot::coverage() const noexcept {
  if (pins_.empty()) {
    return std::nullopt;
  }

  TimeRange result = pins_.front()->metadata.range;
  for (const auto& pin : pins_) {
    result.start = std::min(result.start, pin->metadata.range.start);
    result.end = std::max(result.end, pin->metadata.range.end);
  }
  return result;
}

std::uint64_t ClipSnapshot::total_bytes() const noexcept {
  std::uint64_t result = 0;
  for (const auto& pin : pins_) {
    result = saturating_add(result, pin->metadata.byte_size);
  }
  return result;
}

std::vector<SegmentMetadata> ClipSnapshot::segments() const {
  std::vector<SegmentMetadata> result;
  result.reserve(pins_.size());
  for (const auto& pin : pins_) {
    result.push_back(pin->metadata);
  }
  return result;
}

ReplayBuffer::ReplayBuffer(RetentionPolicy policy)
    : impl_(std::make_unique<Impl>(std::move(policy))) {
  if (impl_->policy.maximum_age.has_value() && impl_->policy.maximum_age->count() < 0) {
    throw std::invalid_argument("ReplayBuffer maximum_age cannot be negative");
  }
}

ReplayBuffer::ReplayBuffer(ReplayBuffer&& other) noexcept = default;
ReplayBuffer& ReplayBuffer::operator=(ReplayBuffer&& other) noexcept = default;
ReplayBuffer::~ReplayBuffer() = default;

BeginSegmentResult ReplayBuffer::begin_segment(std::filesystem::path path,
                                               const MonotonicTime start) {
  if (path.empty()) {
    return {.error = ReplayError::InvalidPath};
  }

  std::scoped_lock lock(impl_->mutex);
  if (impl_->writing != nullptr) {
    return {.error = ReplayError::AlreadyWriting};
  }
  if (path_is_live(impl_->segments, impl_->writing, path)) {
    return {.error = ReplayError::InvalidPath};
  }
  if (impl_->last_start.has_value() && start < *impl_->last_start) {
    return {.error = ReplayError::TimeRegression};
  }
  if (impl_->next_id == std::numeric_limits<SegmentId>::max()) {
    return {.error = ReplayError::IdExhausted};
  }

  const auto id = impl_->next_id++;
  impl_->writing = std::make_shared<detail::SegmentNode>(SegmentMetadata{
      .id = id,
      .path = normalized_path(path),
      .range = {.start = start, .end = start},
      .byte_size = 0,
      .state = SegmentState::Writing,
  });
  impl_->last_start = start;
  return {.error = ReplayError::None, .id = id};
}

ReplayError ReplayBuffer::update_writing(const MonotonicTime end, const std::uint64_t byte_size) {
  std::scoped_lock lock(impl_->mutex);
  if (impl_->writing == nullptr) {
    return ReplayError::NoWritingSegment;
  }
  if (end < impl_->writing->metadata.range.end || end < impl_->writing->metadata.range.start) {
    return ReplayError::TimeRegression;
  }
  if (byte_size < impl_->writing->metadata.byte_size) {
    return ReplayError::ByteSizeRegression;
  }

  impl_->writing->metadata.range.end = end;
  impl_->writing->metadata.byte_size = byte_size;
  return ReplayError::None;
}

ReplayError ReplayBuffer::finalize_writing(const MonotonicTime end, const std::uint64_t byte_size) {
  std::scoped_lock lock(impl_->mutex);
  if (impl_->writing == nullptr) {
    return ReplayError::NoWritingSegment;
  }
  if (end <= impl_->writing->metadata.range.start) {
    return ReplayError::InvalidTimeRange;
  }
  if (end < impl_->writing->metadata.range.end ||
      (impl_->last_end.has_value() && end < *impl_->last_end)) {
    return ReplayError::TimeRegression;
  }
  if (byte_size < impl_->writing->metadata.byte_size) {
    return ReplayError::ByteSizeRegression;
  }

  impl_->writing->metadata.range.end = end;
  impl_->writing->metadata.byte_size = byte_size;
  impl_->writing->metadata.state = SegmentState::Ready;
  impl_->last_end = end;
  impl_->segments.push_back(std::move(impl_->writing));
  return ReplayError::None;
}

ReplayError ReplayBuffer::cancel_writing() {
  std::scoped_lock lock(impl_->mutex);
  if (impl_->writing == nullptr) {
    return ReplayError::NoWritingSegment;
  }

  if (impl_->last_end.has_value() && impl_->writing->metadata.range.end < *impl_->last_end) {
    impl_->writing->metadata.range.end = *impl_->last_end;
  }
  impl_->writing->metadata.state = SegmentState::PendingDeletion;
  impl_->last_end = impl_->writing->metadata.range.end;
  impl_->segments.push_back(std::move(impl_->writing));
  return ReplayError::None;
}

SnapshotResult ReplayBuffer::take_snapshot(const TimeRange requested) const {
  if (!requested.valid()) {
    return {.error = ReplayError::InvalidTimeRange};
  }

  std::vector<std::shared_ptr<const detail::SegmentNode>> pins;
  {
    std::scoped_lock lock(impl_->mutex);
    pins.reserve(impl_->segments.size());
    for (const auto& segment : impl_->segments) {
      if (segment->metadata.state == SegmentState::Ready &&
          segment->metadata.range.overlaps(requested)) {
        pins.push_back(segment);
      }
    }
  }

  return {.error = ReplayError::None, .snapshot = ClipSnapshot(requested, std::move(pins))};
}

CleanupResult ReplayBuffer::cleanup(const MonotonicTime now, const std::uint64_t free_disk_bytes) {
  std::scoped_lock lock(impl_->mutex);

  WideBytes total_bytes;
  if (impl_->writing != nullptr) {
    total_bytes.add(impl_->writing->metadata.byte_size);
  }
  for (const auto& segment : impl_->segments) {
    total_bytes.add(segment->metadata.byte_size);
  }

  // Expired records are handled first. A node with use_count > 1 is held by a ClipSnapshot.
  for (const auto& segment : impl_->segments) {
    if (is_expired(segment->metadata, now, impl_->policy.maximum_age) && segment.use_count() == 1) {
      segment->metadata.state = SegmentState::PendingDeletion;
    }
  }

  WideBytes scheduled_bytes;
  for (const auto& segment : impl_->segments) {
    if (segment->metadata.state == SegmentState::PendingDeletion) {
      scheduled_bytes.add(segment->metadata.byte_size);
    }
  }

  auto projected_bytes = total_bytes;
  for (const auto& segment : impl_->segments) {
    if (segment->metadata.state == SegmentState::PendingDeletion) {
      projected_bytes.subtract(segment->metadata.byte_size);
    }
  }
  auto projected_free = saturating_add(free_disk_bytes, scheduled_bytes.saturated());
  const auto bytes_exceed_limit = [&]() {
    return impl_->policy.maximum_bytes.has_value() &&
           projected_bytes.exceeds(*impl_->policy.maximum_bytes);
  };
  const auto disk_below_reserve = [&]() {
    return projected_free < impl_->policy.low_disk_reserve_bytes;
  };

  // Oldest eligible segments are scheduled until both size constraints are projected to pass.
  for (const auto& segment : impl_->segments) {
    if (!bytes_exceed_limit() && !disk_below_reserve()) {
      break;
    }
    if (segment->metadata.state != SegmentState::Ready || segment.use_count() != 1) {
      continue;
    }

    segment->metadata.state = SegmentState::PendingDeletion;
    scheduled_bytes.add(segment->metadata.byte_size);
    projected_bytes.subtract(segment->metadata.byte_size);
    projected_free = saturating_add(projected_free, segment->metadata.byte_size);
  }

  CleanupResult result;
  result.scheduled_bytes = scheduled_bytes.saturated();
  result.retained_bytes = total_bytes.saturated();
  result.projected_retained_bytes = projected_bytes.saturated();
  result.projected_free_disk_bytes = projected_free;
  result.byte_limit_satisfied = !bytes_exceed_limit();
  result.disk_reserve_satisfied = !disk_below_reserve();

  for (const auto& segment : impl_->segments) {
    if (segment->metadata.state == SegmentState::PendingDeletion) {
      result.candidates.push_back({
          .id = segment->metadata.id,
          .path = segment->metadata.path,
          .byte_size = segment->metadata.byte_size,
      });
    } else if (segment->metadata.state == SegmentState::Ready) {
      if (segment.use_count() > 1) {
        ++result.pinned_segments;
      }
      if (is_expired(segment->metadata, now, impl_->policy.maximum_age)) {
        result.age_limit_satisfied = false;
      }
    }
  }

  return result;
}

ReplayError ReplayBuffer::acknowledge_deleted(const SegmentId id) {
  std::scoped_lock lock(impl_->mutex);
  const auto found = std::ranges::find_if(
      impl_->segments, [id](const auto& segment) { return segment->metadata.id == id; });
  if (found == impl_->segments.end()) {
    return ReplayError::NotFound;
  }
  if ((*found)->metadata.state != SegmentState::PendingDeletion) {
    return ReplayError::InvalidState;
  }

  impl_->segments.erase(found);
  return ReplayError::None;
}

ReplayStats ReplayBuffer::stats() const {
  std::scoped_lock lock(impl_->mutex);
  ReplayStats result;
  if (impl_->writing != nullptr) {
    result.writing_segments = 1;
    result.total_bytes = impl_->writing->metadata.byte_size;
  }

  for (const auto& segment : impl_->segments) {
    result.total_bytes = saturating_add(result.total_bytes, segment->metadata.byte_size);
    switch (segment->metadata.state) {
      case SegmentState::Writing:
        ++result.writing_segments;
        break;
      case SegmentState::Ready:
        ++result.ready_segments;
        result.ready_bytes = saturating_add(result.ready_bytes, segment->metadata.byte_size);
        if (segment.use_count() > 1) {
          ++result.pinned_segments;
        }
        break;
      case SegmentState::PendingDeletion:
        ++result.pending_deletion_segments;
        result.pending_deletion_bytes =
            saturating_add(result.pending_deletion_bytes, segment->metadata.byte_size);
        break;
    }
  }
  return result;
}

ReplayManifest ReplayBuffer::manifest() const {
  std::scoped_lock lock(impl_->mutex);
  ReplayManifest result;
  result.next_segment_id = impl_->next_id;
  result.last_segment_start = impl_->last_start;
  result.last_segment_end = impl_->last_end;
  result.segments.reserve(impl_->segments.size() + (impl_->writing == nullptr ? 0U : 1U));
  for (const auto& segment : impl_->segments) {
    result.segments.push_back(segment->metadata);
  }
  if (impl_->writing != nullptr) {
    result.segments.push_back(impl_->writing->metadata);
  }
  return result;
}

ReplayError ReplayBuffer::restore_manifest(const ReplayManifest& manifest_value) {
  if (manifest_value.format_version != kManifestFormatVersion ||
      manifest_value.next_segment_id == 0) {
    return ReplayError::InvalidManifest;
  }

  std::deque<std::shared_ptr<detail::SegmentNode>> restored;
  std::unordered_set<SegmentId> ids;
  std::unordered_set<PathKey> paths;
  std::optional<MonotonicTime> previous_start;
  std::optional<MonotonicTime> previous_end;
  SegmentId maximum_id = 0;
  bool saw_writing = false;

  for (std::size_t index = 0; index < manifest_value.segments.size(); ++index) {
    auto metadata = manifest_value.segments[index];
    metadata.path = normalized_path(metadata.path);
    if (metadata.id == 0 || metadata.path.empty() || !ids.insert(metadata.id).second ||
        !paths.insert(path_key(metadata.path)).second ||
        metadata.range.end < metadata.range.start ||
        (metadata.state == SegmentState::Ready && !metadata.range.valid()) ||
        (previous_start.has_value() && metadata.range.start < *previous_start)) {
      return ReplayError::InvalidManifest;
    }

    switch (metadata.state) {
      case SegmentState::Writing:
        if (saw_writing || index + 1 != manifest_value.segments.size()) {
          return ReplayError::InvalidManifest;
        }
        saw_writing = true;
        // A previous process cannot still own this writer. Preserve it solely as a retryable
        // delete.
        metadata.state = SegmentState::PendingDeletion;
        if (previous_end.has_value() && metadata.range.end < *previous_end) {
          metadata.range.end = *previous_end;
        }
        break;
      case SegmentState::Ready:
      case SegmentState::PendingDeletion:
        if (previous_end.has_value() && metadata.range.end < *previous_end) {
          return ReplayError::InvalidManifest;
        }
        break;
      default:
        return ReplayError::InvalidManifest;
    }

    maximum_id = std::max(maximum_id, metadata.id);
    previous_start = metadata.range.start;
    previous_end = metadata.range.end;
    restored.push_back(std::make_shared<detail::SegmentNode>(std::move(metadata)));
  }

  if (manifest_value.last_segment_start.has_value() !=
          manifest_value.last_segment_end.has_value() ||
      (manifest_value.last_segment_start.has_value() &&
       *manifest_value.last_segment_end < *manifest_value.last_segment_start) ||
      manifest_value.next_segment_id <= maximum_id ||
      (previous_start.has_value() && manifest_value.last_segment_start.has_value() &&
       *manifest_value.last_segment_start < *previous_start) ||
      (previous_end.has_value() && manifest_value.last_segment_end.has_value() &&
       *manifest_value.last_segment_end < *previous_end)) {
    return ReplayError::InvalidManifest;
  }

  std::scoped_lock lock(impl_->mutex);
  if (!impl_->segments.empty() || impl_->writing != nullptr || impl_->next_id != 1 ||
      impl_->last_start.has_value() || impl_->last_end.has_value()) {
    return ReplayError::BufferNotEmpty;
  }

  impl_->segments = std::move(restored);
  impl_->next_id = manifest_value.next_segment_id;
  impl_->last_start = manifest_value.last_segment_start.has_value()
                          ? manifest_value.last_segment_start
                          : previous_start;
  impl_->last_end =
      manifest_value.last_segment_end.has_value() ? manifest_value.last_segment_end : previous_end;
  return ReplayError::None;
}

}  // namespace naddle::replay
