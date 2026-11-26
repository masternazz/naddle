#include <Windows.h>
#include <tlhelp32.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <functional>
#include <mutex>
#include <naddle/audio/pcm_capture.hpp>
#include <naddle/capture/frame_source.hpp>
#include <naddle/capture/source_enumerator.hpp>
#include <naddle/game/foreground.hpp>
#include <naddle/media/audio_muxing.hpp>
#include <naddle/media/matroska_validator.hpp>
#include <naddle/media/pcm_convert.hpp>
#include <naddle/recording/replay_recorder.hpp>
#include <optional>
#include <thread>
#include <utility>
#include <vector>
#include <wrl/client.h>

namespace naddle::recording {
namespace {

using namespace std::chrono_literals;

// Track 1 is video. The compatibility mix takes the first audio slot so default playback hears
// everything; the isolated sources follow it.
constexpr media::TrackId mix_track_id = 2;
constexpr media::TrackId system_track_id = 3;
constexpr media::TrackId microphone_track_id = 4;
constexpr media::TrackId voice_track_id = 5;

[[nodiscard]] bool permits_audio(const PrivacyOutputPlan& plan, const media::TrackId track_id) {
  if (track_id == system_track_id) {
    return plan.system_audio;
  }
  if (track_id == microphone_track_id) {
    return plan.microphone_audio;
  }
  if (track_id == voice_track_id) {
    return plan.voice_audio;
  }
  return false;
}

// Finds the newest running process whose executable name matches, so voice-chat audio can be routed
// to its own track. Returns zero when the application is not running.
[[nodiscard]] std::uint32_t find_process_id(const std::string& executable_name) {
  if (executable_name.empty()) {
    return 0;
  }
  const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snapshot == INVALID_HANDLE_VALUE) {
    return 0;
  }
  // Compare as wide strings so no narrowing conversion is needed for the process name.
  const int required = MultiByteToWideChar(CP_UTF8, 0, executable_name.data(),
                                           static_cast<int>(executable_name.size()), nullptr, 0);
  std::wstring wanted(static_cast<std::size_t>(std::max(required, 0)), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, executable_name.data(),
                      static_cast<int>(executable_name.size()), wanted.data(), required);

  PROCESSENTRY32W entry{};
  entry.dwSize = sizeof(entry);
  std::uint32_t found = 0;
  if (Process32FirstW(snapshot, &entry) != FALSE) {
    do {
      if (_wcsicmp(entry.szExeFile, wanted.c_str()) == 0) {
        found = entry.th32ProcessID;
        break;
      }
    } while (Process32NextW(snapshot, &entry) != FALSE);
  }
  CloseHandle(snapshot);
  return found;
}

[[nodiscard]] std::uint32_t even_floor(const std::uint32_t value) {
  return value - value % 2U;
}

// Current QueryPerformanceCounter time in nanoseconds. Windows Graphics Capture stamps frames with
// the same QPC clock, so paced synthetic frames and real frames share one timeline that audio (also
// QPC-derived) aligns to.
[[nodiscard]] std::int64_t now_qpc_nanoseconds() {
  LARGE_INTEGER frequency{};
  LARGE_INTEGER counter{};
  QueryPerformanceFrequency(&frequency);
  QueryPerformanceCounter(&counter);
  if (frequency.QuadPart == 0) {
    return 0;
  }
  const long double seconds =
      static_cast<long double>(counter.QuadPart) / static_cast<long double>(frequency.QuadPart);
  return static_cast<std::int64_t>(seconds * 1'000'000'000.0L);
}

// One audio source's rolling history on the video timeline. Packets are timestamped from their QPC
// capture time through the shared timeline clock, so paused wall-clock time does not leak into a
// saved replay.
struct AudioTrackRing {
  naddle::audio::PcmCaptureSession session;
  media::PcmAudioTrackConfig config;
  bool started{};
  std::vector<media::EncodedPacket> packets;

  explicit AudioTrackRing(naddle::audio::PcmCaptureConfig capture_config)
      : session(std::move(capture_config)) {}

  void append(
      ReplayTimelineClock& clock,
      const std::function<PrivacyOutputPlan(std::chrono::nanoseconds)>& privacy_plan_at,
      const std::function<bool(std::chrono::nanoseconds, std::chrono::nanoseconds)>&
          crosses_privacy_transition) {
    for (naddle::audio::PcmCapturedPacket& packet : session.take_packets()) {
      if (packet.frame_count == 0 || packet.samples.empty()) {
        continue;
      }
      const std::uint64_t expected_ns =
          (static_cast<std::uint64_t>(packet.frame_count) * 1'000'000'000ULL +
           config.sample_rate / 2) /
          config.sample_rate;
      const std::chrono::nanoseconds duration{static_cast<std::int64_t>(expected_ns)};
      const std::chrono::nanoseconds packet_end = packet.monotonic_timestamp + duration;
      const auto timestamp = clock.map(packet.monotonic_timestamp);
      const auto end_timestamp = clock.map(packet_end);
      // A WASAPI packet can straddle a privacy boundary. Preserve no portion of a mixed-policy
      // packet: losing at most one packet is preferable to leaking a protected interval.
      if (!timestamp.has_value() || !end_timestamp.has_value() ||
          crosses_privacy_transition(packet.monotonic_timestamp, packet_end) ||
          *end_timestamp - *timestamp != duration ||
          !permits_audio(privacy_plan_at(packet.monotonic_timestamp), config.id) ||
          !permits_audio(privacy_plan_at(packet_end), config.id)) {
        continue;
      }
      media::append_audio_packet(packets, media::EncodedPacket{
                                              .track_id = config.id,
                                              .timestamp = *timestamp,
                                              .duration = duration,
                                              .data = std::move(packet.samples),
                                              .keyframe = false,
                                          });
    }
  }

  void trim(const std::chrono::nanoseconds horizon) {
    const auto keep = std::find_if(packets.begin(), packets.end(),
                                   [horizon](const media::EncodedPacket& packet) {
                                     return packet.timestamp + packet.duration >= horizon;
                                   });
    if (keep != packets.begin()) {
      packets.erase(packets.begin(), keep);
    }
  }
};

}  // namespace

class ReplayRecorder::Impl final {
 public:
  explicit Impl(ReplayRecorderOptions options)
      : options_(std::move(options)),
        segmenter_(options_.segment_config, 1),
        frame_duration_(1'000'000'000LL / std::max<std::uint32_t>(options_.frames_per_second, 1)) {}

  ~Impl() { stop(); }

  [[nodiscard]] bool start() {
    if (running_.load()) {
      return true;
    }
    if (!options_.capture_target.valid()) {
      set_health(ReplayCaptureHealth::capture_failed);
      static_cast<void>(set_error("Replay capture requires a valid display or window target."));
      return false;
    }
    if (!open_capture()) {
      if (source_ != nullptr) {
        const ReplayCaptureHealth source_health =
            replay_capture_health(source_->stats().state);
        if (source_health == ReplayCaptureHealth::target_lost ||
            source_health == ReplayCaptureHealth::capture_failed) {
          set_health(source_health);
        } else {
          set_health(ReplayCaptureHealth::capture_failed);
        }
      } else {
        set_health(ReplayCaptureHealth::capture_failed);
      }
      return false;
    }
    if (!start_encoder()) {
      source_.reset();
      set_health(ReplayCaptureHealth::encoder_failed);
      return false;
    }
    start_audio();

    // Queued at time zero, which the capture loop clamps to the first frame, before it is encoded.
    if (options_.start_paused && privacy_control_.set_mode(ReplayPrivacyMode::pause_all)) {
      std::scoped_lock transition_lock(privacy_transition_mutex_);
      privacy_transitions_.push_back({.mode = ReplayPrivacyMode::pause_all});
    }

    running_.store(true);
    set_health(ReplayCaptureHealth::running);
    worker_ = std::thread([this] { capture_loop(); });
    return true;
  }

  void stop() noexcept {
    const bool was_running = running_.exchange(false);
    if (worker_.joinable()) {
      worker_.join();
    }
    // A faulting worker clears running_ itself. Keep its actionable health instead of concealing
    // it as an ordinary stop, but always join it before ReplayRecorder destruction.
    if (was_running) {
      set_health(ReplayCaptureHealth::stopped);
    }
  }

  [[nodiscard]] bool set_privacy_mode(const ReplayPrivacyMode mode) noexcept {
    if (!running_.load()) {
      return false;
    }
    {
      std::scoped_lock lock(mutex_);
      if (capture_health_ != ReplayCaptureHealth::running) {
        return false;
      }
    }
    if (privacy_control_.set_mode(mode)) {
      std::scoped_lock transition_lock(privacy_transition_mutex_);
      privacy_transitions_.push_back(
          {.mode = mode, .at = std::chrono::nanoseconds{now_qpc_nanoseconds()}});
    }
    return true;
  }

  [[nodiscard]] media::ReplayFreezeResult freeze_last(
      const std::chrono::nanoseconds window, const std::filesystem::path& output_path) {
    // Copy the recent history under the lock, then mux outside it so capture keeps running.
    std::vector<media::ReplaySegment> segments;
    std::vector<std::vector<media::EncodedPacket>> audio;
    std::vector<media::PcmAudioTrackConfig> audio_configs;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    {
      std::scoped_lock lock(mutex_);
      segments = segmenter_.snapshot();
      width = width_;
      height = height_;
      for (const auto& ring : audio_rings_) {
        if (ring->started) {
          audio.push_back(ring->packets);
          audio_configs.push_back(ring->config);
        }
      }
    }
    return mux_clip(std::move(segments), std::move(audio), std::move(audio_configs), width, height,
                    window, output_path);
  }

  [[nodiscard]] ReplayRecorderStats stats() const {
    std::scoped_lock lock(mutex_);
    ReplayRecorderStats stats;
    stats.running = running_.load();
    stats.width = width_;
    stats.height = height_;
    stats.capture_width = capture_width_;
    stats.capture_height = capture_height_;
    stats.encoded_frames = encoded_frames_;
    stats.retained_segments = segmenter_.snapshot().size();
    stats.encoder_name = encoder_name_;
    stats.hardware_encoder = hardware_encoder_;
    stats.capture_target = options_.capture_target.target;
    stats.privacy_mode = privacy_control_.mode();
    stats.capture_health = capture_health_;
    stats.active_application = active_application_;
    for (const auto& ring : audio_rings_) {
      if (ring->started) {
        ++stats.audio_track_count;
      }
    }
    return stats;
  }

  [[nodiscard]] std::string last_error() const {
    std::scoped_lock lock(mutex_);
    return last_error_;
  }

 private:
  [[nodiscard]] bool open_capture() {
    source_ = std::make_unique<naddle::capture::FrameSource>(naddle::capture::FrameSourceOptions{
        .target = options_.capture_target.target,
        .queue_capacity = 8,
        .capture_cursor = true,
    });
    if (!source_->start()) {
      return set_error("Frame capture failed to start: " + source_->last_error());
    }
    first_frame_ = source_->wait_pop(2000ms);
    if (!first_frame_.has_value()) {
      return set_error("No frame arrived from Windows Graphics Capture: " + source_->last_error());
    }
    capture_width_ = even_floor(first_frame_->width);
    capture_height_ = even_floor(first_frame_->height);
    // Capture stays native; the encoder's video processor scales down to the configured ceiling.
    const auto encode = fit_encode_dimensions(capture_width_, capture_height_,
                                              options_.maximum_width, options_.maximum_height);
    width_ = encode.width;
    height_ = encode.height;
    return true;
  }

  [[nodiscard]] bool ensure_black_frame(ID3D11Texture2D& reference) {
    D3D11_TEXTURE2D_DESC reference_description{};
    reference.GetDesc(&reference_description);
    if (reference_description.Format != DXGI_FORMAT_B8G8R8A8_UNORM) {
      return set_error("The capture source does not provide BGRA8 frames for privacy masking.");
    }
    if (black_frame_ != nullptr && black_frame_width_ == reference_description.Width &&
        black_frame_height_ == reference_description.Height) {
      return true;
    }

    D3D11_TEXTURE2D_DESC description{};
    description.Width = reference_description.Width;
    description.Height = reference_description.Height;
    description.MipLevels = 1;
    description.ArraySize = 1;
    description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    description.SampleDesc.Count = 1;
    description.Usage = D3D11_USAGE_DEFAULT;
    description.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

    Microsoft::WRL::ComPtr<ID3D11Texture2D> frame;
    const auto device = source_->device();
    if (device == nullptr || FAILED(device->CreateTexture2D(&description, nullptr, &frame))) {
      return set_error("Creating the GPU privacy mask frame failed.");
    }
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> view;
    if (FAILED(device->CreateRenderTargetView(frame.Get(), nullptr, &view))) {
      return set_error("Creating the GPU privacy mask view failed.");
    }
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
    device->GetImmediateContext(&context);
    if (context == nullptr) {
      return set_error("Accessing the GPU privacy mask context failed.");
    }
    constexpr float black[] = {0.0F, 0.0F, 0.0F, 1.0F};
    context->ClearRenderTargetView(view.Get(), black);
    black_frame_ = std::move(frame);
    black_frame_width_ = description.Width;
    black_frame_height_ = description.Height;
    return true;
  }

  [[nodiscard]] bool start_encoder() {
    encoder_ = std::make_unique<encoding::H264StreamEncoder>(encoding::H264StreamEncoderOptions{
        .width = width_,
        .height = height_,
        .frames_per_second = options_.frames_per_second,
        .bitrate = options_.bitrate,
        .keyframe_interval = options_.frames_per_second,  // One-second GOP for clean segment cuts.
        .device = source_->device(),
        .preference = options_.encoder_preference,
    });
    if (!encoder_->start()) {
      return set_error("The stream encoder failed to start: " + encoder_->last_error());
    }
    const auto encoder_stats = encoder_->stats();
    encoder_name_ = encoder_stats.encoder_name;
    hardware_encoder_ = encoder_stats.hardware;
    return true;
  }

  void start_audio() {
    // When a voice-chat app is running, capture it on its own track and exclude it from the system
    // track so game audio and voice never bleed into each other.
    const std::uint32_t voice_process = find_process_id(options_.voice_chat_process);

    if (options_.capture_system_audio) {
      naddle::audio::PcmCaptureConfig system_config{
          .mode = naddle::audio::PcmCaptureMode::render_loopback};
      if (voice_process != 0) {
        system_config.mode = naddle::audio::PcmCaptureMode::process_exclude;
        system_config.target_process_id = voice_process;
      }
      audio_rings_.push_back(std::make_unique<AudioTrackRing>(system_config));
      configure_ring(*audio_rings_.back(), system_track_id, "System");
      // Application Loopback can be unavailable; fall back to plain endpoint loopback.
      if (!audio_rings_.back()->started && voice_process != 0) {
        audio_rings_.pop_back();
        audio_rings_.push_back(std::make_unique<AudioTrackRing>(naddle::audio::PcmCaptureConfig{
            .mode = naddle::audio::PcmCaptureMode::render_loopback}));
        configure_ring(*audio_rings_.back(), system_track_id, "System");
      }
    }
    if (voice_process != 0) {
      audio_rings_.push_back(std::make_unique<AudioTrackRing>(naddle::audio::PcmCaptureConfig{
          .mode = naddle::audio::PcmCaptureMode::process_include,
          .target_process_id = voice_process}));
      configure_ring(*audio_rings_.back(), voice_track_id, "Voice Chat");
      if (!audio_rings_.back()->started) {
        audio_rings_.pop_back();
      }
    }
    if (options_.capture_microphone) {
      audio_rings_.push_back(std::make_unique<AudioTrackRing>(
          naddle::audio::PcmCaptureConfig{.mode = naddle::audio::PcmCaptureMode::microphone}));
      configure_ring(*audio_rings_.back(), microphone_track_id, "Microphone");
    }
  }

  void configure_ring(AudioTrackRing& ring, const media::TrackId track_id, const std::string& name) {
    const auto result = ring.session.start();
    if (!result.started) {
      std::scoped_lock lock(mutex_);
      last_error_ = "Audio track '" + name + "' did not start: " + result.error;
      return;
    }
    ring.started = true;
    ring.config = media::PcmAudioTrackConfig{
        .id = track_id,
        .name = name,
        .format = result.sample_format,
        .sample_rate = result.mix_format.sample_rate,
        .channel_count = result.mix_format.channel_count,
    };
  }

  void ingest_encoder_output() {
    for (const auto& unit : encoder_->take_output()) {
      static_cast<void>(
          segmenter_.push(unit.timestamp, unit.duration, unit.keyframe, unit.annex_b));
    }
    // The segmenter queues every closed segment for a caller that wants to flush it to disk. This
    // recorder serves clips from the retained in-memory window instead, so the queue must be
    // drained or it grows without bound for as long as recording continues.
    static_cast<void>(segmenter_.drain_closed_segments());
  }

  // Encodes one frame at a paced timestamp and folds any encoder output into the segmenter.
  [[nodiscard]] bool emit_frame(ID3D11Texture2D& texture, const std::chrono::nanoseconds timestamp) {
    if (!encoder_->encode(texture, timestamp)) {
      static_cast<void>(set_error("Encoding a captured frame failed: " + encoder_->last_error()));
      return false;
    }
    std::scoped_lock lock(mutex_);
    ++encoded_frames_;
    ingest_encoder_output();
    return true;
  }

  void capture_loop() {
    // Windows Graphics Capture only delivers a frame when content changes, so the newest frame is
    // held and re-emitted on a fixed cadence to keep a constant output frame rate on static content.
    auto held = std::move(first_frame_);
    first_frame_.reset();
    const std::int64_t first_ts = held->monotonic_timestamp_nanoseconds;
    ReplayTimelineClock timeline;
    timeline.reset(std::chrono::nanoseconds{first_ts});
    auto next_emit = std::chrono::nanoseconds{first_ts} + frame_duration_;
    std::vector<PrivacyTransition> privacy_history{
        {.mode = ReplayPrivacyMode::live, .at = std::chrono::nanoseconds{first_ts}}};
    auto apply_privacy_transitions = [&](const std::chrono::nanoseconds now) {
      std::vector<PrivacyTransition> pending;
      {
        std::scoped_lock transition_lock(privacy_transition_mutex_);
        pending.swap(privacy_transitions_);
      }
      std::ranges::sort(pending, {}, &PrivacyTransition::at);
      for (PrivacyTransition& transition : pending) {
        transition.at = std::max(transition.at, std::chrono::nanoseconds{first_ts});
        const ReplayPrivacyMode previous = privacy_history.back().mode;
        if (transition.mode == previous) {
          continue;
        }
        if (transition.mode == ReplayPrivacyMode::pause_all) {
          timeline.pause(transition.at);
        } else if (previous == ReplayPrivacyMode::pause_all) {
          timeline.resume(transition.at);
          next_emit = now;
        }
        privacy_history.push_back(transition);
      }
    };
    auto privacy_plan_at = [&privacy_history](const std::chrono::nanoseconds timestamp) {
      ReplayPrivacyMode mode = privacy_history.front().mode;
      for (const PrivacyTransition& transition : privacy_history) {
        if (transition.at > timestamp) {
          break;
        }
        mode = transition.mode;
      }
      return privacy_output_plan(mode);
    };
    auto crosses_privacy_transition = [&privacy_history](const std::chrono::nanoseconds start,
                                                          const std::chrono::nanoseconds end) {
      return audio_packet_crosses_privacy_transition(privacy_history, start, end);
    };
    apply_privacy_transitions(std::chrono::nanoseconds{first_ts});
    PrivacyOutputPlan privacy_plan = privacy_plan_at(std::chrono::nanoseconds{first_ts});
    if (privacy_plan.video == PrivacyVideoOutput::black && !ensure_black_frame(*held->texture.Get())) {
      set_health(ReplayCaptureHealth::capture_failed);
      teardown();
      return;
    }
    ID3D11Texture2D* initial_texture = held->texture.Get();
    if (privacy_plan.video == PrivacyVideoOutput::black) {
      initial_texture = black_frame_.Get();
    }
    if (privacy_plan.video != PrivacyVideoOutput::none &&
        !emit_frame(*initial_texture, std::chrono::nanoseconds::zero())) {
      teardown();
      return;
    }
    auto last_audio_drain = std::chrono::steady_clock::now();
    auto last_foreground_poll = last_audio_drain - 1s;
    // Bound how many frames a single stalled iteration may catch up, so a hitch cannot burst.
    const std::uint32_t max_catch_up = std::max<std::uint32_t>(options_.frames_per_second / 4U, 2U);

    while (running_.load()) {
      if (!update_health_from_source()) {
        running_.store(false);
        break;
      }
      if (auto frame = source_->wait_pop(std::chrono::milliseconds{4}); frame.has_value()) {
        held = std::move(frame);
      }
      const std::chrono::nanoseconds now{now_qpc_nanoseconds()};
      apply_privacy_transitions(now);
      privacy_plan = privacy_plan_at(now);

      if (privacy_plan.video == PrivacyVideoOutput::none) {
        next_emit = now + frame_duration_;
      } else {
        std::uint32_t emitted = 0;
        while (next_emit <= now && emitted < max_catch_up) {
          const PrivacyOutputPlan frame_plan = privacy_plan_at(next_emit);
          if (frame_plan.video == PrivacyVideoOutput::none) {
            next_emit += frame_duration_;
            ++emitted;
            continue;
          }
          ID3D11Texture2D* texture = held->texture.Get();
          if (frame_plan.video == PrivacyVideoOutput::black) {
            if (!ensure_black_frame(*texture)) {
              set_health(ReplayCaptureHealth::capture_failed);
              teardown();
              return;
            }
            texture = black_frame_.Get();
          }
          const auto replay_timestamp = timeline.map(next_emit);
          if (replay_timestamp.has_value() && !emit_frame(*texture, *replay_timestamp)) {
            teardown();
            return;
          }
          next_emit += frame_duration_;
          ++emitted;
        }
        // If capture stalled far past the cadence, resynchronize instead of encoding a long burst.
        if (next_emit + frame_duration_ < now) {
          next_emit = now + frame_duration_;
        }
      }

      const auto steady_now = std::chrono::steady_clock::now();
      if (steady_now - last_audio_drain >= 200ms) {
        last_audio_drain = steady_now;
        drain_audio(timeline, privacy_plan_at, crosses_privacy_transition);
      }
      if (steady_now - last_foreground_poll >= 1s) {
        last_foreground_poll = steady_now;
        poll_foreground_application();
      }
    }

    if (encoder_->drain()) {
      std::scoped_lock lock(mutex_);
      ingest_encoder_output();
    }
    apply_privacy_transitions(std::chrono::nanoseconds{now_qpc_nanoseconds()});
    drain_audio(timeline, privacy_plan_at, crosses_privacy_transition);
    teardown();
  }

  // Records which application is in the foreground so saved clips can be labelled with it. The
  // inspection already skips Naddle's own windows, shell surfaces, and system processes.
  void poll_foreground_application() {
    const auto inspection = naddle::game::inspect_foreground_application();
    if (!inspection.application.has_value()) {
      return;
    }
    std::string name = inspection.application->executable_path.stem().string();
    if (name.empty()) {
      return;
    }
    std::scoped_lock lock(mutex_);
    active_application_ = std::move(name);
  }

  void drain_audio(
      ReplayTimelineClock& timeline,
      const std::function<PrivacyOutputPlan(std::chrono::nanoseconds)>& privacy_plan_at,
      const std::function<bool(std::chrono::nanoseconds, std::chrono::nanoseconds)>&
          crosses_privacy_transition) {
    std::scoped_lock lock(mutex_);
    const auto newest = segmenter_.newest_timestamp();
    const auto horizon = newest > options_.segment_config.retention
                             ? newest - options_.segment_config.retention
                             : std::chrono::nanoseconds::zero();
    for (auto& ring : audio_rings_) {
      if (ring->started) {
        ring->append(timeline, privacy_plan_at, crosses_privacy_transition);
        ring->trim(horizon);
      }
    }
  }

  void teardown() {
    if (source_ != nullptr) {
      source_->stop();
    }
    for (auto& ring : audio_rings_) {
      ring->session.stop();
    }
    if (encoder_ != nullptr) {
      encoder_->stop();
    }
  }

  [[nodiscard]] bool update_health_from_source() {
    if (source_ == nullptr) {
      return true;
    }
    const ReplayCaptureHealth source_health =
        replay_capture_health(source_->stats().state);
    if (source_health == ReplayCaptureHealth::running) {
      return true;
    }
    if (source_health == ReplayCaptureHealth::stopped && !running_.load()) {
      return true;
    }
    set_health(source_health);
    if (source_health == ReplayCaptureHealth::target_lost) {
      static_cast<void>(set_error("The configured capture target closed."));
    } else {
      static_cast<void>(set_error("The configured capture source failed."));
    }
    return false;
  }

  void set_health(const ReplayCaptureHealth health) noexcept {
    std::scoped_lock lock(mutex_);
    capture_health_ = health;
  }

  [[nodiscard]] media::ReplayFreezeResult mux_clip(
      std::vector<media::ReplaySegment> segments,
      std::vector<std::vector<media::EncodedPacket>> audio,
      std::vector<media::PcmAudioTrackConfig> audio_configs, const std::uint32_t width,
      const std::uint32_t height, const std::chrono::nanoseconds window,
      const std::filesystem::path& output_path) const {
    const auto start = media::select_freeze_start(segments, window);
    if (!start.has_value()) {
      return media::ReplayFreezeResult{.error = media::ReplayFreezeError::empty_buffer,
                                       .detail = "The replay buffer holds no segments to freeze."};
    }
    const auto clip_zero = segments[*start].global_start;
    auto stream = media::assemble_freeze_clip(segments, *start);
    if (stream.empty()) {
      return media::ReplayFreezeResult{.error = media::ReplayFreezeError::empty_buffer,
                                       .detail = "The selected replay window contains no packets."};
    }
    // Build the compatibility mix first so ordinary players, which play only the first audio track,
    // hear game audio and voice together. The isolated tracks follow for editing.
    std::vector<media::MixSource> mix_sources;
    std::vector<std::vector<media::EncodedPacket>> isolated;
    for (std::size_t index = 0; index < audio.size(); ++index) {
      auto sliced = media::slice_audio_for_clip(audio[index], clip_zero);
      if (sliced.empty()) {
        isolated.push_back(std::move(sliced));
        continue;
      }
      // Each contiguous run is mixed at its own offset, so a silent or privacy gap stays a gap.
      std::vector<std::byte> raw;
      auto run_start = sliced.front().timestamp;
      for (std::size_t packet = 0; packet < sliced.size(); ++packet) {
        raw.insert(raw.end(), sliced[packet].data.begin(), sliced[packet].data.end());
        const bool run_ends =
            packet + 1 == sliced.size() ||
            sliced[packet + 1].timestamp > sliced[packet].timestamp + sliced[packet].duration;
        if (!run_ends) {
          continue;
        }
        mix_sources.push_back(media::MixSource{
            .samples = media::convert_pcm_to_export_format(raw, audio_configs[index].format,
                                                           audio_configs[index].sample_rate,
                                                           audio_configs[index].channel_count),
            .offset = run_start,
        });
        raw.clear();
        if (packet + 1 < sliced.size()) {
          run_start = sliced[packet + 1].timestamp;
        }
      }
      isolated.push_back(std::move(sliced));
    }

    std::vector<media::PcmAudioTrackConfig> muxer_audio_tracks;
    if (!mix_sources.empty()) {
      const auto mixed = media::mix_export_audio(mix_sources);
      auto mix_packets = media::packetize_export_audio(mixed, mix_track_id,
                                                       std::chrono::nanoseconds::zero(),
                                                       std::chrono::milliseconds{20});
      if (!mix_packets.empty()) {
        muxer_audio_tracks.push_back({.id = mix_track_id,
                                      .name = "Mix",
                                      .format = media::PcmSampleFormat::signed_16_le,
                                      .sample_rate = media::export_sample_rate,
                                      .channel_count = media::export_channel_count});
        for (auto& packet : mix_packets) {
          stream.push_back(std::move(packet));
        }
      }
    }
    for (std::size_t index = 0; index < isolated.size(); ++index) {
      if (isolated[index].empty()) {
        continue;
      }
      muxer_audio_tracks.push_back(audio_configs[index]);
      for (auto& packet : isolated[index]) {
        stream.push_back(std::move(packet));
      }
    }
    audio_configs = std::move(muxer_audio_tracks);
    stream = media::order_packets_for_muxer(std::move(stream));

    media::MatroskaSegmentMuxer muxer({
        .final_path = output_path,
        .video = {.id = 1,
                  .pixel_width = width,
                  .pixel_height = height,
                  .default_frame_duration = frame_duration_},
        .audio_tracks = std::move(audio_configs),
    });
    auto muxer_result = muxer.start();
    if (!muxer_result.succeeded) {
      return media::ReplayFreezeResult{.error = media::ReplayFreezeError::muxer_failed,
                                       .detail = "Freeze muxer failed to start: " +
                                                 muxer_result.detail};
    }
    for (const media::EncodedPacket& packet : stream) {
      muxer_result = muxer.write_packet(packet);
      if (!muxer_result.succeeded) {
        muxer.abort();
        return media::ReplayFreezeResult{.error = media::ReplayFreezeError::muxer_failed,
                                         .detail = "Freeze muxer rejected a packet: " +
                                                   muxer_result.detail};
      }
    }
    muxer_result = muxer.finalize();
    if (!muxer_result.succeeded) {
      return media::ReplayFreezeResult{.error = media::ReplayFreezeError::muxer_failed,
                                       .detail = "Freeze finalize failed: " + muxer_result.detail};
    }
    const auto report = media::validate_matroska_segment(output_path);
    if (!report.valid) {
      return media::ReplayFreezeResult{.error = media::ReplayFreezeError::validation_failed,
                                       .detail = "Frozen clip failed validation: " + report.detail};
    }
    return media::ReplayFreezeResult{
        .succeeded = true,
        .detail = "Replay clip frozen and validated.",
        .path = output_path,
        .clip_duration = std::chrono::nanoseconds{static_cast<std::int64_t>(report.duration_ns)},
        .segment_count = segments.size() - *start,
    };
  }

  [[nodiscard]] bool set_error(std::string message) {
    std::scoped_lock lock(mutex_);
    last_error_ = std::move(message);
    return false;
  }

  ReplayRecorderOptions options_;
  mutable std::mutex mutex_;
  std::atomic_bool running_{};
  std::thread worker_;

  std::unique_ptr<naddle::capture::FrameSource> source_;
  std::unique_ptr<encoding::H264StreamEncoder> encoder_;
  std::vector<std::unique_ptr<AudioTrackRing>> audio_rings_;
  std::optional<naddle::capture::GpuFrame> first_frame_;
  Microsoft::WRL::ComPtr<ID3D11Texture2D> black_frame_;
  std::uint32_t black_frame_width_{};
  std::uint32_t black_frame_height_{};

  media::ReplaySegmenter segmenter_;
  std::chrono::nanoseconds frame_duration_{};
  std::uint32_t width_{};
  std::uint32_t height_{};
  std::uint32_t capture_width_{};
  std::uint32_t capture_height_{};
  std::uint64_t encoded_frames_{};
  std::string encoder_name_;
  bool hardware_encoder_{};
  ReplayPrivacyControl privacy_control_;
  std::mutex privacy_transition_mutex_;
  std::vector<PrivacyTransition> privacy_transitions_;
  ReplayCaptureHealth capture_health_{ReplayCaptureHealth::stopped};
  std::string active_application_;
  std::string last_error_;
};

ReplayRecorder::ReplayRecorder(ReplayRecorderOptions options)
    : impl_(std::make_unique<Impl>(std::move(options))) {}

ReplayRecorder::~ReplayRecorder() = default;

bool ReplayRecorder::start() {
  return impl_->start();
}

void ReplayRecorder::stop() noexcept {
  impl_->stop();
}

bool ReplayRecorder::set_privacy_mode(const ReplayPrivacyMode mode) noexcept {
  return impl_->set_privacy_mode(mode);
}

media::ReplayFreezeResult ReplayRecorder::freeze_last(const std::chrono::nanoseconds window,
                                                      const std::filesystem::path& output_path) {
  return impl_->freeze_last(window, output_path);
}

ReplayRecorderStats ReplayRecorder::stats() const {
  return impl_->stats();
}

std::string ReplayRecorder::last_error() const {
  return impl_->last_error();
}

}  // namespace naddle::recording
