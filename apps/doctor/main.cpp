#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <naddle/core/version.hpp>
#include <naddle/system/capabilities.hpp>

int main() {
  std::cout << "Naddle system capability report\n"
            << "Version: " << naddle::version << "\n\n";

  const naddle::SystemCapabilities capabilities = naddle::scan_system_capabilities();

  std::cout << "Graphics adapters (" << capabilities.graphics_adapters.size() << ")\n";
  for (const auto& adapter : capabilities.graphics_adapters) {
    std::cout << "  - " << adapter.name << "\n"
              << "    Vendor: " << adapter.vendor << " (0x" << std::hex << std::uppercase
              << adapter.vendor_id << std::dec << ")\n"
              << "    Dedicated memory: " << naddle::format_bytes(adapter.dedicated_video_memory)
              << "\n"
              << "    Shared memory: " << naddle::format_bytes(adapter.shared_system_memory) << "\n"
              << "    Software adapter: " << (adapter.software ? "yes" : "no") << "\n";
  }

  std::cout << "\nHardware video encoders (" << capabilities.video_encoders.size() << ")\n";
  for (const auto& encoder : capabilities.video_encoders) {
    std::cout << "  - " << encoder.codec << ": " << encoder.name << "\n";
  }

  std::cout << "\nActive audio endpoints\n"
            << "  Outputs: " << capabilities.audio.active_outputs << "\n"
            << "  Inputs:  " << capabilities.audio.active_inputs << "\n";

  if (!capabilities.warnings.empty()) {
    std::cout << "\nWarnings\n";
    for (const auto& warning : capabilities.warnings) {
      std::cout << "  - " << warning << "\n";
    }
  }

  const bool usable = !capabilities.graphics_adapters.empty();
  std::cout << "\nCapture foundation: " << (usable ? "available" : "unavailable") << "\n";
  return usable ? EXIT_SUCCESS : EXIT_FAILURE;
}
