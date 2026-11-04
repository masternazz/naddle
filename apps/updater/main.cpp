#include <Windows.h>
#include <winhttp.h>

#include <cstdlib>
#include <iostream>
#include <naddle/update/release.hpp>
#include <string>
#include <string_view>
#include <vector>

namespace {

[[nodiscard]] std::string latest_release() {
  HINTERNET session = WinHttpOpen(L"Naddle-Updater/0.1", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                  WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
  if (!session) return {};
  HINTERNET connection = WinHttpConnect(session, L"api.github.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
  if (!connection) { WinHttpCloseHandle(session); return {}; }
  HINTERNET request = WinHttpOpenRequest(connection, L"GET", L"/repos/masternazz/naddle/releases/latest",
                                         nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                         WINHTTP_FLAG_SECURE);
  if (!request || !WinHttpSendRequest(request, nullptr, 0, nullptr, 0, 0, 0) ||
      !WinHttpReceiveResponse(request, nullptr)) {
    if (request) WinHttpCloseHandle(request); WinHttpCloseHandle(connection); WinHttpCloseHandle(session); return {};
  }
  std::string body;
  DWORD available = 0;
  while (WinHttpQueryDataAvailable(request, &available) && available != 0) {
    std::vector<char> chunk(available);
    DWORD read = 0;
    if (!WinHttpReadData(request, chunk.data(), available, &read)) break;
    body.append(chunk.data(), read);
  }
  WinHttpCloseHandle(request); WinHttpCloseHandle(connection); WinHttpCloseHandle(session);
  return body;
}

}  // namespace

int main(const int argc, char** argv) {
  if (argc != 2 || std::string_view(argv[1]) != "--check") {
    std::cerr << "Usage: naddle-updater --check\n";
    return EXIT_FAILURE;
  }
  const std::string body = latest_release();
  if (body.empty()) { std::cerr << "Could not query GitHub Releases.\n"; return EXIT_FAILURE; }
  const auto release = naddle::update::parse_github_release(body);
  if (!release.has_value()) {
    std::cout << "{\"available\":false,\"warning\":\"No usable GitHub release package is published yet.\"}\n";
    return EXIT_SUCCESS;
  }
  std::cout << "{\"available\":true,\"version\":\"" << release->version << "\",\"notes_url\":\"" << release->notes_url
            << "\",\"asset_url\":\"" << release->package_url
            << "\",\"signed\":false,\"warning\":\"This package is unsigned; Windows may show a warning.\"}\n";
  return EXIT_SUCCESS;
}
