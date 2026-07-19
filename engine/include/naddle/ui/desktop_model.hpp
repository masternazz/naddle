#pragma once

#include <cstdint>
#include <naddle/service/protocol.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace naddle::ui {

enum class DesktopCommand : std::uint16_t {
  open_status = 100,
  start_buffering = 101,
  stop_buffering = 102,
  save_30_seconds = 103,
  save_60_seconds = 104,
  save_120_seconds = 105,
  exit_application = 106,
};

enum class RecorderConnection : std::uint8_t {
  connecting,
  connected,
  unavailable,
  error,
};

enum class TrayIconKind : std::uint8_t {
  inactive,
  active,
  busy,
  error,
};

struct DesktopControllerSnapshot {
  RecorderConnection connection{RecorderConnection::connecting};
  std::optional<service::RecorderStatus> recorder_status;
  std::string connection_detail;
  std::string last_action_error;
};

struct DesktopMenuItem {
  DesktopCommand command{DesktopCommand::open_status};
  std::string label;
  bool enabled{true};
  bool separator_before{};
};

struct DesktopViewModel {
  std::string window_title;
  std::string status_text;
  std::string detail_text;
  std::string tray_tooltip;
  TrayIconKind tray_icon{TrayIconKind::inactive};
  std::vector<DesktopMenuItem> menu_items;
};

[[nodiscard]] DesktopViewModel build_desktop_view_model(const DesktopControllerSnapshot& snapshot);
[[nodiscard]] bool is_recorder_command(DesktopCommand command) noexcept;
[[nodiscard]] std::optional<std::uint32_t> clip_duration_milliseconds(
    DesktopCommand command) noexcept;
[[nodiscard]] std::string_view to_string(RecorderConnection connection) noexcept;

}  // namespace naddle::ui
