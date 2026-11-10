#include <naddle/voice/capability.hpp>

#ifdef _WIN32
#include <Windows.h>
#include <sapi.h>
#include <wrl/client.h>

#include <iomanip>
#include <locale>
#include <memory>
#include <sstream>
#endif

namespace naddle::voice {

#ifdef _WIN32
namespace {

class ComApartment final {
 public:
  ComApartment() : result_(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
  ~ComApartment() {
    if (SUCCEEDED(result_)) {
      CoUninitialize();
    }
  }
  ComApartment(const ComApartment&) = delete;
  ComApartment& operator=(const ComApartment&) = delete;

  [[nodiscard]] HRESULT result() const { return result_; }

 private:
  HRESULT result_;
};

struct TaskMemoryDeleter {
  void operator()(wchar_t* value) const { CoTaskMemFree(value); }
};

[[nodiscard]] VoiceCapability probe_error(const char* operation, const HRESULT result) {
  std::ostringstream detail;
  detail.imbue(std::locale::classic());
  detail << operation << " (HRESULT 0x" << std::hex << std::uppercase << std::setfill('0')
         << std::setw(8) << static_cast<unsigned long>(result)
         << "). Check the local Windows desktop speech installation and retry.";
  return {.available = false, .detail = detail.str()};
}

}  // namespace
#endif

VoiceCapability probe_voice_capability() {
#ifdef _WIN32
  ComApartment apartment;
  if (FAILED(apartment.result()) && apartment.result() != RPC_E_CHANGED_MODE) {
    return probe_error("Cannot initialize Windows COM for the local speech probe", apartment.result());
  }

  // SAPI tokens describe installed resources without instantiating them. Restrict this signal to
  // Microsoft's desktop engines, not arbitrary third-party/online recognizers. SetId(FALSE) never
  // creates a missing category. No SpRecognizer, token CreateInstance, or audio object is used.
  Microsoft::WRL::ComPtr<ISpObjectTokenCategory> category;
  HRESULT result = CoCreateInstance(__uuidof(SpObjectTokenCategory), nullptr, CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(&category));
  if (FAILED(result)) {
    return probe_error("Cannot read Windows SAPI capability metadata", result);
  }
  result = category->SetId(SPCAT_RECOGNIZERS, FALSE);
  if (FAILED(result)) {
    return probe_error("Cannot open the installed desktop speech engine category", result);
  }
  Microsoft::WRL::ComPtr<IEnumSpObjectTokens> tokens;
  result = category->EnumTokens(L"Vendor=Microsoft;Desktop;Language", nullptr, &tokens);
  if (FAILED(result)) {
    return probe_error("Cannot enumerate installed desktop speech languages", result);
  }
  ULONG count = 0;
  result = tokens->GetCount(&count);
  if (FAILED(result)) {
    return probe_error("Cannot count installed desktop speech languages", result);
  }
  if (count == 0) {
    return {.available = false,
            .detail = "No installed Microsoft desktop speech engine with a language was found. "
                      "Check local Windows speech language components; nothing was installed."};
  }

  Microsoft::WRL::ComPtr<ISpObjectToken> token;
  result = tokens->Item(0, &token);
  if (FAILED(result)) {
    return probe_error("Cannot inspect the installed desktop speech engine", result);
  }
  Microsoft::WRL::ComPtr<ISpDataKey> attributes;
  result = token->OpenKey(L"Attributes", &attributes);
  if (FAILED(result)) {
    return probe_error("Cannot inspect the installed desktop speech language", result);
  }
  wchar_t* allocated_language = nullptr;
  result = attributes->GetStringValue(L"Language", &allocated_language);
  const std::unique_ptr<wchar_t, TaskMemoryDeleter> language(allocated_language);
  if (FAILED(result)) {
    return probe_error("Cannot read the installed desktop speech language", result);
  }
  if (!language || language.get()[0] == L'\0') {
    return {.available = false,
            .detail = "The installed desktop speech engine has no language metadata. "
                      "Check local Windows speech language components and retry."};
  }
  return {.available = true,
          .detail = "Installed Microsoft desktop speech engine and language metadata found (SAPI). "
                    "Recognition has not been started or validated."};
#else
  return {};
#endif
}

std::string format_voice_capability(const VoiceCapability& capability) {
  return std::string(capability.available ? "Available: " : "Unavailable: ") +
         (capability.detail.empty() ? "No local speech capability details were provided."
                                    : capability.detail);
}

}  // namespace naddle::voice
