#include <naddle/audio/process_capture.hpp>

#include <unordered_set>

namespace naddle::audio {

std::string_view to_string(const ProcessLoopbackMode mode) {
  switch (mode) {
    case ProcessLoopbackMode::include_process_tree:
      return "include-process-tree";
    case ProcessLoopbackMode::exclude_process_tree:
      return "exclude-process-tree";
  }
  return "unknown";
}

std::string_view to_string(const ProcessCaptureState state) {
  switch (state) {
    case ProcessCaptureState::stopped:
      return "stopped";
    case ProcessCaptureState::starting:
      return "starting";
    case ProcessCaptureState::capturing:
      return "capturing";
    case ProcessCaptureState::discontinuity:
      return "discontinuity";
    case ProcessCaptureState::unsupported:
      return "unsupported";
    case ProcessCaptureState::access_denied:
      return "access-denied";
    case ProcessCaptureState::process_exited:
      return "process-exited";
    case ProcessCaptureState::faulted:
      return "faulted";
  }
  return "unknown";
}

std::string_view to_string(const ProcessAudioRoutingState state) {
  switch (state) {
    case ProcessAudioRoutingState::ready:
      return "ready";
    case ProcessAudioRoutingState::invalid_process_id:
      return "invalid-process-id";
    case ProcessAudioRoutingState::duplicate_track_id:
      return "duplicate-track-id";
    case ProcessAudioRoutingState::duplicate_process_tree:
      return "duplicate-process-tree";
    case ProcessAudioRoutingState::multiple_remaining_exclusions_unsupported:
      return "multiple-remaining-exclusions-unsupported";
  }
  return "unknown";
}

ProcessAudioRoutingPlan plan_process_audio_routes(
    const std::span<const IsolatedProcessTrack> isolated_tracks,
    const std::optional<std::uint32_t> remaining_system_track_id) {
  ProcessAudioRoutingPlan plan{
      .remaining_system_track_id = remaining_system_track_id,
  };

  std::unordered_set<std::uint32_t> track_ids;
  std::unordered_set<std::uint32_t> process_ids;
  if (remaining_system_track_id) {
    track_ids.insert(*remaining_system_track_id);
  }

  for (const IsolatedProcessTrack& isolated : isolated_tracks) {
    if (isolated.root_process_id == 0) {
      plan.state = ProcessAudioRoutingState::invalid_process_id;
      plan.error = "An isolated audio route cannot use process ID zero.";
      plan.process_targets.clear();
      return plan;
    }
    if (!track_ids.insert(isolated.track_id).second) {
      plan.state = ProcessAudioRoutingState::duplicate_track_id;
      plan.error = "Every audio route must have a unique track ID.";
      plan.process_targets.clear();
      return plan;
    }
    if (!process_ids.insert(isolated.root_process_id).second) {
      plan.state = ProcessAudioRoutingState::duplicate_process_tree;
      plan.error = "A process tree may be isolated only once in a routing plan.";
      plan.process_targets.clear();
      return plan;
    }
    plan.process_targets.push_back(ProcessCaptureTarget{
        .track_id = isolated.track_id,
        .root_process_id = isolated.root_process_id,
        .mode = ProcessLoopbackMode::include_process_tree,
    });
  }

  if (!remaining_system_track_id) {
    return plan;
  }
  if (isolated_tracks.empty()) {
    plan.capture_remaining_system_with_endpoint_loopback = true;
    return plan;
  }
  if (isolated_tracks.size() > 1) {
    plan.state = ProcessAudioRoutingState::multiple_remaining_exclusions_unsupported;
    plan.error =
        "Windows Application Loopback can exclude one process tree, not a union of several "
        "trees. Disable the remaining-system track or isolate one process tree.";
    plan.process_targets.clear();
    return plan;
  }

  plan.process_targets.push_back(ProcessCaptureTarget{
      .track_id = *remaining_system_track_id,
      .root_process_id = isolated_tracks.front().root_process_id,
      .mode = ProcessLoopbackMode::exclude_process_tree,
  });
  return plan;
}

}  // namespace naddle::audio
