#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <mutex>
#include <naddle/config/configuration_store.hpp>
#include <naddle/config/profiles.hpp>
#include <naddle/config/settings.hpp>
#include <naddle/capture/source_enumerator.hpp>
#include <naddle/core/diagnostics.hpp>
#include <naddle/core/version.hpp>
#include <naddle/game/foreground.hpp>
#include <naddle/game/capture_policy.hpp>
#include <naddle/game/profile_switch_policy.hpp>
#include <naddle/input/hotkey.hpp>
#include <naddle/input/hotkey_manager.hpp>
#include <naddle/library/catalog.hpp>
#include <naddle/library/catalog_store.hpp>
#include <naddle/recorder/coordinator.hpp>
#include <naddle/recording/replay_recorder.hpp>
#include <naddle/runtime/command_dispatcher.hpp>
#include <naddle/service/ipc.hpp>
#include <naddle/storage/pressure_policy.hpp>
#include <naddle/system/capabilities.hpp>
#include <naddle/system/recommendation.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

using namespace std::chrono_literals;

// Supplies the persisted configuration so the coordinator has a pipeline to start. The desktop UI
// never sends settings, so the host applies its stored settings itself at startup.
class HostSettingsSource final : public naddle::runtime::RuntimeSettingsSource {
 public:
  explicit HostSettingsSource(naddle::AppSettings settings) : settings_(std::move(settings)) {}

  [[nodiscard]] std::optional<naddle::runtime::ResolvedSettings> load(
      const std::uint64_t /*revision*/) override {
    return naddle::runtime::ResolvedSettings{
        .settings = settings_,
        .change = naddle::recorder::SettingsChange::RestartRequired,
    };
  }

  void replace(naddle::AppSettings settings) { settings_ = std::move(settings); }

 private:
  naddle::AppSettings settings_;
};

[[nodiscard]] std::filesystem::path naddle_directory() {
  std::filesystem::path directory;
  wchar_t* profile = nullptr;
  std::size_t length = 0;
  if (_wdupenv_s(&profile, &length, L"USERPROFILE") == 0 && profile != nullptr) {
    directory = std::filesystem::path(profile) / L"Videos" / L"Naddle";
    free(profile);
  }
  if (directory.empty()) {
    directory = std::filesystem::temp_directory_path() / "Naddle";
  }
  std::error_code error;
  std::filesystem::create_directories(directory, error);
  return directory;
}

[[nodiscard]] std::filesystem::path configuration_path() {
  return naddle_directory() / "config.naddle";
}

// Probes the machine and writes a conservative profile matched to its GPU, encoders, and free disk
// space. This runs once, when no configuration exists yet, so a fresh install records sensibly
// without the user configuring anything.
[[nodiscard]] naddle::config::ConfigurationDocument run_first_run_setup() {
  const auto capabilities = naddle::scan_system_capabilities();

  ULARGE_INTEGER free_bytes{};
  const bool storage_known =
      GetDiskFreeSpaceExW(naddle_directory().wstring().c_str(), &free_bytes, nullptr, nullptr) !=
      FALSE;

  const auto profile = naddle::recommend_first_run_profile(naddle::RecommendationInput{
      .capabilities = capabilities,
      .source_width = static_cast<std::uint32_t>(GetSystemMetrics(SM_CXSCREEN)),
      .source_height = static_cast<std::uint32_t>(GetSystemMetrics(SM_CYSCREEN)),
      .storage_capacity_known = storage_known,
      .storage_bytes_available = storage_known ? free_bytes.QuadPart : 0,
      .storage_directory = naddle_directory() / "clips",
  });

  std::cout << "first run: probing this machine\n"
            << "  recording supported: " << (profile.recorder_supported ? "yes" : "no") << '\n'
            << "  recommended: " << profile.settings.video.width << 'x'
            << profile.settings.video.height << " at " << profile.settings.video.frames_per_second
            << " fps, " << profile.settings.video.bitrate_bits_per_second / 1'000'000
            << " Mbps, encoder " << naddle::to_string(profile.settings.video.encoder) << '\n';
  for (const std::string& note : profile.notes) {
    std::cout << "  note: " << note << '\n';
  }

  naddle::config::ConfigurationDocument document;
  document.settings = profile.settings;
  const naddle::config::ConfigurationStore store(configuration_path());
  if (!store.save(document).saved) {
    std::cout << "  the recommended profile could not be saved; using it for this run only\n";
  }
  return document;
}

// Loads the persisted configuration, always returning a usable document: a missing file triggers
// first-run setup, and a corrupt one falls back to validated defaults so the host can still run.
[[nodiscard]] naddle::config::ConfigurationDocument load_configuration() {
  const naddle::config::ConfigurationStore store(configuration_path());
  const auto result = store.load();
  if (result.disposition == naddle::config::ConfigurationLoadDisposition::missing_defaults) {
    return run_first_run_setup();
  }
  if (result.can_apply()) {
    return result.document;
  }
  return {};
}

// Translates persisted settings into the replay recorder's runtime options.
[[nodiscard]] naddle::recording::ReplayRecorderOptions recorder_options(
    const naddle::AppSettings& settings, naddle::recording::ReplayCaptureTarget capture_target) {
  std::uint32_t retention_seconds = 30;
  for (const std::uint32_t duration : settings.replay.clip_durations_seconds) {
    retention_seconds = std::max(retention_seconds, duration);
  }
  auto preference = naddle::encoding::StreamEncoderPreference::PreferHardware;
  if (settings.video.encoder == naddle::EncoderPreference::cpu) {
    preference = naddle::encoding::StreamEncoderPreference::RequireSoftware;
  }
  return naddle::recording::ReplayRecorderOptions{
      .capture_target = std::move(capture_target),
      .segment_config = {.target_segment_duration =
                             std::chrono::seconds{std::max<std::uint32_t>(
                                 settings.replay.segment_duration_seconds, 1)},
                         .retention = std::chrono::seconds{retention_seconds}},
      .frames_per_second = std::max<std::uint32_t>(settings.video.frames_per_second, 1),
      .bitrate = std::max<std::uint32_t>(settings.video.bitrate_bits_per_second, 1'000'000),
      // The configured resolution is a ceiling: capture stays native and the encoder scales down.
      .maximum_width = settings.video.width,
      .maximum_height = settings.video.height,
      .capture_system_audio = settings.audio.game_track || settings.audio.compatibility_mix,
      .capture_microphone = settings.audio.microphone_track,
      .voice_chat_process =
          settings.audio.voice_chat_track ? settings.audio.voice_chat_process : std::string{},
      .encoder_preference = preference,
  };
}

// Resolve only immediately before starting a replay. Window IDs are session-lifetime values and
// must never be persisted as native handles or reused after an application closes.
[[nodiscard]] std::optional<naddle::recording::ReplayCaptureTarget> resolve_capture_target(
    const naddle::AppSettings& settings, const naddle::game::ForegroundInspection& foreground) {
  if (settings.capture_mode == naddle::CaptureMode::display) {
    const auto displays = naddle::capture::enumerate_displays();
    const auto found = std::ranges::find(displays.sources, settings.capture_target_id,
                                         &naddle::capture::DisplaySource::id);
    if (found == displays.sources.end()) {
      return std::nullopt;
    }
    return naddle::recording::ReplayCaptureTarget{
        .target = naddle::capture::frame_source_target(*found)};
  }

  const auto windows = naddle::capture::enumerate_windows();
  if (settings.capture_mode == naddle::CaptureMode::window) {
    const auto found = std::ranges::find(windows.sources, settings.capture_target_id,
                                         &naddle::capture::WindowSource::id);
    if (found == windows.sources.end()) {
      return std::nullopt;
    }
    return naddle::recording::ReplayCaptureTarget{
        .target = naddle::capture::frame_source_target(*found)};
  }
  if (settings.capture_mode != naddle::CaptureMode::automatic_game ||
      !foreground.application.has_value()) {
    return std::nullopt;
  }
  const auto& application = *foreground.application;
  const auto found = std::ranges::find_if(windows.sources, [&application](const auto& window) {
    return window.native_handle == application.native_window_handle &&
           window.process_id == application.process_id;
  });
  if (found == windows.sources.end()) {
    return std::nullopt;
  }
  return naddle::recording::ReplayCaptureTarget{
      .target = naddle::capture::frame_source_target(*found)};
}

[[nodiscard]] std::filesystem::path clips_directory() {
  const auto directory = naddle_directory() / "clips";
  std::error_code error;
  std::filesystem::create_directories(directory, error);
  return directory;
}

[[nodiscard]] std::filesystem::path configured_clips_directory(const naddle::AppSettings& settings) {
  const auto directory = settings.replay.storage_directory.empty()
                             ? naddle_directory() / "clips"
                             : settings.replay.storage_directory;
  std::error_code error;
  std::filesystem::create_directories(directory, error);
  return directory;
}

[[nodiscard]] std::filesystem::path catalog_path() {
  return naddle_directory() / "catalog.naddle";
}

[[nodiscard]] std::filesystem::path logs_directory() {
  const auto directory = naddle_directory() / "logs";
  std::error_code error;
  std::filesystem::create_directories(directory, error);
  return directory;
}

// Presence of this file while the host is not running means the previous session ended without a
// clean shutdown.
[[nodiscard]] std::filesystem::path session_marker_path() {
  return naddle_directory() / "session.lock";
}

// Diagnostics are written locally and never leave the machine, but they still must not grow without
// bound, so only the newest few runs are kept.
void prune_old_logs(const std::size_t keep) {
  std::vector<std::filesystem::path> logs;
  std::error_code error;
  for (const auto& entry : std::filesystem::directory_iterator(logs_directory(), error)) {
    if (entry.is_regular_file(error) && entry.path().extension() == ".log") {
      logs.push_back(entry.path());
    }
  }
  if (logs.size() <= keep) {
    return;
  }
  std::ranges::sort(logs);  // Names are timestamped, so lexical order is chronological.
  for (std::size_t index = 0; index + keep < logs.size(); ++index) {
    std::filesystem::remove(logs[index], error);
  }
}

// A clip that was being muxed when the process died leaves a .partial file behind. These can never
// be completed, so recovery removes them rather than leaving unusable files in the library.
[[nodiscard]] std::size_t sweep_partial_clips(const std::filesystem::path& root) {
  std::size_t removed = 0;
  std::error_code error;
  // Clips live in per-game folders. Only that depth and only Naddle's own suffix are touched,
  // because the clip root can be a folder the user also keeps other files in.
  for (auto entry = std::filesystem::recursive_directory_iterator(root, error);
       !error && entry != std::filesystem::recursive_directory_iterator(); entry.increment(error)) {
    if (entry.depth() >= 1) {
      entry.disable_recursion_pending();
    }
    std::error_code entry_error;
    if (entry->is_regular_file(entry_error) &&
        entry->path().filename().wstring().ends_with(L".mkv.partial")) {
      if (std::filesystem::remove(entry->path(), entry_error)) {
        ++removed;
      }
    }
  }
  return removed;
}

[[nodiscard]] std::string timestamped_log_name() {
  const auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
  std::tm parts{};
  localtime_s(&parts, &now);
  char text[32]{};
  std::strftime(text, sizeof(text), "naddle-%Y%m%d-%H%M%S.log", &parts);
  return text;
}

// Clip identifiers are canonical UUIDs, which the catalog validates strictly.
[[nodiscard]] std::optional<naddle::library::ClipId> make_clip_id() {
  GUID guid{};
  if (FAILED(CoCreateGuid(&guid))) {
    return std::nullopt;
  }
  char text[37]{};
  std::snprintf(text, sizeof(text), "%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                static_cast<unsigned long>(guid.Data1), guid.Data2, guid.Data3, guid.Data4[0],
                guid.Data4[1], guid.Data4[2], guid.Data4[3], guid.Data4[4], guid.Data4[5],
                guid.Data4[6], guid.Data4[7]);
  return naddle::library::ClipId::parse(text);
}

[[nodiscard]] naddle::library::Timestamp now_timestamp() {
  return std::chrono::time_point_cast<std::chrono::milliseconds>(
      std::chrono::system_clock::now());
}

// Binds the recorder coordinator to the real capture pipeline. Coordinator port callbacks arrive on
// the serialized dispatch thread and must return promptly, so slow work (starting capture, freezing
// a clip) is handed to a worker thread that reports completion back into the coordinator.
class RecorderHost final : public naddle::recorder::RecorderPorts {
 public:
  RecorderHost()
      : configuration_(load_configuration()),
        settings_source_(configuration_.settings),
        coordinator_(*this),
        dispatcher_(coordinator_, settings_source_),
        clips_directory_(configured_clips_directory(configuration_.settings)),
        catalog_store_(clips_directory_ / "catalog.naddle") {}

  // Diagnostics are local-only, but they remain the user's choice to keep.
  void disable_logging() { logging_enabled_ = false; }

  [[nodiscard]] bool start() {
    start_diagnostics();
    recover_from_unclean_shutdown();

    // Restore any previously catalogued clips so new saves append rather than replace.
    if (const auto loaded = catalog_store_.load_or_create(); loaded.snapshot.has_value()) {
      static_cast<void>(catalog_.restore(*loaded.snapshot));
    }
    worker_ = std::thread([this] { worker_loop(); });

    if (!server_.start([this](const naddle::service::Message& request) {
          std::scoped_lock lock(state_mutex_);
          // Studio writes the durable document before asking the host to apply a revision. Reload
          // it here, inside the dispatcher serialization boundary, so a running host never keeps
          // an older in-memory copy after Studio saves settings.
          if (request.kind == naddle::service::MessageKind::apply_settings &&
              !reload_configuration_from_disk()) {
            return naddle::service::make_command_result(
                request.request_id,
                {.code = naddle::service::CommandCode::invalid_settings_revision,
                 .detail = "The saved settings could not be loaded."});
          }
          if (const auto revision = naddle::service::parse_settings_revision(request);
              revision.has_value()) {
            next_settings_revision_ = std::max(next_settings_revision_, *revision + 1);
          }
          return dispatcher_.dispatch(request);
        })) {
      std::cerr << "The recorder pipe server failed to start: " << server_.last_error() << '\n';
      shutdown_worker();
      return false;
    }

    // Configure the pipeline so the UI's Start button has something to start.
    {
      std::scoped_lock lock(state_mutex_);
      static_cast<void>(dispatcher_.dispatch(naddle::service::make_apply_settings(next_id(), 1)));
    }

    hotkeys_ = std::make_unique<naddle::input::HotkeyManager>(
        naddle::input::HotkeyManagerOptions{.bindings = configuration_.replay_hotkeys});
    hotkeys_running_ = hotkeys_->start();
    if (hotkeys_running_) {
      hotkey_thread_ = std::thread([this] { hotkey_loop(); });
    }
    profile_thread_ = std::thread([this] { profile_watch_loop(); });
    return true;
  }

  void stop() {
    if (stopping_.exchange(true)) {
      return;
    }
    if (hotkeys_running_) {
      hotkeys_->stop();
      if (hotkey_thread_.joinable()) {
        hotkey_thread_.join();
      }
    }
    if (profile_thread_.joinable()) {
      profile_thread_.join();
    }
    server_.stop();
    shutdown_worker();
    if (recorder_ != nullptr) {
      recorder_->stop();
    }
    log(naddle::LogLevel::info, "Recorder host stopped cleanly");
    clear_session_marker();
  }

  [[nodiscard]] std::filesystem::path clips_directory_path() const { return clips_directory_; }

  [[nodiscard]] naddle::runtime::SanitizedRuntimeStatus status() {
    std::scoped_lock lock(state_mutex_);
    auto status = dispatcher_.sanitized_status();
    if (storage_paused_) {
      status.health = naddle::runtime::RecorderHealth::storage_paused;
      return status;
    }
    if (recorder_ == nullptr || !recorder_->stats().running) {
      return status;
    }
    const auto stats = recorder_->stats();
    if (stats.capture_health != naddle::recording::ReplayCaptureHealth::running) {
      status.health = naddle::runtime::RecorderHealth::faulted;
    } else if (stats.privacy_mode ==
               naddle::recording::ReplayPrivacyMode::black_video_microphone_only) {
      status.health = naddle::runtime::RecorderHealth::privacy_masking;
    } else if (stats.privacy_mode == naddle::recording::ReplayPrivacyMode::pause_all) {
      status.health = naddle::runtime::RecorderHealth::privacy_paused;
    } else if (!stats.hardware_encoder) {
      status.health = naddle::runtime::RecorderHealth::cpu_encoding;
    }
    return status;
  }

  // Tray actions use the same serialized dispatcher as IPC and hotkeys. This keeps the small
  // always-on shell independent of Studio while preserving the recorder's normal lifecycle.
  [[nodiscard]] bool save_default_clip() {
    std::scoped_lock lock(state_mutex_);
    const auto durations = configuration_.settings.replay.clip_durations_seconds;
    const std::uint32_t seconds = durations.empty() ? 30 : durations.front();
    const auto response = dispatcher_.dispatch(
        naddle::service::make_save_clip(next_id(), seconds * 1'000U));
    const auto result = naddle::service::parse_command_result(response);
    return result.has_value() && result->code == naddle::service::CommandCode::success;
  }

  [[nodiscard]] bool toggle_manual_pause() {
    std::scoped_lock lock(state_mutex_);
    manual_paused_ = !manual_paused_;
    enqueue({.kind = ActionKind::privacy,
             .privacy_mode = manual_paused_ ? naddle::recording::ReplayPrivacyMode::pause_all
                                            : naddle::recording::ReplayPrivacyMode::live});
    return manual_paused_;
  }

  [[nodiscard]] bool toggle_microphone() {
    return update_settings([](naddle::AppSettings& settings) {
      settings.audio.microphone_track = !settings.audio.microphone_track;
    });
  }

  [[nodiscard]] bool select_profile(const naddle::ResourceProfile profile) {
    return update_settings([profile](naddle::AppSettings& settings) {
      settings.resource_profile = profile;
    });
  }

  [[nodiscard]] bool cycle_focus_privacy() {
    return update_settings([](naddle::AppSettings& settings) {
      switch (settings.focus_privacy_mode) {
        case naddle::FocusPrivacyMode::black_video_keep_microphone:
          settings.focus_privacy_mode = naddle::FocusPrivacyMode::pause_capture;
          break;
        case naddle::FocusPrivacyMode::pause_capture:
          settings.focus_privacy_mode = naddle::FocusPrivacyMode::continue_capture;
          break;
        case naddle::FocusPrivacyMode::continue_capture:
          settings.focus_privacy_mode = naddle::FocusPrivacyMode::black_video_keep_microphone;
          break;
      }
    });
  }

  [[nodiscard]] bool microphone_enabled() const {
    std::scoped_lock lock(state_mutex_);
    return configuration_.settings.audio.microphone_track;
  }

  [[nodiscard]] naddle::ResourceProfile selected_profile() const {
    std::scoped_lock lock(state_mutex_);
    return configuration_.settings.resource_profile;
  }

  [[nodiscard]] naddle::FocusPrivacyMode focus_privacy_mode() const {
    std::scoped_lock lock(state_mutex_);
    return configuration_.settings.focus_privacy_mode;
  }

  [[nodiscard]] std::uint64_t storage_event_generation() const {
    std::scoped_lock lock(state_mutex_);
    return storage_event_generation_;
  }

  [[nodiscard]] bool storage_paused() const {
    std::scoped_lock lock(state_mutex_);
    return storage_paused_;
  }

  // RecorderPorts: these run under state_mutex_ on the dispatch thread and only enqueue work.
  void start_pipeline(const naddle::recorder::RecorderConfiguration& configuration) noexcept override {
    enqueue({.kind = ActionKind::start, .configuration = configuration});
  }
  void stop_pipeline() noexcept override { enqueue({.kind = ActionKind::stop}); }
  void apply_live_settings(
      const naddle::recorder::RecorderConfiguration& /*configuration*/) noexcept override {}
  void finalize_clip(const naddle::recorder::FinalizationJob& job) noexcept override {
    enqueue({.kind = ActionKind::finalize, .job = job});
  }
  void retry_subsystem(naddle::recorder::RecorderSubsystem, std::uint32_t,
                       const naddle::recorder::RecorderConfiguration& configuration) noexcept override {
    enqueue({.kind = ActionKind::start, .configuration = configuration});
  }

 private:
  enum class ActionKind { start, stop, finalize, privacy };
  struct Action {
    ActionKind kind{};
    naddle::recorder::FinalizationJob job{};
    naddle::recorder::RecorderConfiguration configuration{};
    naddle::recording::ReplayPrivacyMode privacy_mode{naddle::recording::ReplayPrivacyMode::live};
  };

  [[nodiscard]] std::uint64_t next_id() { return next_request_id_++; }

  [[nodiscard]] naddle::config::ConfigurationDocument configuration_snapshot() const {
    std::scoped_lock lock(state_mutex_);
    return configuration_;
  }

  // Persist first, then expose a new revision to the runtime. A failed write leaves both the
  // active capture policy and the next-start policy unchanged.
  [[nodiscard]] bool update_settings(const std::function<void(naddle::AppSettings&)>& update) {
    std::scoped_lock lock(state_mutex_);
    auto candidate = configuration_;
    update(candidate.settings);
    if (naddle::has_validation_errors(naddle::validate_settings(candidate.settings)) ||
        !naddle::config::ConfigurationStore(configuration_path()).save(candidate).saved) {
      return false;
    }
    configuration_ = std::move(candidate);
    settings_source_.replace(configuration_.settings);
    const auto response = dispatcher_.dispatch(
        naddle::service::make_apply_settings(next_id(), next_settings_revision_++));
    const auto result = naddle::service::parse_command_result(response);
    return result.has_value() && result->code == naddle::service::CommandCode::success;
  }

  [[nodiscard]] bool reload_configuration_from_disk() {
    const auto loaded = naddle::config::ConfigurationStore(configuration_path()).load();
    if (!loaded.can_apply()) {
      return false;
    }
    const auto next_clips_directory = configured_clips_directory(loaded.document.settings);
    if (next_clips_directory != clips_directory_) {
      clips_directory_ = next_clips_directory;
      catalog_store_ = naddle::library::CatalogStore(clips_directory_ / "catalog.naddle");
      if (const auto catalog = catalog_store_.load_or_create(); catalog.snapshot.has_value()) {
        static_cast<void>(catalog_.restore(*catalog.snapshot));
      }
    }
    configuration_ = loaded.document;
    settings_source_.replace(configuration_.settings);
    return true;
  }

  void enqueue(Action action) {
    {
      std::scoped_lock lock(worker_mutex_);
      // Focus polling can observe the same privacy decision every 500 ms. Remember the most
      // recently requested mode across both queued and already-applied work so those observations
      // do not build an unbounded sequence of identical worker actions.
      if (action.kind == ActionKind::privacy) {
        if (last_requested_privacy_mode_.has_value() &&
            *last_requested_privacy_mode_ == action.privacy_mode) {
          return;
        }
        last_requested_privacy_mode_ = action.privacy_mode;
      } else if (action.kind == ActionKind::start || action.kind == ActionKind::stop) {
        // A new recorder instance begins live, so a following privacy request must not be
        // discarded just because the prior instance saw the same mode.
        last_requested_privacy_mode_.reset();
      }
      actions_.push_back(std::move(action));
    }
    worker_signal_.notify_one();
  }

  void shutdown_worker() {
    {
      std::scoped_lock lock(worker_mutex_);
      worker_done_ = true;
    }
    worker_signal_.notify_one();
    if (worker_.joinable()) {
      worker_.join();
    }
  }

  // Stats are read from several places, including while the pipeline is stopped.
  [[nodiscard]] naddle::recording::ReplayRecorderStats recorder_stats() const {
    return recorder_ != nullptr ? recorder_->stats() : naddle::recording::ReplayRecorderStats{};
  }

  [[nodiscard]] naddle::recorder::ActivePipelineSummary summary_for(
      const naddle::recorder::RecorderConfiguration& configuration) {
    naddle::recorder::ActivePipelineSummary summary{
        .settings_revision = configuration.revision,
        .target = configuration.target,
        .audio = configuration.audio,
        .encoder = configuration.encoder,
    };
    const auto stats = recorder_stats();
    summary.encoder.name = stats.encoder_name;
    summary.encoder.width = stats.width;
    summary.encoder.height = stats.height;
    summary.encoder.frames_per_second = 60;
    summary.encoder.hardware = stats.hardware_encoder;
    summary.audio.tracks.clear();
    for (std::size_t index = 0; index < stats.audio_track_count; ++index) {
      summary.audio.tracks.emplace_back(index == 0 ? "system" : "microphone");
    }
    return summary;
  }

  // Chooses the settings for this pipeline: the defaults, or a per-game profile when one matches
  // the executable currently in the foreground.
  [[nodiscard]] naddle::config::EffectiveSettings settings_for_this_run() {
    const auto configuration = configuration_snapshot();
    const auto inspection = naddle::game::inspect_foreground_application();
    const std::filesystem::path executable =
        inspection.application.has_value() ? inspection.application->executable_path
                                           : std::filesystem::path{};
    const auto effective = naddle::config::resolve_effective_settings(
        configuration.settings, configuration.profiles, executable);
    if (effective.profile_index.has_value()) {
      std::cout << "profile: " << configuration.profiles[*effective.profile_index].name
                << " (matched " << executable.filename().string() << ")\n";
    }
    return effective;
  }

  void run_start(const naddle::recorder::RecorderConfiguration& configuration) {
    // Rebuild the recorder so the matching profile's capture settings take effect.
    const auto foreground = naddle::game::inspect_foreground_application();
    const auto effective = settings_for_this_run();
    const naddle::AppSettings& settings = effective.settings;
    const auto policy = naddle::game::decide_capture_policy(settings, foreground.application,
                                                              std::nullopt);
    const auto target = resolve_capture_target(settings, foreground);
    if (policy.action != naddle::game::CapturePolicyAction::arm || !target.has_value()) {
      const std::string detail = target.has_value()
                                     ? std::string(policy.reason)
                                     : std::string("The selected capture target is unavailable.");
      std::scoped_lock lock(state_mutex_);
      std::cout << "pipeline waiting: " << detail << '\n';
      static_cast<void>(coordinator_.report_fault(naddle::recorder::RecorderSubsystem::Capture,
                                                  false, "Capture target unavailable", detail));
      return;
    }
    auto options = recorder_options(settings, *target);
    {
      std::scoped_lock lock(state_mutex_);
      // A restart must not capture even its first frame while the user has paused.
      options.start_paused = manual_paused_;
    }
    auto next = std::make_unique<naddle::recording::ReplayRecorder>(std::move(options));
    const bool ok = next->start();
    // Published under the lock because status and the watcher thread read recorder_.
    std::scoped_lock lock(state_mutex_);
    recorder_ = std::move(next);
    if (ok) {
      // A restart builds a live recorder; the user's pause must outlive it.
      if (manual_paused_) {
        static_cast<void>(
            recorder_->set_privacy_mode(naddle::recording::ReplayPrivacyMode::pause_all));
      }
      applied_profile_ = {.initialized = true, .profile_index = effective.profile_index};
      if (settings.capture_mode == naddle::CaptureMode::automatic_game &&
          foreground.application.has_value()) {
        active_capture_target_ = naddle::game::ActiveCaptureTarget{
            .mode = naddle::CaptureMode::automatic_game,
            .target_id = target->target.source_id,
            .executable_filename = foreground.application->executable_filename,
            .focused = true,
        };
      }
      const auto stats = recorder_->stats();
      std::cout << "pipeline started: capture " << stats.capture_width << 'x'
                << stats.capture_height << " -> encode " << stats.width << 'x' << stats.height
                << " on " << stats.encoder_name << " ("
                << (stats.hardware_encoder ? "hardware" : "software") << "), "
                << stats.audio_track_count << " audio track(s)\n";
      static_cast<void>(coordinator_.pipeline_started(summary_for(configuration)));
    } else {
      std::cout << "pipeline failed: " << recorder_->last_error() << '\n';
      static_cast<void>(coordinator_.report_fault(naddle::recorder::RecorderSubsystem::Capture,
                                                  false, "Capture failed to start",
                                                  recorder_->last_error()));
    }
  }

  void run_stop() {
    if (recorder_ != nullptr) {
      recorder_->stop();
    }
    std::scoped_lock lock(state_mutex_);
    active_capture_target_.reset();
    storage_paused_ = false;
    std::cout << "pipeline stopped\n";
    static_cast<void>(coordinator_.pipeline_stopped());
  }

  void run_privacy(const naddle::recording::ReplayPrivacyMode mode) {
    if (recorder_ != nullptr) {
      static_cast<void>(recorder_->set_privacy_mode(mode));
    }
  }

  // Clips are named for the application that was in the foreground, so the library reads like a
  // list of sessions rather than numbered files.
  [[nodiscard]] std::string clip_game_label() const {
    std::string label = recorder_stats().active_application;
    std::string sanitized;
    for (const char character : label) {
      const bool safe = (character >= 'a' && character <= 'z') ||
                        (character >= 'A' && character <= 'Z') ||
                        (character >= '0' && character <= '9') || character == '-' ||
                        character == '_' || character == ' ';
      if (safe) {
        sanitized.push_back(character);
      }
    }
    while (!sanitized.empty() && sanitized.back() == ' ') {
      sanitized.pop_back();
    }
    if (sanitized.empty()) {
      sanitized = "naddle-clip";
    }
    return sanitized;
  }

  [[nodiscard]] std::string clip_basename(const naddle::recorder::FinalizationJob& job) const {
    return clip_game_label() + "-" + std::to_string(job.id);
  }

  // Job ids restart with each host run, so an existing name gets a numeric suffix rather than
  // colliding; the muxer refuses to overwrite an existing clip.
  [[nodiscard]] std::filesystem::path unique_clip_path(const std::string& game,
                                                        const std::string& basename) const {
    std::error_code error;
    const auto game_directory = clips_directory_ / game;
    std::filesystem::create_directories(game_directory, error);
    auto path = game_directory / (basename + ".mkv");
    for (int attempt = 2; std::filesystem::exists(path, error) && attempt < 1'000; ++attempt) {
      path = game_directory / (basename + "-" + std::to_string(attempt) + ".mkv");
    }
    return path;
  }

  void run_finalize(const naddle::recorder::FinalizationJob& job) {
    const std::string game = clip_game_label();
    const auto path = unique_clip_path(game, clip_basename(job));
    const auto result =
        recorder_->freeze_last(std::chrono::seconds{job.duration_seconds}, path);
    if (result.succeeded) {
      catalog_saved_clip(path, result.clip_duration);
    }
    std::scoped_lock lock(state_mutex_);
    if (result.succeeded) {
      std::cout << "clip saved: " << path.filename().string() << "  ("
                << result.clip_duration.count() / 1'000'000LL << " ms)\n";
    } else {
      std::cout << "clip save failed: " << result.detail << '\n';
    }
    static_cast<void>(
        coordinator_.finalization_completed(job.id, result.succeeded, result.detail));
  }

  // Opens this run's local log. Diagnostics stay on disk under the user's own folder; Naddle links
  // no networking libraries and has no code that could transmit them.
  void start_diagnostics() {
    if (!logging_enabled_) {
      return;
    }
    prune_old_logs(10);
    log_file_.open(logs_directory() / timestamped_log_name(), std::ios::out | std::ios::trunc);
    if (!log_file_) {
      return;
    }
    logger_.add_sink(std::make_shared<naddle::StreamLogSink>(log_file_));
    log(naddle::LogLevel::info, "Recorder host starting",
        {{"version", std::string(naddle::version)}});
  }

  void log(const naddle::LogLevel level, std::string message,
           std::vector<naddle::LogField> fields = {}) {
    if (logging_enabled_) {
      logger_.write(level, naddle::Subsystem::core, std::move(message), std::move(fields));
    }
  }

  // A marker file is written while the host runs and removed on a clean exit. Finding one at
  // startup means the last session died, so anything it left half-written is cleaned up.
  void recover_from_unclean_shutdown() {
    std::error_code error;
    if (std::filesystem::exists(session_marker_path(), error)) {
      const std::size_t removed = sweep_partial_clips(clips_directory_);
      std::cout << "recovered from an unclean shutdown";
      if (removed != 0) {
        std::cout << "; discarded " << removed << " incomplete clip file(s)";
      }
      std::cout << '\n';
      log(naddle::LogLevel::warning, "Recovered from an unclean shutdown",
          {{"discarded_partials", std::to_string(removed)}});
    }
    std::ofstream marker(session_marker_path(), std::ios::out | std::ios::trunc);
    marker << GetCurrentProcessId();
  }

  void clear_session_marker() {
    std::error_code error;
    std::filesystem::remove(session_marker_path(), error);
  }

  // Records a saved clip in the persistent catalog so the library has real metadata -- game, title,
  // duration, size, and timestamps -- rather than only what a directory listing can show. A clip
  // that fails to catalog is still a valid saved clip, so failures here are reported, not fatal.
  void catalog_saved_clip(const std::filesystem::path& path,
                          const std::chrono::nanoseconds duration) {
    const auto id = make_clip_id();
    if (!id.has_value()) {
      return;
    }
    std::error_code error;
    const auto size = std::filesystem::file_size(path, error);
    if (error) {
      return;
    }
    const auto stats = recorder_stats();
    const std::string game =
        stats.active_application.empty() ? std::string("Unknown") : stats.active_application;
    const auto stamp = now_timestamp();

    naddle::library::ClipRecord record{
        .id = *id,
        .title = path.stem().string(),
        .media_path = path,
        .media_size_bytes = size,
        .duration = std::chrono::duration_cast<std::chrono::milliseconds>(duration),
        .game_id = game,
        .game_name = game,
        .captured_at = stamp,
        .saved_at = stamp,
        .last_modified_at = stamp,
        // Revision one with the full range is the canonical "saved but never edited" state.
        .edits = {.revision = 1,
                  .trim_in = std::chrono::milliseconds::zero(),
                  .trim_out = std::chrono::duration_cast<std::chrono::milliseconds>(duration)},
    };

    std::scoped_lock lock(catalog_mutex_);
    const auto mutation = catalog_.upsert(std::move(record));
    if (!mutation.committed()) {
      std::cout << "clip not catalogued: " << mutation.detail;
      for (const naddle::library::ValidationIssue& issue : mutation.validation_issues) {
        std::cout << " [" << issue.field << ": " << issue.message << "]";
      }
      std::cout << '\n';
      return;
    }
    const auto saved = catalog_store_.save(catalog_.snapshot());
    if (!saved.saved) {
      std::cout << "catalog not saved: " << saved.detail << '\n';
    }
  }

  void worker_loop() {
    while (true) {
      Action action;
      {
        std::unique_lock lock(worker_mutex_);
        worker_signal_.wait(lock, [this] { return worker_done_ || !actions_.empty(); });
        if (worker_done_ && actions_.empty()) {
          return;
        }
        action = std::move(actions_.front());
        actions_.pop_front();
      }
      switch (action.kind) {
        case ActionKind::start:
          run_start(action.configuration);
          break;
        case ActionKind::stop:
          run_stop();
          break;
        case ActionKind::finalize:
          run_finalize(action.job);
          break;
        case ActionKind::privacy:
          run_privacy(action.privacy_mode);
          break;
      }
    }
  }

  // Watches the foreground application and restarts capture when a different profile should apply,
  // so alt-tabbing into a game picks up that game's settings without the user restarting anything.
  // Switching is debounced, and the policy defers while a clip is being finalized.
  void profile_watch_loop() {
    naddle::game::ForegroundDebouncer debouncer(std::chrono::seconds{2});
    while (!stopping_.load()) {
      std::this_thread::sleep_for(500ms);
      const auto now = std::chrono::steady_clock::now();
      const auto inspection = naddle::game::inspect_foreground_application();
      const auto configuration = configuration_snapshot();
      std::optional<naddle::game::ActiveCaptureTarget> active;
      bool buffering = false;
      bool manually_paused = false;
      bool storage_paused = false;
      bool capture_died = false;
      {
        std::scoped_lock lock(state_mutex_);
        buffering = coordinator_.status().state == naddle::recorder::RecorderState::Buffering;
        active = active_capture_target_;
        manually_paused = manual_paused_;
        storage_paused = storage_paused_;
        capture_died = buffering && recorder_ != nullptr && !recorder_->stats().running;
      }
      // A closed target or lost device stops the recorder without telling the coordinator. Stop
      // it properly and forget the debounced window so the next eligible one arms again.
      if (capture_died) {
        std::scoped_lock lock(state_mutex_);
        static_cast<void>(dispatcher_.dispatch(naddle::service::make_stop_buffering(next_id())));
        debouncer.reset();
        continue;
      }
      // The storage reserve applies in every capture mode, not only with an Auto Game target.
      if (buffering) {
        ULARGE_INTEGER free_bytes{};
        const bool free_space_known =
            GetDiskFreeSpaceExW(clips_directory_.c_str(), &free_bytes, nullptr, nullptr) != FALSE;
        const auto storage_action = naddle::storage::decide_storage_pressure({
            .capture_paused = storage_paused,
            .free_space_known = free_space_known,
            .free_bytes = free_space_known ? free_bytes.QuadPart : 0,
            .reserve_bytes = configuration.settings.replay.minimum_free_space_bytes,
        });
        if (storage_action != naddle::storage::StoragePressureAction::no_change) {
          std::scoped_lock lock(state_mutex_);
          if (storage_action == naddle::storage::StoragePressureAction::pause_capture) {
            storage_paused_ = true;
            ++storage_event_generation_;
            enqueue({.kind = ActionKind::privacy,
                     .privacy_mode = naddle::recording::ReplayPrivacyMode::pause_all});
            std::cout << "capture paused: storage reserve reached\n";
            log(naddle::LogLevel::warning, "Capture paused for storage pressure");
          } else {
            storage_paused_ = false;
            ++storage_event_generation_;
            if (!manual_paused_) {
              enqueue({.kind = ActionKind::privacy,
                       .privacy_mode = naddle::recording::ReplayPrivacyMode::live});
            }
            std::cout << "capture resumed: storage reserve restored\n";
            log(naddle::LogLevel::info, "Capture resumed after storage pressure");
          }
          manually_paused = manual_paused_;
          storage_paused = storage_paused_;
        }
        if (storage_paused || manually_paused) {
          continue;
        }
        if (active.has_value() && active->mode == naddle::CaptureMode::automatic_game) {
          const auto windows = naddle::capture::enumerate_windows();
          const auto selected = std::ranges::find(windows.sources, active->target_id,
                                                  &naddle::capture::WindowSource::id);
          active->focused = selected != windows.sources.end() && inspection.application.has_value() &&
                            selected->native_handle == inspection.application->native_window_handle;
        }
        const auto policy = naddle::game::decide_capture_policy(
            configuration.settings, inspection.application, active);
        switch (policy.action) {
          case naddle::game::CapturePolicyAction::mask_video:
            enqueue({.kind = ActionKind::privacy,
                     .privacy_mode = naddle::recording::ReplayPrivacyMode::black_video_microphone_only});
            break;
          case naddle::game::CapturePolicyAction::pause:
            enqueue({.kind = ActionKind::privacy,
                     .privacy_mode = naddle::recording::ReplayPrivacyMode::pause_all});
            break;
          case naddle::game::CapturePolicyAction::keep_buffering:
            enqueue({.kind = ActionKind::privacy,
                     .privacy_mode = naddle::recording::ReplayPrivacyMode::live});
            break;
          case naddle::game::CapturePolicyAction::disarm: {
            std::scoped_lock lock(state_mutex_);
            static_cast<void>(dispatcher_.dispatch(naddle::service::make_stop_buffering(next_id())));
            break;
          }
          case naddle::game::CapturePolicyAction::arm:
            break;
        }
      }
      debouncer.observe(inspection.application, now);
      const auto ready = debouncer.take_ready(now);
      if (!ready.has_value()) {
        continue;
      }

      // With no active buffer, Auto Game owns the start decision. This keeps the host idle (no
      // capture, encoder, or audio sessions) until an eligible foreground application appears.
      bool running = false;
      bool faulted = false;
      {
        std::scoped_lock lock(state_mutex_);
        const auto state = coordinator_.status().state;
        running = state == naddle::recorder::RecorderState::Buffering;
        faulted = state == naddle::recorder::RecorderState::Faulted;
      }
      // A failed start leaves the coordinator faulted, where start is rejected. Clear it, then
      // let the same window come round again. A second failure waits for a different window.
      if (faulted) {
        std::scoped_lock lock(state_mutex_);
        static_cast<void>(dispatcher_.dispatch(naddle::service::make_stop_buffering(next_id())));
        debouncer.reset();
        continue;
      }
      if (!running) {
        const auto policy = naddle::game::decide_capture_policy(
            configuration.settings, std::optional<naddle::game::ForegroundApplication>{*ready},
            std::nullopt);
        if (policy.action == naddle::game::CapturePolicyAction::arm) {
          std::scoped_lock lock(state_mutex_);
          static_cast<void>(dispatcher_.dispatch(
              naddle::service::make_start_buffering(next_id())));
        }
        continue;
      }

      naddle::game::AppliedProfileState applied;
      {
        std::scoped_lock lock(state_mutex_);
        applied = applied_profile_;
      }
      const auto decision = naddle::game::decide_profile_switch({
          .fallback_settings = configuration.settings,
          .profiles = configuration.profiles,
          .foreground_executable = ready->executable_path,
          .applied = applied,
          .now = now,
      });
      if (decision.action != naddle::game::ProfileSwitchAction::apply_profile &&
          decision.action != naddle::game::ProfileSwitchAction::apply_fallback) {
        continue;
      }

      const std::string label =
          decision.profile_index.has_value()
              ? configuration.profiles[*decision.profile_index].name
              : std::string("default settings");
      std::cout << "switching to " << label << " for "
                << ready->executable_path.filename().string() << "\n";
      log(naddle::LogLevel::info, "Switching capture profile",
          {{"profile", label}, {"executable", ready->executable_path.filename().string()}});

      {
        std::scoped_lock lock(state_mutex_);
        applied_profile_ = {.initialized = true, .profile_index = decision.profile_index};
      }
      // A restart is how capture settings change. A new revision lets the coordinator sequence it:
      // a start sent directly after a stop is rejected while the pipeline is still stopping.
      {
        std::scoped_lock lock(state_mutex_);
        static_cast<void>(dispatcher_.dispatch(
            naddle::service::make_apply_settings(next_id(), next_settings_revision_++)));
      }
    }
  }

  void hotkey_loop() {
    while (!stopping_.load()) {
      const auto event = hotkeys_->wait_pop(100ms);
      if (event.has_value()) {
        std::scoped_lock lock(state_mutex_);
        const auto result = dispatcher_.dispatch_hotkey(*event);
        std::cout << "hotkey " << naddle::input::format_hotkey(event->chord) << ": "
                  << (result.accepted ? "save requested" : "ignored") << '\n';
      }
    }
  }

  naddle::config::ConfigurationDocument configuration_;
  HostSettingsSource settings_source_;
  naddle::recorder::RecorderCoordinator coordinator_;
  naddle::runtime::RecorderRuntimeDispatcher dispatcher_;
  // Rebuilt on every pipeline start so a per-game profile can change capture settings.
  std::unique_ptr<naddle::recording::ReplayRecorder> recorder_;
  naddle::service::RecorderPipeServer server_;
  std::unique_ptr<naddle::input::HotkeyManager> hotkeys_;
  std::filesystem::path clips_directory_;

  naddle::library::ClipCatalog catalog_;
  naddle::library::CatalogStore catalog_store_;
  std::mutex catalog_mutex_;

  bool logging_enabled_{true};
  std::ofstream log_file_;
  naddle::Logger logger_;

  mutable std::mutex state_mutex_;
  std::uint64_t next_request_id_{1};
  std::uint64_t next_settings_revision_{2};
  bool manual_paused_{};
  bool storage_paused_{};
  std::uint64_t storage_event_generation_{};

  std::thread worker_;
  std::thread hotkey_thread_;
  std::thread profile_thread_;
  naddle::game::AppliedProfileState applied_profile_;
  std::optional<naddle::game::ActiveCaptureTarget> active_capture_target_;
  std::mutex worker_mutex_;
  std::condition_variable worker_signal_;
  std::deque<Action> actions_;
  std::optional<naddle::recording::ReplayPrivacyMode> last_requested_privacy_mode_;
  bool worker_done_{};
  bool hotkeys_running_{};
  std::atomic_bool stopping_{};
};

// Drives the host through the same message sequence the desktop UI uses, against the real recorder,
// so the full pipe-to-clip path can be verified without the GUI.
[[nodiscard]] int run_self_test(RecorderHost& host) {
  const naddle::service::RecorderPipeClient client;
  std::uint64_t request_id = 100;
  const auto send = [&](const naddle::service::Message& message) {
    return client.request(message, 2'000ms);
  };

  std::cout << "self-test: starting buffering\n";
  if (send(naddle::service::make_start_buffering(request_id++)).error !=
      naddle::service::IpcError::none) {
    std::cerr << "self-test: start request failed\n";
    return EXIT_FAILURE;
  }
  std::this_thread::sleep_for(5s);  // Let the rolling buffer fill.

  std::cout << "self-test: saving a 4-second clip\n";
  if (send(naddle::service::make_save_clip(request_id++, 4'000)).error !=
      naddle::service::IpcError::none) {
    std::cerr << "self-test: save request failed\n";
    return EXIT_FAILURE;
  }

  bool clip_seen = false;
  for (int attempt = 0; attempt < 40 && !clip_seen; ++attempt) {
    std::this_thread::sleep_for(250ms);
    std::error_code error;
    for (const auto& entry :
         std::filesystem::recursive_directory_iterator(host.clips_directory_path(), error)) {
      if (entry.is_regular_file(error) && entry.path().extension() == ".mkv" &&
          entry.file_size(error) > 100'000) {
        clip_seen = true;
        break;
      }
    }
  }

  const auto status = host.status();
  std::cout << "self-test: saved_clip_count=" << status.saved_clip_count
            << " failed=" << status.failed_clip_count << '\n';
  static_cast<void>(send(naddle::service::make_stop_buffering(request_id++)));

  if (!clip_seen || status.saved_clip_count == 0) {
    std::cerr << "self-test: no clip was produced\n";
    return EXIT_FAILURE;
  }
  std::cout << "self-test: a clip was saved through the full pipe pipeline. PASS\n";
  return EXIT_SUCCESS;
}

constexpr wchar_t autostart_key[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t autostart_value[] = L"Naddle Recorder";

[[nodiscard]] std::wstring host_executable_path() {
  std::wstring path(MAX_PATH, L'\0');
  const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
  path.resize(length);
  return path;
}

// Registers the host to launch hidden at user login via the per-user Run key. This never touches
// machine-wide keys and never requests elevation.
[[nodiscard]] int install_autostart() {
  const std::wstring command = L"\"" + host_executable_path() + L"\" --background";
  HKEY key = nullptr;
  if (RegCreateKeyExW(HKEY_CURRENT_USER, autostart_key, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key,
                      nullptr) != ERROR_SUCCESS) {
    std::cerr << "Could not open the per-user startup key.\n";
    return EXIT_FAILURE;
  }
  const auto bytes = static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t));
  const LSTATUS result = RegSetValueExW(key, autostart_value, 0, REG_SZ,
                                        reinterpret_cast<const BYTE*>(command.c_str()), bytes);
  RegCloseKey(key);
  if (result != ERROR_SUCCESS) {
    std::cerr << "Could not write the startup entry.\n";
    return EXIT_FAILURE;
  }
  std::cout << "Naddle will start automatically at login. Run --uninstall to remove it.\n";
  return EXIT_SUCCESS;
}

[[nodiscard]] int uninstall_autostart() {
  const LSTATUS result = RegDeleteKeyValueW(HKEY_CURRENT_USER, autostart_key, autostart_value);
  if (result != ERROR_SUCCESS && result != ERROR_FILE_NOT_FOUND) {
    std::cerr << "Could not remove the startup entry.\n";
    return EXIT_FAILURE;
  }
  std::cout << "Naddle will no longer start automatically at login.\n";
  return EXIT_SUCCESS;
}

[[nodiscard]] int autostart_status() {
  DWORD type = 0;
  DWORD size = 0;
  const LSTATUS query = RegGetValueW(HKEY_CURRENT_USER, autostart_key, autostart_value,
                                     RRF_RT_REG_SZ, &type, nullptr, &size);
  std::cout << "auto-start at login: " << (query == ERROR_SUCCESS ? "enabled" : "disabled") << '\n';
  return EXIT_SUCCESS;
}

void hide_console_window() {
  if (const HWND console = GetConsoleWindow(); console != nullptr) {
    ShowWindow(console, SW_HIDE);
  }
}

std::atomic_bool g_interrupted{false};

BOOL WINAPI console_handler(const DWORD signal) {
  if (signal == CTRL_C_EVENT || signal == CTRL_CLOSE_EVENT) {
    g_interrupted.store(true);
    return TRUE;
  }
  return FALSE;
}

[[nodiscard]] std::wstring host_executable_path();

// The host owns this deliberately small tray shell. It has no Studio view-model, media preview,
// or catalog dependency: the hidden window exists only to receive shell callbacks and dispatch
// the handful of recording controls that must remain available while Studio is unloaded.
class HostTray final {
 public:
  explicit HostTray(RecorderHost& host) : host_(host) {}

  [[nodiscard]] bool start() {
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW window_class{
        .cbSize = sizeof(window_class),
        .lpfnWndProc = window_procedure,
        .hInstance = instance,
        .lpszClassName = kWindowClass,
    };
    if (RegisterClassExW(&window_class) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
      return false;
    }
    window_ = CreateWindowExW(0, kWindowClass, L"Naddle Recorder Host", 0, 0, 0, 0, 0,
                              HWND_MESSAGE, nullptr, instance, this);
    if (window_ == nullptr) {
      return false;
    }
    add_or_update_icon(true);
    storage_event_generation_ = host_.storage_event_generation();
    SetTimer(window_, kRefreshTimer, 2'000, nullptr);
    return true;
  }

  void stop() {
    if (window_ == nullptr) {
      return;
    }
    KillTimer(window_, kRefreshTimer);
    if (icon_added_) {
      Shell_NotifyIconW(NIM_DELETE, &icon_);
      icon_added_ = false;
    }
    DestroyWindow(window_);
    window_ = nullptr;
  }

  void pump(const DWORD timeout_ms) {
    static_cast<void>(MsgWaitForMultipleObjects(0, nullptr, FALSE, timeout_ms, QS_ALLINPUT));
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE) != FALSE) {
      TranslateMessage(&message);
      DispatchMessageW(&message);
    }
  }

  [[nodiscard]] bool exit_requested() const noexcept { return exit_requested_; }

 private:
  static constexpr wchar_t kWindowClass[] = L"NaddleRecorderHostTrayWindow";
  static constexpr UINT kTrayMessage = WM_APP + 41;
  static constexpr UINT_PTR kRefreshTimer = 1;
  static constexpr UINT kTrayIconId = 1;
  static constexpr UINT kSaveClip = 1;
  static constexpr UINT kPauseResume = 2;
  static constexpr UINT kProfileLite = 3;
  static constexpr UINT kProfileFull = 4;
  static constexpr UINT kToggleMicrophone = 5;
  static constexpr UINT kCyclePrivacy = 6;
  static constexpr UINT kOpenStudio = 7;
  static constexpr UINT kExitHost = 8;

  [[nodiscard]] static const wchar_t* health_label(const naddle::runtime::RecorderHealth health) {
    switch (health) {
      case naddle::runtime::RecorderHealth::idle:
        return L"Waiting for a game";
      case naddle::runtime::RecorderHealth::buffering:
        return L"Buffering replay";
      case naddle::runtime::RecorderHealth::privacy_masking:
        return L"Privacy masking";
      case naddle::runtime::RecorderHealth::privacy_paused:
        return L"Replay paused";
      case naddle::runtime::RecorderHealth::storage_paused:
        return L"Paused for storage space";
      case naddle::runtime::RecorderHealth::cpu_encoding:
        return L"Buffering (CPU encoding)";
      case naddle::runtime::RecorderHealth::faulted:
        return L"Recorder needs attention";
    }
    return L"Recorder status unknown";
  }

  [[nodiscard]] std::wstring tooltip() const {
    const auto status = host_.status();
    return std::wstring(L"Naddle — ") + health_label(status.health);
  }

  void add_or_update_icon(const bool adding) {
    icon_ = {};
    icon_.cbSize = sizeof(icon_);
    icon_.hWnd = window_;
    icon_.uID = kTrayIconId;
    icon_.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    icon_.uCallbackMessage = kTrayMessage;
    icon_.hIcon = LoadIconW(nullptr, MAKEINTRESOURCEW(32512));  // IDI_APPLICATION
    const std::wstring text = tooltip();
    wcsncpy_s(icon_.szTip, text.c_str(), _TRUNCATE);
    if (adding) {
      icon_added_ = Shell_NotifyIconW(NIM_ADD, &icon_) != FALSE;
      if (icon_added_) {
        icon_.uVersion = NOTIFYICON_VERSION_4;
        Shell_NotifyIconW(NIM_SETVERSION, &icon_);
      }
      return;
    }
    if (icon_added_) {
      Shell_NotifyIconW(NIM_MODIFY, &icon_);
    }
  }

  void notify(const wchar_t* title, const wchar_t* text) {
    if (!icon_added_) {
      return;
    }
    icon_.uFlags = NIF_INFO;
    icon_.dwInfoFlags = NIIF_INFO;
    wcsncpy_s(icon_.szInfoTitle, title, _TRUNCATE);
    wcsncpy_s(icon_.szInfo, text, _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &icon_);
  }

  void refresh() {
    const std::uint64_t generation = host_.storage_event_generation();
    if (generation != storage_event_generation_) {
      storage_event_generation_ = generation;
      if (host_.storage_paused()) {
        notify(L"Naddle recording paused",
               L"Free space is below your reserve. No saved clips were deleted.");
      } else {
        notify(L"Naddle recording resumed",
               L"Your configured free-space reserve is available again.");
      }
    }
    add_or_update_icon(false);
  }

  void open_studio() {
    std::filesystem::path executable(host_executable_path());
    const std::filesystem::path studio = executable.parent_path() / L"naddle-desktop.exe";
    const auto result = reinterpret_cast<INT_PTR>(
        ShellExecuteW(nullptr, L"open", studio.c_str(), nullptr, studio.parent_path().c_str(),
                      SW_SHOWNORMAL));
    if (result <= 32) {
      notify(L"Naddle", L"Studio could not be opened. Reinstall or start it from the app folder.");
    }
  }

  void execute(const UINT command) {
    switch (command) {
      case kSaveClip:
        notify(L"Naddle", host_.save_default_clip() ? L"Saving the default replay."
                                                      : L"A replay could not be saved yet.");
        break;
      case kPauseResume:
        notify(L"Naddle", host_.toggle_manual_pause() ? L"Replay capture paused."
                                                        : L"Replay capture resumed.");
        break;
      case kProfileLite:
        notify(L"Naddle", host_.select_profile(naddle::ResourceProfile::lite)
                              ? L"Lite profile selected; replay buffer is restarting."
                              : L"Lite profile could not be saved.");
        break;
      case kProfileFull:
        notify(L"Naddle", host_.select_profile(naddle::ResourceProfile::full)
                              ? L"Full profile selected; replay buffer is restarting."
                              : L"Full profile could not be saved.");
        break;
      case kToggleMicrophone:
        notify(L"Naddle", host_.toggle_microphone() ? L"Microphone setting updated."
                                                      : L"Microphone setting could not be saved.");
        break;
      case kCyclePrivacy:
        notify(L"Naddle", host_.cycle_focus_privacy() ? L"Privacy behavior updated."
                                                        : L"Privacy behavior could not be saved.");
        break;
      case kOpenStudio:
        open_studio();
        break;
      case kExitHost:
        exit_requested_ = true;
        break;
      default:
        break;
    }
    add_or_update_icon(false);
  }

  void show_menu() {
    const HMENU menu = CreatePopupMenu();
    if (menu == nullptr) {
      return;
    }
    AppendMenuW(menu, MF_STRING, kSaveClip, L"Save default replay");
    AppendMenuW(menu, MF_STRING, kPauseResume, L"Pause / resume replay");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    const bool lite = host_.selected_profile() == naddle::ResourceProfile::lite;
    AppendMenuW(menu, MF_STRING | (lite ? MF_CHECKED : MF_UNCHECKED), kProfileLite, L"Lite profile");
    AppendMenuW(menu, MF_STRING | (!lite ? MF_CHECKED : MF_UNCHECKED), kProfileFull, L"Full profile");
    AppendMenuW(menu, MF_STRING | (host_.microphone_enabled() ? MF_CHECKED : MF_UNCHECKED),
                kToggleMicrophone, L"Microphone");
    const auto privacy = host_.focus_privacy_mode();
    const wchar_t* privacy_label = L"Privacy on focus loss: black video";
    if (privacy == naddle::FocusPrivacyMode::pause_capture) {
      privacy_label = L"Privacy on focus loss: pause";
    } else if (privacy == naddle::FocusPrivacyMode::continue_capture) {
      privacy_label = L"Privacy on focus loss: continue";
    }
    AppendMenuW(menu, MF_STRING, kCyclePrivacy, privacy_label);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kOpenStudio, L"Open Studio");
    AppendMenuW(menu, MF_STRING, kExitHost, L"Exit recorder");

    POINT cursor{};
    GetCursorPos(&cursor);
    SetForegroundWindow(window_);
    const UINT command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY,
                                        cursor.x, cursor.y, 0, window_, nullptr);
    DestroyMenu(menu);
    PostMessageW(window_, WM_NULL, 0, 0);
    if (command != 0) {
      execute(command);
    }
  }

  static LRESULT CALLBACK window_procedure(const HWND window, const UINT message,
                                            const WPARAM wparam, const LPARAM lparam) {
    if (message == WM_NCCREATE) {
      const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lparam);
      SetWindowLongPtrW(window, GWLP_USERDATA,
                        reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* tray = reinterpret_cast<HostTray*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (tray == nullptr) {
      return DefWindowProcW(window, message, wparam, lparam);
    }
    if (message == kTrayMessage) {
      const UINT event = LOWORD(lparam);
      if (event == WM_CONTEXTMENU || event == NIN_SELECT || event == NIN_KEYSELECT ||
          event == WM_LBUTTONUP) {
        tray->show_menu();
      }
      return 0;
    }
    if (message == WM_TIMER && wparam == kRefreshTimer) {
      tray->refresh();
      return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
  }

  RecorderHost& host_;
  HWND window_{};
  NOTIFYICONDATAW icon_{};
  bool icon_added_{};
  bool exit_requested_{};
  std::uint64_t storage_event_generation_{};
};

}  // namespace

int main(const int argument_count, const char* const* arguments) {
  bool self_test = false;
  bool background = false;
  bool logging = true;
  int run_seconds = 0;
  for (int index = 1; index < argument_count; ++index) {
    const std::string_view argument = arguments[index];
    if (argument == "--self-test") {
      self_test = true;
    } else if (argument == "--seconds" && index + 1 < argument_count) {
      run_seconds = std::atoi(arguments[++index]);
    } else if (argument == "--no-log") {
      logging = false;
    } else if (argument == "--background") {
      background = true;
    } else if (argument == "--install") {
      return install_autostart();
    } else if (argument == "--uninstall") {
      return uninstall_autostart();
    } else if (argument == "--autostart-status") {
      return autostart_status();
    }
  }
  if (background) {
    hide_console_window();
  }

  RecorderHost host;
  if (!logging) {
    host.disable_logging();
  }
  std::cout << "Naddle recorder host\nconfig: " << configuration_path().string()
            << "\nclips: " << host.clips_directory_path().string() << '\n';
  if (logging) {
    std::cout << "logs: " << logs_directory().string()
              << "\n      Diagnostics stay on this machine. Naddle links no networking libraries\n"
                 "      and has no code that can transmit anything. Use --no-log to disable.\n";
  }
  if (!host.start()) {
    return EXIT_FAILURE;
  }
  std::cout << "listening on the recorder pipe; the Naddle desktop app can now connect.\n";

  int exit_code = EXIT_SUCCESS;
  if (self_test) {
    exit_code = run_self_test(host);
  } else {
    SetConsoleCtrlHandler(console_handler, TRUE);
    HostTray tray(host);
    if (!tray.start()) {
      std::cerr << "The recorder tray icon could not be created; recording will continue.\n";
    }
    const auto deadline = run_seconds > 0
                              ? std::optional{std::chrono::steady_clock::now() +
                                              std::chrono::seconds{run_seconds}}
                              : std::nullopt;
    while (!g_interrupted.load() && !tray.exit_requested()) {
      tray.pump(200);
      if (deadline.has_value() && std::chrono::steady_clock::now() >= *deadline) {
        break;
      }
    }
    tray.stop();
  }

  std::cout << "shutting down\n";
  host.stop();
  return exit_code;
}
