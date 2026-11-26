#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <naddle/recording/capture_control.hpp>
#include <naddle/encoding/h264_stream_encoder.hpp>
#include <naddle/media/replay_segments.hpp>
#include <string>
#include <vector>

namespace naddle::recording {

struct EncodeDimensions {
  std::uint32_t width{};
  std::uint32_t height{};
};

// Fits a captured frame inside a maximum encode size, preserving aspect ratio and never upscaling.
// A zero maximum means "encode at the captured size". Results are always even, because NV12 requires
// it. This is what makes a configured or recommended resolution act as a ceiling: a 4K display with
// a 1080p profile encodes 1080p, while a 1080p display with a 1440p profile stays at 1080p.
[[nodiscard]] EncodeDimensions fit_encode_dimensions(std::uint32_t source_width,
                                                     std::uint32_t source_height,
                                                     std::uint32_t maximum_width,
                                                     std::uint32_t maximum_height);

struct ReplayRecorderOptions {
  // Must name a currently available display or freshly enumerated window. The recorder rejects an
  // invalid target instead of silently selecting the primary display.
  ReplayCaptureTarget capture_target;
  media::ReplaySegmentConfig segment_config{};
  std::uint32_t frames_per_second{60};
  std::uint32_t bitrate{12'000'000};
  // Encode-size ceiling. Zero on either axis records at the captured resolution.
  std::uint32_t maximum_width{};
  std::uint32_t maximum_height{};
  bool capture_system_audio{true};
  bool capture_microphone{true};
  // Executable name of a voice-chat app, for example "Discord.exe". When it is running, its audio
  // is captured as its own track and excluded from the system track so the two stay separable.
  std::string voice_chat_process;
  encoding::StreamEncoderPreference encoder_preference{
      encoding::StreamEncoderPreference::PreferHardware};
  // Begin with video and audio paused, so a restart during a manual pause records nothing.
  bool start_paused{};
};

struct ReplayRecorderStats {
  bool running{};
  // Encoded output size, which can be smaller than the captured size when a ceiling applies.
  std::uint32_t width{};
  std::uint32_t height{};
  std::uint32_t capture_width{};
  std::uint32_t capture_height{};
  std::uint64_t encoded_frames{};
  std::size_t retained_segments{};
  std::size_t audio_track_count{};
  std::string encoder_name;
  bool hardware_encoder{};
  capture::FrameSourceTarget capture_target;
  ReplayPrivacyMode privacy_mode{ReplayPrivacyMode::live};
  ReplayCaptureHealth capture_health{ReplayCaptureHealth::stopped};
  // Executable name of the most recent foreground application, used to label saved clips. Empty
  // when nothing recordable has been in the foreground.
  std::string active_application;
};

// A continuously running instant-replay pipeline: a background thread captures its configured
// display or window, encodes it, and cuts a rolling window of keyframe-aligned segments while
// system and microphone audio accumulate on the same timeline. freeze_last can be called from any
// thread at any time to save the recent history to a validated clip without interrupting capture.
class ReplayRecorder final {
 public:
  explicit ReplayRecorder(ReplayRecorderOptions options);
  ~ReplayRecorder();

  ReplayRecorder(const ReplayRecorder&) = delete;
  ReplayRecorder& operator=(const ReplayRecorder&) = delete;
  ReplayRecorder(ReplayRecorder&&) = delete;
  ReplayRecorder& operator=(ReplayRecorder&&) = delete;

  // Starts capture and blocks until the pipeline is live or has failed.
  [[nodiscard]] bool start();
  void stop() noexcept;

  // Applies a lightweight privacy state to a running recorder. It does not retarget or restart
  // the pipeline. Returns false after stop or a fatal capture/encoder failure.
  [[nodiscard]] bool set_privacy_mode(ReplayPrivacyMode mode) noexcept;

  // Freezes the last `window` of captured video and audio into a validated .mkv at output_path.
  // Safe to call concurrently with capture; capture is not stopped.
  [[nodiscard]] media::ReplayFreezeResult freeze_last(std::chrono::nanoseconds window,
                                                      const std::filesystem::path& output_path);

  [[nodiscard]] ReplayRecorderStats stats() const;
  [[nodiscard]] std::string last_error() const;

 private:
  class Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace naddle::recording
