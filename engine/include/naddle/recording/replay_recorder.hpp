#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <naddle/encoding/h264_stream_encoder.hpp>
#include <naddle/media/replay_segments.hpp>
#include <string>
#include <vector>

namespace naddle::recording {

struct ReplayRecorderOptions {
  media::ReplaySegmentConfig segment_config{};
  std::uint32_t frames_per_second{60};
  std::uint32_t bitrate{12'000'000};
  bool capture_system_audio{true};
  bool capture_microphone{true};
  // Executable name of a voice-chat app, for example "Discord.exe". When it is running, its audio
  // is captured as its own track and excluded from the system track so the two stay separable.
  std::string voice_chat_process;
  encoding::StreamEncoderPreference encoder_preference{
      encoding::StreamEncoderPreference::PreferHardware};
};

struct ReplayRecorderStats {
  bool running{};
  std::uint32_t width{};
  std::uint32_t height{};
  std::uint64_t encoded_frames{};
  std::size_t retained_segments{};
  std::size_t audio_track_count{};
  std::string encoder_name;
  bool hardware_encoder{};
  // Executable name of the most recent foreground application, used to label saved clips. Empty
  // when nothing recordable has been in the foreground.
  std::string active_application;
};

// A continuously running instant-replay pipeline: a background thread captures the primary display,
// encodes it, and cuts a rolling window of keyframe-aligned segments while system and microphone
// audio accumulate on the same timeline. freeze_last can be called from any thread at any time to
// save the recent history to a validated clip without interrupting capture.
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
