#pragma once

#include <cstdint>

namespace naddle::storage {

enum class StoragePressureAction { no_change, pause_capture, resume_capture };

// The Host supplies the free-space observation; this policy deliberately does no I/O so the
// threshold behavior is deterministic and independently testable.
struct StoragePressureRequest {
  bool capture_paused{};
  bool free_space_known{};
  std::uint64_t free_bytes{};
  std::uint64_t reserve_bytes{};
};

[[nodiscard]] StoragePressureAction decide_storage_pressure(
    const StoragePressureRequest& request) noexcept;

}  // namespace naddle::storage
