#include <cstdlib>
#include <iostream>
#include <naddle/game/capture_policy.hpp>
#include <optional>
#include <string>
#include <string_view>

namespace {

int failures = 0;

void expect(const bool condition, const std::string_view name) {
  if (!condition) {
    std::cerr << "FAILED: " << name << '\n';
    ++failures;
  }
}

[[nodiscard]] naddle::game::ForegroundApplication foreground(const std::string& filename) {
  return {
      .executable_path = LR"(C:\Applications\game.exe)",
      .executable_filename = filename,
      .window_bounds = {.left = 0, .top = 0, .right = 1280, .bottom = 720},
      .native_window_handle = 42,
      .process_id = 123,
      .fullscreen = false,
  };
}

[[nodiscard]] naddle::game::ActiveCaptureTarget active_game(const std::string& filename,
                                                           const bool focused) {
  return {
      .mode = naddle::CaptureMode::automatic_game,
      .executable_filename = filename,
      .focused = focused,
  };
}

void auto_game_selection_tests() {
  using naddle::game::CapturePolicyAction;
  using naddle::game::decide_capture_policy;
  naddle::AppSettings settings;

  const auto idle = decide_capture_policy(settings, std::nullopt, std::nullopt);
  expect(idle.action == CapturePolicyAction::disarm && !idle.keep_microphone,
         "no eligible foreground stays idle with no microphone resources");
  expect(!idle.reason.empty(), "idle decision has a static diagnostic reason");

  const auto eligible = decide_capture_policy(settings, foreground("editor.exe"), std::nullopt);
  expect(eligible.action == CapturePolicyAction::arm && eligible.keep_microphone,
         "any eligible windowed application arms Auto Game without an allowlist");
  settings.resource_profile = naddle::ResourceProfile::full;
  expect(decide_capture_policy(settings, foreground("editor.exe"), std::nullopt).action ==
             CapturePolicyAction::arm,
         "Full and Lite share Auto Game eligibility");

  settings.excluded_executables = {"browser.exe", "\xCE\xA9game.exe"};
  const auto excluded = decide_capture_policy(settings, foreground("Browser.EXE"), std::nullopt);
  expect(excluded.action == CapturePolicyAction::disarm && !excluded.keep_microphone,
         "excluded executable never arms Auto Game ignoring ASCII case");
  expect(decide_capture_policy(settings, foreground("\xCF\x89GAME.EXE"), std::nullopt).action ==
             CapturePolicyAction::disarm,
         "Unicode exclusions use Windows ordinal case-insensitive matching");
  expect(decide_capture_policy(settings, foreground("mybrowser.exe"), std::nullopt).action ==
             CapturePolicyAction::arm,
         "exclusions compare complete filenames rather than substrings");

  auto incomplete = foreground("game.exe");
  incomplete.executable_filename.clear();
  expect(decide_capture_policy(settings, incomplete, std::nullopt).action ==
             CapturePolicyAction::disarm,
         "missing executable identity cannot arm Auto Game");
}

void focus_privacy_tests() {
  using naddle::game::CapturePolicyAction;
  using naddle::game::decide_capture_policy;
  naddle::AppSettings settings;
  settings.excluded_executables = {"browser.exe"};

  const auto focused = decide_capture_policy(settings, foreground("game.exe"),
                                             active_game("game.exe", true));
  expect(focused.action == CapturePolicyAction::keep_buffering && focused.keep_microphone,
         "focused active game keeps buffering");
  const auto unfocused = decide_capture_policy(settings, foreground("game.exe"),
                                               active_game("game.exe", false));
  expect(unfocused.action == CapturePolicyAction::mask_video && unfocused.keep_microphone,
         "focus loss masks video by default and retains the microphone");
  expect(decide_capture_policy(settings, foreground("Browser.EXE"),
                               active_game("game.exe", false)).action ==
             CapturePolicyAction::mask_video,
         "excluded foreground cannot replace the selected game during focus loss");
  expect(decide_capture_policy(settings, std::nullopt, active_game("game.exe", false)).action ==
             CapturePolicyAction::mask_video,
         "ignored or absent foreground still masks the selected game");
  expect(decide_capture_policy(settings, foreground("editor.exe"),
                               active_game("game.exe", false)).action ==
             CapturePolicyAction::mask_video,
         "eligible different foreground does not bypass selected-game focus privacy");

  settings.audio.microphone_track = false;
  expect(!decide_capture_policy(settings, std::nullopt,
                                active_game("game.exe", false)).keep_microphone,
         "masking never enables a disabled microphone");
  settings.audio.microphone_track = true;
  settings.focus_privacy_mode = naddle::FocusPrivacyMode::pause_capture;
  const auto paused = decide_capture_policy(settings, std::nullopt, active_game("game.exe", false));
  expect(paused.action == CapturePolicyAction::pause && !paused.keep_microphone,
         "pause privacy stops video and microphone capture");
  settings.focus_privacy_mode = naddle::FocusPrivacyMode::continue_capture;
  const auto continued = decide_capture_policy(settings, std::nullopt,
                                                active_game("game.exe", false));
  expect(continued.action == CapturePolicyAction::keep_buffering && continued.keep_microphone,
         "continue privacy explicitly keeps buffering when unfocused");
  expect(decide_capture_policy(settings, foreground("game.exe"),
                               active_game("Browser.EXE", true)).action ==
             CapturePolicyAction::disarm,
         "adding an exclusion disarms an already selected excluded target");
  expect(decide_capture_policy(settings, std::nullopt, active_game("", false)).action ==
             CapturePolicyAction::disarm,
         "active Auto Game requires an executable identity");

  settings.focus_privacy_mode = static_cast<naddle::FocusPrivacyMode>(99);
  const auto invalid = decide_capture_policy(settings, std::nullopt, active_game("game.exe", false));
  expect(invalid.action == CapturePolicyAction::disarm && !invalid.keep_microphone,
         "unsupported focus policy fails closed");
}

void explicit_capture_tests() {
  using naddle::game::CapturePolicyAction;
  using naddle::game::decide_capture_policy;
  for (const auto mode : {naddle::CaptureMode::window, naddle::CaptureMode::display}) {
    naddle::AppSettings settings;
    settings.capture_mode = mode;
    settings.excluded_executables = {"browser.exe"};
    expect(decide_capture_policy(settings, foreground("game.exe"), std::nullopt).action ==
               CapturePolicyAction::disarm,
           "explicit capture needs a selected target even with an eligible foreground");
    settings.capture_target_id = "selected-target";
    expect(decide_capture_policy(settings, std::nullopt, std::nullopt).action ==
               CapturePolicyAction::arm,
           "explicit target arms without an eligible foreground");

    naddle::game::ActiveCaptureTarget target{
        .mode = mode,
        .target_id = "selected-target",
        .executable_filename = "Browser.EXE",
        .focused = false,
    };
    for (const auto privacy : {naddle::FocusPrivacyMode::black_video_keep_microphone,
                               naddle::FocusPrivacyMode::pause_capture,
                               naddle::FocusPrivacyMode::continue_capture}) {
      settings.focus_privacy_mode = privacy;
      const auto decision = decide_capture_policy(settings, foreground("Browser.EXE"), target);
      expect(decision.action == CapturePolicyAction::keep_buffering && decision.keep_microphone,
             "explicit target ignores Auto Game exclusions and focus-loss privacy");
    }
    settings.audio.microphone_track = false;
    expect(!decide_capture_policy(settings, std::nullopt, target).keep_microphone,
           "explicit capture honors disabled microphone");
    settings.capture_target_id = "different-target";
    expect(decide_capture_policy(settings, std::nullopt, target).action == CapturePolicyAction::arm,
           "changing explicit target requests a new arm");
    settings.capture_target_id.clear();
    expect(decide_capture_policy(settings, std::nullopt, target).action == CapturePolicyAction::disarm,
           "clearing explicit selection disarms its old target");

    settings.capture_mode = naddle::CaptureMode::automatic_game;
    expect(decide_capture_policy(settings, std::nullopt, target).action == CapturePolicyAction::disarm,
           "explicit active target cannot make Auto Game eligible");
    expect(decide_capture_policy(settings, foreground("game.exe"), target).action ==
               CapturePolicyAction::arm,
           "switching from explicit capture to eligible Auto Game requests arm");
    settings.capture_mode = mode;
    settings.capture_target_id = "selected-target";
    expect(decide_capture_policy(settings, std::nullopt, active_game("game.exe", false)).action ==
               CapturePolicyAction::arm,
           "switching from Auto Game to explicit capture requests arm");
  }
  naddle::AppSettings invalid;
  invalid.capture_mode = static_cast<naddle::CaptureMode>(99);
  expect(decide_capture_policy(invalid, foreground("game.exe"), std::nullopt).action ==
             CapturePolicyAction::disarm,
         "unsupported capture mode fails closed");
}

}  // namespace

int main() {
  auto_game_selection_tests();
  focus_privacy_tests();
  explicit_capture_tests();
  if (failures == 0) {
    std::cout << "All Naddle game capture-policy tests passed.\n";
    return EXIT_SUCCESS;
  }
  std::cerr << failures << " game capture-policy test(s) failed.\n";
  return EXIT_FAILURE;
}
