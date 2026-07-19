#include <atomic>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <naddle/replay/replay_buffer.hpp>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

using naddle::replay::MonotonicTime;
using naddle::replay::ReplayBuffer;
using naddle::replay::ReplayError;
using naddle::replay::RetentionPolicy;
using naddle::replay::SegmentId;
using naddle::replay::SegmentMetadata;
using naddle::replay::SegmentState;
using naddle::replay::TimeRange;

int failures = 0;

[[nodiscard]] MonotonicTime tick(const std::int64_t value) {
  return MonotonicTime(value);
}

void fail(const std::string& message) {
  std::cerr << "FAILED: " << message << '\n';
  ++failures;
}

void expect(const bool condition, const std::string& message) {
  if (!condition) {
    fail(message);
  }
}

template <typename Actual, typename Expected>
void expect_equal(const Actual& actual, const Expected& expected, const std::string& message) {
  if (!(actual == expected)) {
    fail(message);
  }
}

void expect_error(const ReplayError actual, const ReplayError expected,
                  const std::string& message) {
  if (actual != expected) {
    fail(message + " (expected " + std::string(naddle::replay::replay_error_name(expected)) +
         ", got " + std::string(naddle::replay::replay_error_name(actual)) + ")");
  }
}

SegmentId add_ready(ReplayBuffer& buffer, const std::string& path, const std::int64_t start,
                    const std::int64_t end, const std::uint64_t bytes) {
  const auto begun = buffer.begin_segment(path, tick(start));
  if (begun.error != ReplayError::None) {
    throw std::runtime_error("test setup could not begin a segment");
  }
  if (buffer.finalize_writing(tick(end), bytes) != ReplayError::None) {
    throw std::runtime_error("test setup could not finalize a segment");
  }
  return begun.id;
}

void test_half_open_ranges() {
  const TimeRange first{.start = tick(10), .end = tick(20)};
  expect(first.valid(), "a positive-duration range is valid");
  expect(!TimeRange{.start = tick(10), .end = tick(10)}.valid(),
         "a zero-duration range is invalid");
  expect(first.overlaps({.start = tick(19), .end = tick(21)}),
         "ranges overlap inside their boundaries");
  expect(!first.overlaps({.start = tick(20), .end = tick(30)}),
         "touching half-open ranges do not overlap");
  expect(!first.overlaps({.start = tick(0), .end = tick(10)}),
         "touching the start boundary does not overlap");
}

void test_lifecycle_validation() {
  ReplayBuffer buffer;
  expect_error(buffer.begin_segment({}, tick(0)).error, ReplayError::InvalidPath,
               "empty paths are rejected");

  const auto first = buffer.begin_segment("one.mkv", tick(10));
  expect_error(first.error, ReplayError::None, "the first writer begins");
  expect(first.id != 0, "allocated IDs are nonzero");
  expect_error(buffer.begin_segment("two.mkv", tick(11)).error, ReplayError::AlreadyWriting,
               "only one writer is allowed");
  expect_error(buffer.update_writing(tick(12), 100), ReplayError::None, "writer metadata advances");
  expect_error(buffer.update_writing(tick(11), 101), ReplayError::TimeRegression,
               "writer time cannot regress");
  expect_error(buffer.update_writing(tick(13), 99), ReplayError::ByteSizeRegression,
               "writer byte size cannot regress");
  expect_error(buffer.finalize_writing(tick(10), 100), ReplayError::InvalidTimeRange,
               "ready segments require positive duration");
  expect_error(buffer.finalize_writing(tick(20), 200), ReplayError::None,
               "a valid writer finalizes");
  expect_error(buffer.update_writing(tick(21), 201), ReplayError::NoWritingSegment,
               "updates require a writer");
  expect_error(buffer.begin_segment("one.mkv", tick(20)).error, ReplayError::InvalidPath,
               "live paths cannot be reused");
  expect_error(buffer.begin_segment("ONE.MKV", tick(20)).error, ReplayError::InvalidPath,
               "Windows path uniqueness is case-insensitive");
  expect_error(buffer.begin_segment("old.mkv", tick(9)).error, ReplayError::TimeRegression,
               "segment start time cannot regress");

  const auto overlapping = buffer.begin_segment("overlap.mkv", tick(15));
  expect_error(overlapping.error, ReplayError::None, "overlapping ranges may begin");
  expect_error(buffer.finalize_writing(tick(19), 10), ReplayError::TimeRegression,
               "final end times stay monotonic");
  expect_error(buffer.finalize_writing(tick(25), 10), ReplayError::None,
               "an overlapping segment finalizes after the prior end");

  const auto stats = buffer.stats();
  expect_equal(stats.ready_segments, std::size_t{2}, "two finalized records are ready");
  expect_equal(stats.total_bytes, std::uint64_t{210}, "stats total finalized bytes");
}

void test_snapshot_overlap_and_coverage() {
  ReplayBuffer buffer;
  const auto first = add_ready(buffer, "one.mkv", 0, 10, 100);
  const auto second = add_ready(buffer, "two.mkv", 8, 20, 200);
  static_cast<void>(add_ready(buffer, "three.mkv", 20, 30, 300));
  const auto writing = buffer.begin_segment("writing.mkv", tick(30));
  expect_error(writing.error, ReplayError::None, "snapshot test writer begins");
  expect_error(buffer.update_writing(tick(40), 400), ReplayError::None,
               "snapshot test writer advances");

  const auto result = buffer.take_snapshot({.start = tick(9), .end = tick(12)});
  expect_error(result.error, ReplayError::None, "valid snapshot succeeds");
  expect_equal(result.snapshot.segment_count(), std::size_t{2},
               "snapshot includes every overlapping ready segment");
  const auto segments = result.snapshot.segments();
  expect_equal(segments[0].id, first, "snapshot preserves chronological order (first)");
  expect_equal(segments[1].id, second, "snapshot preserves chronological order (second)");
  expect_equal(result.snapshot.total_bytes(), std::uint64_t{300}, "snapshot byte total");
  expect(result.snapshot.coverage().has_value(), "nonempty snapshot has coverage");
  expect_equal(result.snapshot.coverage()->start, tick(0), "coverage starts at earliest media");
  expect_equal(result.snapshot.coverage()->end, tick(20), "coverage ends at latest media");
  expect_equal(buffer.stats().pinned_segments, std::size_t{2}, "snapshot pins its segments");

  const auto boundary = buffer.take_snapshot({.start = tick(10), .end = tick(20)});
  expect_equal(boundary.snapshot.segment_count(), std::size_t{1},
               "half-open boundary excludes the segment ending at the request start");
  expect_error(buffer.take_snapshot({.start = tick(1), .end = tick(1)}).error,
               ReplayError::InvalidTimeRange, "invalid snapshot range is reported");
}

void test_snapshot_pins_block_cleanup() {
  ReplayBuffer buffer({.maximum_bytes = 0});
  const auto id = add_ready(buffer, "pinned.mkv", 0, 10, 500);

  auto snapshot = buffer.take_snapshot({.start = tick(0), .end = tick(10)}).snapshot;
  auto snapshot_copy = snapshot;
  auto cleanup = buffer.cleanup(tick(100), 10'000);
  expect(cleanup.candidates.empty(), "cleanup never schedules a referenced segment");
  expect(!cleanup.byte_limit_satisfied, "cleanup reports a limit blocked by a pin");
  expect_equal(cleanup.pinned_segments, std::size_t{1}, "one unique segment is pinned");

  snapshot = {};
  cleanup = buffer.cleanup(tick(100), 10'000);
  expect(cleanup.candidates.empty(), "a copied snapshot keeps the reference alive");
  snapshot_copy = {};
  cleanup = buffer.cleanup(tick(100), 10'000);
  expect_equal(cleanup.candidates.size(), std::size_t{1},
               "segment schedules after the last snapshot releases it");
  expect_equal(cleanup.candidates.front().id, id, "the unpinned segment is selected");
  expect(cleanup.byte_limit_satisfied, "size limit is projected to pass after deletion");
}

void test_age_and_byte_retention() {
  ReplayBuffer buffer({.maximum_age = tick(15), .maximum_bytes = 150});
  const auto first = add_ready(buffer, "one.mkv", 0, 10, 100);
  const auto second = add_ready(buffer, "two.mkv", 9, 20, 100);
  static_cast<void>(add_ready(buffer, "three.mkv", 20, 30, 100));

  const auto cleanup = buffer.cleanup(tick(40), 1'000);
  expect_equal(cleanup.candidates.size(), std::size_t{2},
               "expired segments schedule before the byte policy is evaluated");
  expect_equal(cleanup.candidates[0].id, first, "oldest expired segment schedules first");
  expect_equal(cleanup.candidates[1].id, second, "second expired segment schedules second");
  expect_equal(cleanup.scheduled_bytes, std::uint64_t{200}, "scheduled byte count");
  expect_equal(cleanup.projected_retained_bytes, std::uint64_t{100},
               "projected buffer excludes pending deletions");
  expect(cleanup.age_limit_satisfied, "age policy passes after scheduled deletions");
  expect(cleanup.byte_limit_satisfied, "byte policy passes after scheduled deletions");
}

void test_disk_reserve_and_retry_protocol() {
  ReplayBuffer buffer({.low_disk_reserve_bytes = 500});
  const auto first = add_ready(buffer, "one.mkv", 0, 10, 100);
  const auto second = add_ready(buffer, "two.mkv", 10, 20, 100);
  static_cast<void>(add_ready(buffer, "three.mkv", 20, 30, 100));

  auto cleanup = buffer.cleanup(tick(30), 250);
  expect_equal(cleanup.candidates.size(), std::size_t{3},
               "disk reserve schedules oldest records until projected free space passes");
  expect_equal(cleanup.projected_free_disk_bytes, std::uint64_t{550},
               "scheduled bytes contribute to projected free space");
  expect(cleanup.disk_reserve_satisfied, "disk reserve is projected to pass");

  cleanup = buffer.cleanup(tick(31), 250);
  expect_equal(cleanup.candidates.size(), std::size_t{3},
               "unacknowledged deletion candidates are returned for retry");
  expect_error(buffer.acknowledge_deleted(first), ReplayError::None,
               "successful file deletion is acknowledged");
  expect_error(buffer.acknowledge_deleted(first), ReplayError::NotFound,
               "acknowledgement is idempotently detectable by ID");
  expect_error(buffer.acknowledge_deleted(second), ReplayError::None,
               "a second candidate is acknowledged");
  expect_equal(buffer.stats().pending_deletion_segments, std::size_t{1},
               "only unacknowledged candidates remain");
}

void test_writer_is_never_cleaned() {
  ReplayBuffer buffer(
      {.maximum_age = tick(0), .maximum_bytes = 0, .low_disk_reserve_bytes = 1'000});
  const auto begun = buffer.begin_segment("current.mkv", tick(0));
  expect_error(begun.error, ReplayError::None, "current writer begins");
  expect_error(buffer.update_writing(tick(100), 900), ReplayError::None,
               "current writer has bytes");

  auto cleanup = buffer.cleanup(tick(1'000), 0);
  expect(cleanup.candidates.empty(), "current writing segment is never a deletion candidate");
  expect(!cleanup.byte_limit_satisfied, "writer can leave byte policy unsatisfied");
  expect(!cleanup.disk_reserve_satisfied, "writer can leave disk reserve unsatisfied");
  expect_error(buffer.acknowledge_deleted(begun.id), ReplayError::NotFound,
               "current writer cannot be acknowledged as deleted");

  expect_error(buffer.cancel_writing(), ReplayError::None,
               "explicit cancellation leaves Writing state");
  cleanup = buffer.cleanup(tick(1'000), 0);
  expect_equal(cleanup.candidates.size(), std::size_t{1},
               "cancelled partial media is retryably scheduled");
  expect_equal(cleanup.candidates.front().id, begun.id, "cancelled writer keeps its ID");
}

void test_manifest_recovery() {
  ReplayBuffer original;
  const auto ready = add_ready(original, "ready.mkv", 0, 10, 100);
  const auto partial = original.begin_segment("partial.mkv", tick(8));
  expect_error(partial.error, ReplayError::None, "manifest partial writer begins");
  expect_error(original.update_writing(tick(9), 25), ReplayError::None,
               "manifest partial writer advances within overlap");

  const auto persisted = original.manifest();
  expect_equal(persisted.segments.size(), std::size_t{2}, "manifest captures ready and writer");
  expect_equal(persisted.segments.back().state, SegmentState::Writing,
               "live manifest records Writing state");

  ReplayBuffer restored;
  expect_error(restored.restore_manifest(persisted), ReplayError::None,
               "valid manifest restores atomically");
  const auto restored_stats = restored.stats();
  expect_equal(restored_stats.ready_segments, std::size_t{1}, "ready media survives recovery");
  expect_equal(restored_stats.writing_segments, std::size_t{0},
               "crashed writer never resumes as Writing");
  expect_equal(restored_stats.pending_deletion_segments, std::size_t{1},
               "crashed writer becomes PendingDeletion");
  const auto cleanup = restored.cleanup(tick(10), 1'000);
  expect_equal(cleanup.candidates.size(), std::size_t{1},
               "recovered partial file is returned for deletion");
  expect_equal(cleanup.candidates.front().id, partial.id, "partial file ID survives recovery");

  const auto snapshot = restored.take_snapshot({.start = tick(0), .end = tick(10)}).snapshot;
  expect_equal(snapshot.segment_count(), std::size_t{1},
               "recovery exposes only finalized media to snapshots");
  expect_equal(snapshot.segments().front().id, ready, "recovered ready segment is selectable");

  const auto next = restored.begin_segment("next.mkv", tick(10));
  expect_error(next.error, ReplayError::None, "recording continues after recovery");
  expect_equal(next.id, persisted.next_segment_id, "recovered ID allocation never collides");
}

void test_invalid_manifest_is_atomic() {
  naddle::replay::ReplayManifest invalid;
  invalid.next_segment_id = 2;
  invalid.segments.push_back({
      .id = 1,
      .path = "bad.mkv",
      .range = {.start = tick(10), .end = tick(10)},
      .byte_size = 5,
      .state = SegmentState::Ready,
  });

  ReplayBuffer buffer;
  expect_error(buffer.restore_manifest(invalid), ReplayError::InvalidManifest,
               "zero-duration ready manifest entry is rejected");
  expect_equal(buffer.stats().total_bytes, std::uint64_t{0},
               "failed recovery leaves the buffer unchanged");
  expect_error(buffer.begin_segment("valid.mkv", tick(0)).error, ReplayError::None,
               "failed recovery leaves a pristine buffer usable");
  expect_error(buffer.restore_manifest({}), ReplayError::BufferNotEmpty,
               "restore refuses to replace live state");
}

void test_pinned_cleanup_under_concurrency() {
  ReplayBuffer buffer({.maximum_bytes = 0});
  constexpr std::size_t segment_count = 32;
  for (std::size_t index = 0; index < segment_count; ++index) {
    const auto start = static_cast<std::int64_t>(index * 10);
    static_cast<void>(
        add_ready(buffer, "segment-" + std::to_string(index) + ".mkv", start, start + 10, 10));
  }

  auto keeper = buffer.take_snapshot({.start = tick(0), .end = tick(320)}).snapshot;
  std::atomic<bool> start{false};
  std::atomic<int> thread_errors{0};
  std::vector<std::jthread> readers;
  for (int thread_index = 0; thread_index < 8; ++thread_index) {
    readers.emplace_back([&buffer, &start, &thread_errors]() {
      while (!start.load(std::memory_order_acquire)) {
        std::this_thread::yield();
      }
      for (int iteration = 0; iteration < 100; ++iteration) {
        const auto result = buffer.take_snapshot({.start = tick(0), .end = tick(320)});
        if (result.error != ReplayError::None || result.snapshot.segment_count() != segment_count ||
            result.snapshot.total_bytes() != 320) {
          thread_errors.fetch_add(1, std::memory_order_relaxed);
        }
        static_cast<void>(buffer.stats());
      }
    });
  }

  start.store(true, std::memory_order_release);
  for (int iteration = 0; iteration < 100; ++iteration) {
    const auto cleanup = buffer.cleanup(tick(1'000), 1'000);
    if (!cleanup.candidates.empty()) {
      thread_errors.fetch_add(1, std::memory_order_relaxed);
    }
  }
  readers.clear();
  expect_equal(thread_errors.load(), 0, "concurrent snapshots and cleanup preserve pinned media");

  keeper = {};
  const auto cleanup = buffer.cleanup(tick(1'000), 1'000);
  expect_equal(cleanup.candidates.size(), segment_count,
               "all records schedule after concurrent readers release their snapshots");
}

void test_saturating_accounting() {
  ReplayBuffer buffer({.maximum_bytes = 10});
  static_cast<void>(
      add_ready(buffer, "huge.mkv", 0, 10, std::numeric_limits<std::uint64_t>::max()));
  static_cast<void>(add_ready(buffer, "more.mkv", 10, 20, 10));
  expect_equal(buffer.stats().total_bytes, std::numeric_limits<std::uint64_t>::max(),
               "byte accounting saturates instead of wrapping");
  const auto cleanup = buffer.cleanup(tick(20), 0);
  expect_equal(cleanup.candidates.size(), std::size_t{1},
               "wide accounting retires only the bytes needed after a saturated total");
  expect_equal(cleanup.projected_retained_bytes, std::uint64_t{10},
               "projected bytes remain exact after subtracting from a value above uint64 max");
  expect(cleanup.byte_limit_satisfied, "wide projected total satisfies the byte policy");
}

}  // namespace

int main() {
  test_half_open_ranges();
  test_lifecycle_validation();
  test_snapshot_overlap_and_coverage();
  test_snapshot_pins_block_cleanup();
  test_age_and_byte_retention();
  test_disk_reserve_and_retry_protocol();
  test_writer_is_never_cleaned();
  test_manifest_recovery();
  test_invalid_manifest_is_atomic();
  test_pinned_cleanup_under_concurrency();
  test_saturating_accounting();

  if (failures == 0) {
    std::cout << "All Naddle replay buffer tests passed.\n";
    return EXIT_SUCCESS;
  }

  std::cerr << failures << " replay buffer test(s) failed.\n";
  return EXIT_FAILURE;
}
