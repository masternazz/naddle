#include <naddle/storage/pressure_policy.hpp>

namespace naddle::storage {

StoragePressureAction decide_storage_pressure(const StoragePressureRequest& request) noexcept {
  // An unavailable volume query is not proof of pressure. Keep the current state rather than
  // stopping recording solely because Windows could not return a transient measurement.
  if (!request.free_space_known) {
    return StoragePressureAction::no_change;
  }
  if (!request.capture_paused && request.free_bytes < request.reserve_bytes) {
    return StoragePressureAction::pause_capture;
  }
  if (request.capture_paused && request.free_bytes >= request.reserve_bytes) {
    return StoragePressureAction::resume_capture;
  }
  return StoragePressureAction::no_change;
}

}  // namespace naddle::storage
