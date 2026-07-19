#pragma once

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <naddle/config/profiles.hpp>
#include <naddle/game/foreground.hpp>
#include <optional>
#include <vector>

namespace naddle::game {

class ForegroundDebouncer final {
 public:
  explicit ForegroundDebouncer(std::chrono::milliseconds delay);

  // A null observation represents an ignored/non-app foreground surface and cancels a pending
  // candidate without changing the last stable application.
  void observe(std::optional<ForegroundApplication> application,
               std::chrono::steady_clock::time_point now);
  [[nodiscard]] std::optional<ForegroundApplication> take_ready(
      std::chrono::steady_clock::time_point now);
  [[nodiscard]] std::optional<std::chrono::steady_clock::time_point> ready_at() const noexcept;
  void reset() noexcept;

 private:
  struct Identity {
    std::uint64_t window_handle{};
    std::uint32_t process_id{};

    [[nodiscard]] bool operator==(const Identity&) const noexcept = default;
  };

  [[nodiscard]] static Identity identity(const ForegroundApplication& application) noexcept;

  std::chrono::milliseconds delay_{};
  std::optional<ForegroundApplication> candidate_;
  std::optional<Identity> candidate_identity_;
  std::optional<std::chrono::steady_clock::time_point> candidate_since_;
  std::optional<Identity> emitted_identity_;
};

struct AppliedProfileState {
  bool initialized{};
  // No index means the explicit fallback/default settings are active.
  std::optional<std::size_t> profile_index;
};

enum class ProfileSwitchAction : std::uint8_t {
  no_change,
  apply_profile,
  apply_fallback,
  deferred_finalization,
};

struct ProfileSwitchRequest {
  const AppSettings& fallback_settings;
  const std::vector<config::GameProfile>& profiles;
  std::filesystem::path foreground_executable;
  AppliedProfileState applied;
  std::chrono::steady_clock::time_point now;
  std::optional<std::chrono::steady_clock::time_point> finalization_protected_until;
};

struct ProfileSwitchDecision {
  ProfileSwitchAction action{ProfileSwitchAction::no_change};
  AppSettings effective_settings;
  std::optional<std::size_t> profile_index;
  std::chrono::milliseconds retry_after{};
};

// Pure decision function. A changed selection is deferred while clip finalization is protected;
// the desired settings and retry delay remain explicit in the result.
[[nodiscard]] ProfileSwitchDecision decide_profile_switch(const ProfileSwitchRequest& request);

}  // namespace naddle::game
