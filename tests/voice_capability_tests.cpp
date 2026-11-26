#include <cstdlib>
#include <iostream>
#include <naddle/voice/capability.hpp>

#ifdef _WIN32
#include <objbase.h>
#endif

namespace {

void require(const bool condition, const char* message) {
  if (!condition) {
    std::cerr << "FAILED: " << message << '\n';
    std::exit(EXIT_FAILURE);
  }
}

}  // namespace

int main() {
  using naddle::voice::VoiceCapability;
  using naddle::voice::format_voice_capability;
  using naddle::voice::probe_voice_capability;

  require(format_voice_capability({.available = true, .detail = "Installed local engine."}) ==
              "Available: Installed local engine.",
          "available results must retain the local capability explanation");
  require(format_voice_capability({.available = false, .detail = "Check local speech languages."}) ==
              "Unavailable: Check local speech languages.",
          "unavailable results must retain actionable details");
  require(format_voice_capability({.available = false, .detail = ""}) ==
              "Unavailable: No local speech capability details were provided.",
          "empty details must still explain an unavailable result");
  const VoiceCapability fallback;
  require(!fallback.available &&
              format_voice_capability(fallback) ==
                  "Unavailable: Local Voice Clip capability probing requires Windows.",
          "the platform-independent default must fail closed with an explanation");

#ifdef _WIN32
  // A cold call must balance its COM initialization. An existing apartment must be preserved.
  APTTYPE before_type{};
  APTTYPEQUALIFIER before_qualifier{};
  const HRESULT before = CoGetApartmentType(&before_type, &before_qualifier);
  const auto capability = probe_voice_capability();
  require(!capability.detail.empty(), "the installed-machine probe must always explain its result");
  APTTYPE after_type{};
  APTTYPEQUALIFIER after_qualifier{};
  const HRESULT after = CoGetApartmentType(&after_type, &after_qualifier);
  require(before == after &&
              (FAILED(before) ||
               (before_type == after_type && before_qualifier == after_qualifier)),
          "the probe must not leave a COM apartment behind");

  const HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  require(SUCCEEDED(initialized), "the test must initialize an existing STA apartment");
  const auto sta_capability = probe_voice_capability();
  require(!sta_capability.detail.empty(), "an existing STA must also receive an explanation");
  require(SUCCEEDED(CoGetApartmentType(&after_type, &after_qualifier)) &&
              (after_type == APTTYPE_STA || after_type == APTTYPE_MAINSTA),
          "the probe must preserve the caller's STA apartment");
  CoUninitialize();
  require(CoGetApartmentType(&after_type, &after_qualifier) == before,
          "the probe must not add a COM initialization reference to the caller's STA");

  require(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)),
          "the test must initialize an existing MTA apartment");
  const auto mta_capability = probe_voice_capability();
  require(!mta_capability.detail.empty(), "an existing MTA must also receive an explanation");
  require(SUCCEEDED(CoGetApartmentType(&after_type, &after_qualifier)) && after_type == APTTYPE_MTA,
          "the probe must preserve the caller's MTA apartment");
  CoUninitialize();
  require(CoGetApartmentType(&after_type, &after_qualifier) == before,
          "the probe must not add a COM initialization reference to the caller's MTA");
  std::cout << format_voice_capability(capability) << '\n';
#else
  require(format_voice_capability(probe_voice_capability()) ==
              "Unavailable: Local Voice Clip capability probing requires Windows.",
          "non-Windows probes must return the deterministic unavailable fallback");
#endif

  std::cout << "voice capability tests passed\n";
  return EXIT_SUCCESS;
}
