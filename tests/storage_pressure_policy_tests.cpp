#include <naddle/storage/pressure_policy.hpp>

#include <iostream>

namespace {

int failures = 0;

void expect(const bool condition, const char* const message) {
  if (!condition) {
    ++failures;
    std::cerr << "FAIL: " << message << '\n';
  }
}

}  // namespace

int main() {
  using naddle::storage::StoragePressureAction;
  using naddle::storage::StoragePressureRequest;
  using naddle::storage::decide_storage_pressure;

  expect(decide_storage_pressure({.free_space_known = true, .free_bytes = 99, .reserve_bytes = 100}) ==
             StoragePressureAction::pause_capture,
         "space below the reserve pauses capture");
  expect(decide_storage_pressure({.capture_paused = true,
                                  .free_space_known = true,
                                  .free_bytes = 100,
                                  .reserve_bytes = 100}) == StoragePressureAction::resume_capture,
         "meeting the reserve resumes capture");
  expect(decide_storage_pressure({.free_space_known = false, .free_bytes = 0, .reserve_bytes = 100}) ==
             StoragePressureAction::no_change,
         "an unknown measurement does not stop capture");
  expect(decide_storage_pressure({.capture_paused = true,
                                  .free_space_known = true,
                                  .free_bytes = 99,
                                  .reserve_bytes = 100}) == StoragePressureAction::no_change,
         "an already-paused recorder stays paused below the reserve");

  if (failures != 0) {
    std::cerr << failures << " storage-pressure test(s) failed.\n";
    return 1;
  }
  std::cout << "All storage-pressure tests passed.\n";
  return 0;
}
