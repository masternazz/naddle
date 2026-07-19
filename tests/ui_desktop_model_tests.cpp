#include <cstdlib>
#include <iostream>
#include <naddle/ui/desktop_model.hpp>
#include <string_view>

namespace {

int failures = 0;

void expect(const bool condition, const std::string_view name) {
  if (!condition) {
    std::cerr << "FAILED: " << name << '\n';
    ++failures;
  }
}

[[nodiscard]] const naddle::ui::DesktopMenuItem* find_item(
    const naddle::ui::DesktopViewModel& model, const naddle::ui::DesktopCommand command) {
  for (const naddle::ui::DesktopMenuItem& item : model.menu_items) {
    if (item.command == command) {
      return &item;
    }
  }
  return nullptr;
}

[[nodiscard]] bool enabled(const naddle::ui::DesktopViewModel& model,
                           const naddle::ui::DesktopCommand command) {
  const auto* item = find_item(model, command);
  return item != nullptr && item->enabled;
}

[[nodiscard]] naddle::ui::DesktopControllerSnapshot connected(
    const naddle::service::RecorderState state) {
  return {
      .connection = naddle::ui::RecorderConnection::connected,
      .recorder_status =
          naddle::service::RecorderStatus{
              .state = state,
              .settings_revision = 7,
              .saved_clip_count = 4,
          },
  };
}

}  // namespace

int main() {
  using naddle::service::RecorderState;
  using naddle::ui::DesktopCommand;
  using naddle::ui::TrayIconKind;

  auto model = naddle::ui::build_desktop_view_model(connected(RecorderState::stopped));
  expect(model.status_text == "Recorder stopped", "stopped status label");
  expect(model.tray_icon == TrayIconKind::inactive, "stopped tray icon");
  expect(enabled(model, DesktopCommand::start_buffering), "start enabled while stopped");
  expect(!enabled(model, DesktopCommand::stop_buffering), "stop disabled while stopped");
  expect(!enabled(model, DesktopCommand::save_30_seconds), "save disabled while stopped");

  model = naddle::ui::build_desktop_view_model(connected(RecorderState::buffering));
  expect(model.status_text == "Replay buffering", "buffering status visible");
  expect(model.tray_icon == TrayIconKind::active, "buffering tray icon");
  expect(!enabled(model, DesktopCommand::start_buffering), "start disabled while buffering");
  expect(enabled(model, DesktopCommand::stop_buffering), "stop enabled while buffering");
  expect(enabled(model, DesktopCommand::save_30_seconds) &&
             enabled(model, DesktopCommand::save_60_seconds) &&
             enabled(model, DesktopCommand::save_120_seconds),
         "all clip durations enabled while buffering");

  model = naddle::ui::build_desktop_view_model(connected(RecorderState::saving));
  expect(model.tray_icon == TrayIconKind::busy, "saving state shown as busy");
  expect(enabled(model, DesktopCommand::save_60_seconds), "save remains available while saving");

  model = naddle::ui::build_desktop_view_model(connected(RecorderState::faulted));
  expect(model.tray_icon == TrayIconKind::error, "fault shown as error");
  expect(enabled(model, DesktopCommand::stop_buffering), "stop can reset faulted recorder");
  expect(!enabled(model, DesktopCommand::start_buffering), "start disabled while faulted");

  naddle::ui::DesktopControllerSnapshot unavailable{
      .connection = naddle::ui::RecorderConnection::unavailable,
      .connection_detail = "Recorder service is not running.",
  };
  model = naddle::ui::build_desktop_view_model(unavailable);
  expect(model.status_text == "Recorder unavailable", "unavailable state actionable");
  expect(model.detail_text == "Recorder service is not running.", "connection detail displayed");
  expect(!enabled(model, DesktopCommand::start_buffering) &&
             !enabled(model, DesktopCommand::save_30_seconds),
         "recorder actions disabled while unavailable");
  expect(enabled(model, DesktopCommand::open_status) &&
             enabled(model, DesktopCommand::exit_application),
         "local actions remain available while unavailable");

  unavailable.last_action_error = "Buffer is not running.";
  model = naddle::ui::build_desktop_view_model(unavailable);
  expect(model.detail_text == "Action failed: Buffer is not running.",
         "actionable command error takes precedence");

  expect(naddle::ui::clip_duration_milliseconds(DesktopCommand::save_30_seconds) ==
             std::uint32_t{30'000},
         "30-second command duration");
  expect(naddle::ui::clip_duration_milliseconds(DesktopCommand::save_60_seconds) ==
             std::uint32_t{60'000},
         "60-second command duration");
  expect(naddle::ui::clip_duration_milliseconds(DesktopCommand::save_120_seconds) ==
             std::uint32_t{120'000},
         "120-second command duration");
  expect(!naddle::ui::clip_duration_milliseconds(DesktopCommand::stop_buffering).has_value(),
         "non-save command has no duration");

  if (failures == 0) {
    std::cout << "All Naddle desktop UI model tests passed.\n";
    return EXIT_SUCCESS;
  }
  std::cerr << failures << " desktop UI model test(s) failed.\n";
  return EXIT_FAILURE;
}
