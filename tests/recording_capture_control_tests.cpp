#include <chrono>
#include <cstdlib>
#include <iostream>
#include <naddle/recording/capture_control.hpp>
#include <naddle/recording/replay_recorder.hpp>
#include <string>

namespace {

using namespace std::chrono_literals;
using naddle::recording::PrivacyVideoOutput;
using naddle::recording::ReplayCaptureTarget;
using naddle::recording::ReplayPrivacyControl;
using naddle::recording::ReplayPrivacyMode;
using naddle::recording::ReplayTimelineClock;

int failures = 0;

void expect(const bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAILED: " << message << '\n';
    ++failures;
  }
}

void test_target_validation() {
  const ReplayCaptureTarget missing{};
  expect(!missing.valid(), "capture targets require a stable source ID");

  const ReplayCaptureTarget display{.target = {.kind = naddle::capture::FrameSourceTargetKind::Display,
                                               .source_id = "display-1"}};
  expect(display.valid(), "a display source ID is accepted");

  const ReplayCaptureTarget invalid_kind{
      .target = {.kind = static_cast<naddle::capture::FrameSourceTargetKind>(255),
                 .source_id = "not-a-real-target"}};
  expect(!invalid_kind.valid(), "unsupported target kinds are rejected");
}

void test_privacy_output_plans() {
  ReplayPrivacyControl control;
  auto plan = control.output_plan();
  expect(plan.video == PrivacyVideoOutput::live, "live mode emits captured video");
  expect(plan.system_audio && plan.microphone_audio && plan.voice_audio,
         "live mode permits every enabled audio track");

  expect(control.set_mode(ReplayPrivacyMode::black_video_microphone_only),
         "a privacy transition reports a change");
  plan = control.output_plan();
  expect(plan.video == PrivacyVideoOutput::black, "black privacy mode emits black video");
  expect(!plan.system_audio && plan.microphone_audio && !plan.voice_audio,
         "black privacy mode retains only the microphone");
  expect(!control.set_mode(ReplayPrivacyMode::black_video_microphone_only),
         "setting the same privacy mode is idempotent");

  expect(control.set_mode(ReplayPrivacyMode::pause_all), "pause mode changes the control state");
  plan = control.output_plan();
  expect(plan.video == PrivacyVideoOutput::none, "pause mode emits no video");
  expect(!plan.system_audio && !plan.microphone_audio && !plan.voice_audio,
         "pause mode retains no audio");
}

void test_pause_excludes_elapsed_time() {
  ReplayTimelineClock clock;
  clock.reset(10s);
  expect(clock.map(10s) == 0ns, "the epoch maps to zero replay time");
  expect(clock.map(14s) == 4s, "live elapsed time advances replay time");

  clock.pause(15s);
  expect(!clock.map(18s).has_value(), "paused time cannot produce replay timestamps");
  clock.resume(25s);
  expect(!clock.map(18s).has_value(), "a completed pause excludes historical paused timestamps");
  expect(clock.map(25s) == 5s, "resume excludes the paused interval");
  expect(clock.map(27s) == 7s, "replay time resumes at normal speed");
}

void test_audio_packets_crossing_privacy_transitions_are_rejected() {
  const std::vector<naddle::recording::PrivacyTransition> transitions{
      {.mode = ReplayPrivacyMode::live, .at = 0s},
      {.mode = ReplayPrivacyMode::black_video_microphone_only, .at = 10s},
      {.mode = ReplayPrivacyMode::pause_all, .at = 20s},
      {.mode = ReplayPrivacyMode::live, .at = 30s},
  };
  const auto crosses = [&transitions](const ReplayTimelineClock::Timestamp start,
                                      const ReplayTimelineClock::Timestamp end) {
    return naddle::recording::audio_packet_crosses_privacy_transition(transitions, start, end);
  };
  expect(crosses(9s, 11s), "a packet spanning live to black privacy is rejected");
  expect(crosses(19s, 21s), "a packet spanning black privacy to pause is rejected");
  expect(crosses(29s, 31s), "a packet spanning pause to live is rejected");
  expect(!crosses(11s, 19s), "a packet entirely within one privacy state has no boundary");
}

void test_recorder_target_and_health_contract() {
  const ReplayCaptureTarget window{.target = {.kind = naddle::capture::FrameSourceTargetKind::Window,
                                              .source_id = "window-42"}};
  naddle::recording::ReplayRecorderOptions options{.capture_target = window};
  expect(options.capture_target.target.kind == naddle::capture::FrameSourceTargetKind::Window,
         "recorder options retain the requested target kind");
  expect(options.capture_target.target.source_id == "window-42",
         "recorder options retain the requested target ID");

  const auto health = naddle::recording::replay_capture_health(
      naddle::capture::FrameSourceState::TargetClosed);
  expect(health == naddle::recording::ReplayCaptureHealth::target_lost,
         "a closed source becomes target-lost health");

  const auto failed_health = naddle::recording::replay_capture_health(
      naddle::capture::FrameSourceState::Failed);
  expect(failed_health == naddle::recording::ReplayCaptureHealth::capture_failed,
         "a failed source becomes capture-failed health");
}

}  // namespace

int main() {
  test_target_validation();
  test_privacy_output_plans();
  test_pause_excludes_elapsed_time();
  test_audio_packets_crossing_privacy_transitions_are_rejected();
  test_recorder_target_and_health_contract();
  if (failures == 0) {
    std::cout << "All Naddle replay capture-control tests passed.\n";
    return EXIT_SUCCESS;
  }
  std::cerr << failures << " replay capture-control test(s) failed.\n";
  return EXIT_FAILURE;
}
