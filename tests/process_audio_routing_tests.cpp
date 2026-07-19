#include <array>
#include <cstdlib>
#include <iostream>
#include <naddle/audio/process_capture.hpp>
#include <string_view>

namespace {

int failures = 0;

void expect(const bool condition, const std::string_view name) {
  if (condition) {
    return;
  }
  std::cerr << "FAILED: " << name << '\n';
  ++failures;
}

template <typename Actual, typename Expected>
void expect_equal(const Actual& actual, const Expected& expected, const std::string_view name) {
  expect(actual == expected, name);
}

void remaining_system_only_uses_endpoint_loopback() {
  const auto plan = naddle::audio::plan_process_audio_routes({}, 9);

  expect(plan.valid(), "remaining-only plan is valid");
  expect(plan.capture_remaining_system_with_endpoint_loopback,
         "remaining-only plan selects endpoint loopback");
  expect(plan.process_targets.empty(), "remaining-only plan has no process stream");
}

void one_isolation_uses_complementary_process_streams() {
  constexpr std::array isolated{naddle::audio::IsolatedProcessTrack{
      .track_id = 10,
      .root_process_id = 4'242,
  }};
  const auto plan = naddle::audio::plan_process_audio_routes(isolated, 11);

  expect(plan.valid(), "single-isolation plan is valid");
  expect(!plan.capture_remaining_system_with_endpoint_loopback,
         "single-isolation remaining mix avoids endpoint loopback");
  expect_equal(plan.process_targets.size(), std::size_t{2}, "single-isolation stream count");
  expect_equal(plan.process_targets[0].mode,
               naddle::audio::ProcessLoopbackMode::include_process_tree,
               "isolated track includes selected tree");
  expect_equal(plan.process_targets[1].mode,
               naddle::audio::ProcessLoopbackMode::exclude_process_tree,
               "remaining track excludes selected tree");
  expect_equal(plan.process_targets[0].root_process_id, plan.process_targets[1].root_process_id,
               "complementary streams use the same root process");
}

void many_isolations_work_without_remaining_mix() {
  constexpr std::array isolated{
      naddle::audio::IsolatedProcessTrack{.track_id = 1, .root_process_id = 101},
      naddle::audio::IsolatedProcessTrack{.track_id = 2, .root_process_id = 202},
  };
  const auto plan = naddle::audio::plan_process_audio_routes(isolated);

  expect(plan.valid(), "multiple isolated-only tracks are valid");
  expect_equal(plan.process_targets.size(), std::size_t{2}, "isolated-only stream count");
  expect(plan.process_targets[0].mode ==
                 naddle::audio::ProcessLoopbackMode::include_process_tree &&
             plan.process_targets[1].mode ==
                 naddle::audio::ProcessLoopbackMode::include_process_tree,
         "isolated-only streams are include routes");
}

void unsafe_multi_tree_remaining_mix_is_rejected() {
  constexpr std::array isolated{
      naddle::audio::IsolatedProcessTrack{.track_id = 1, .root_process_id = 101},
      naddle::audio::IsolatedProcessTrack{.track_id = 2, .root_process_id = 202},
  };
  const auto plan = naddle::audio::plan_process_audio_routes(isolated, 3);

  expect(!plan.valid(), "multi-tree remaining plan is rejected");
  expect_equal(plan.state,
               naddle::audio::ProcessAudioRoutingState::multiple_remaining_exclusions_unsupported,
               "multi-tree remaining rejection state");
  expect(plan.process_targets.empty(), "rejected plan exposes no runnable partial targets");
}

void invalid_and_duplicate_routes_are_rejected() {
  constexpr std::array invalid{
      naddle::audio::IsolatedProcessTrack{.track_id = 1, .root_process_id = 0},
  };
  expect_equal(naddle::audio::plan_process_audio_routes(invalid).state,
               naddle::audio::ProcessAudioRoutingState::invalid_process_id,
               "process ID zero is rejected");

  constexpr std::array duplicate_track{
      naddle::audio::IsolatedProcessTrack{.track_id = 7, .root_process_id = 100},
  };
  expect_equal(naddle::audio::plan_process_audio_routes(duplicate_track, 7).state,
               naddle::audio::ProcessAudioRoutingState::duplicate_track_id,
               "remaining and isolated track IDs cannot collide");

  constexpr std::array duplicate_process{
      naddle::audio::IsolatedProcessTrack{.track_id = 1, .root_process_id = 100},
      naddle::audio::IsolatedProcessTrack{.track_id = 2, .root_process_id = 100},
  };
  expect_equal(naddle::audio::plan_process_audio_routes(duplicate_process).state,
               naddle::audio::ProcessAudioRoutingState::duplicate_process_tree,
               "duplicate process roots are rejected");
}

}  // namespace

int main() {
  remaining_system_only_uses_endpoint_loopback();
  one_isolation_uses_complementary_process_streams();
  many_isolations_work_without_remaining_mix();
  unsafe_multi_tree_remaining_mix_is_rejected();
  invalid_and_duplicate_routes_are_rejected();

  if (failures == 0) {
    std::cout << "All Naddle process audio routing tests passed.\n";
    return EXIT_SUCCESS;
  }
  std::cerr << failures << " process audio routing test(s) failed.\n";
  return EXIT_FAILURE;
}
