#include <naddle/ui/desktop_model.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace naddle::ui {
namespace {

[[nodiscard]] std::string state_label(const service::RecorderState state) {
  switch (state) {
    case service::RecorderState::stopped:
      return "Recorder stopped";
    case service::RecorderState::starting:
      return "Recorder starting…";
    case service::RecorderState::buffering:
      return "Replay buffering";
    case service::RecorderState::saving:
      return "Saving clip…";
    case service::RecorderState::faulted:
      return "Recorder faulted";
  }
  return "Recorder state unknown";
}

[[nodiscard]] std::string tooltip_label(const service::RecorderState state) {
  switch (state) {
    case service::RecorderState::stopped:
      return "Naddle — Stopped";
    case service::RecorderState::starting:
      return "Naddle — Starting";
    case service::RecorderState::buffering:
      return "Naddle — Buffering";
    case service::RecorderState::saving:
      return "Naddle — Saving clip";
    case service::RecorderState::faulted:
      return "Naddle — Faulted";
  }
  return "Naddle";
}

[[nodiscard]] TrayIconKind icon_kind(const service::RecorderState state) noexcept {
  switch (state) {
    case service::RecorderState::stopped:
      return TrayIconKind::inactive;
    case service::RecorderState::buffering:
      return TrayIconKind::active;
    case service::RecorderState::starting:
    case service::RecorderState::saving:
      return TrayIconKind::busy;
    case service::RecorderState::faulted:
      return TrayIconKind::error;
  }
  return TrayIconKind::error;
}

}  // namespace

DesktopViewModel build_desktop_view_model(const DesktopControllerSnapshot& snapshot) {
  DesktopViewModel model{.window_title = "Naddle Status"};
  bool can_start = false;
  bool can_stop = false;
  bool can_save = false;

  if (snapshot.connection == RecorderConnection::connected &&
      snapshot.recorder_status.has_value()) {
    const service::RecorderState state = snapshot.recorder_status->state;
    model.status_text = state_label(state);
    model.tray_tooltip = tooltip_label(state);
    model.tray_icon = icon_kind(state);
    can_start = state == service::RecorderState::stopped;
    can_stop = state != service::RecorderState::stopped;
    can_save =
        state == service::RecorderState::buffering || state == service::RecorderState::saving;

    model.detail_text =
        "Saved clips this session: " + std::to_string(snapshot.recorder_status->saved_clip_count);
  } else {
    switch (snapshot.connection) {
      case RecorderConnection::connecting:
        model.status_text = "Connecting to recorder…";
        model.tray_tooltip = "Naddle — Connecting";
        model.tray_icon = TrayIconKind::busy;
        break;
      case RecorderConnection::unavailable:
        model.status_text = "Recorder unavailable";
        model.tray_tooltip = "Naddle — Recorder unavailable";
        model.tray_icon = TrayIconKind::error;
        model.detail_text =
            "Start the Naddle recorder. This controller will reconnect automatically.";
        break;
      case RecorderConnection::error:
        model.status_text = "Recorder connection error";
        model.tray_tooltip = "Naddle — Connection error";
        model.tray_icon = TrayIconKind::error;
        break;
      case RecorderConnection::connected:
        model.status_text = "Recorder status unavailable";
        model.tray_tooltip = "Naddle — Status unavailable";
        model.tray_icon = TrayIconKind::error;
        break;
    }
    if (!snapshot.connection_detail.empty()) {
      model.detail_text = snapshot.connection_detail;
    }
  }

  if (!snapshot.last_action_error.empty()) {
    model.detail_text = "Action failed: " + snapshot.last_action_error;
  }

  model.menu_items = {
      {.command = DesktopCommand::open_status, .label = "&Open Naddle Status", .enabled = true},
      {.command = DesktopCommand::start_buffering,
       .label = "&Start Buffering",
       .enabled = can_start,
       .separator_before = true},
      {.command = DesktopCommand::stop_buffering, .label = "S&top", .enabled = can_stop},
      {.command = DesktopCommand::save_30_seconds,
       .label = "Save &30 seconds",
       .enabled = can_save,
       .separator_before = true},
      {.command = DesktopCommand::save_60_seconds,
       .label = "Save &60 seconds",
       .enabled = can_save},
      {.command = DesktopCommand::save_120_seconds,
       .label = "Save 1&20 seconds",
       .enabled = can_save},
      {.command = DesktopCommand::exit_application,
       .label = "E&xit",
       .enabled = true,
       .separator_before = true},
  };
  return model;
}

bool is_recorder_command(const DesktopCommand command) noexcept {
  switch (command) {
    case DesktopCommand::start_buffering:
    case DesktopCommand::stop_buffering:
    case DesktopCommand::save_30_seconds:
    case DesktopCommand::save_60_seconds:
    case DesktopCommand::save_120_seconds:
      return true;
    case DesktopCommand::open_status:
    case DesktopCommand::exit_application:
      return false;
  }
  return false;
}

std::optional<std::uint32_t> clip_duration_milliseconds(const DesktopCommand command) noexcept {
  switch (command) {
    case DesktopCommand::save_30_seconds:
      return 30'000;
    case DesktopCommand::save_60_seconds:
      return 60'000;
    case DesktopCommand::save_120_seconds:
      return 120'000;
    default:
      return std::nullopt;
  }
}

std::string_view to_string(const RecorderConnection connection) noexcept {
  switch (connection) {
    case RecorderConnection::connecting:
      return "connecting";
    case RecorderConnection::connected:
      return "connected";
    case RecorderConnection::unavailable:
      return "unavailable";
    case RecorderConnection::error:
      return "error";
  }
  return "unknown";
}

}  // namespace naddle::ui
