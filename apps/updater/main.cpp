#include <Windows.h>
#include <winhttp.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <naddle/update/release.hpp>
#include <string>
#include <string_view>
#include <vector>

namespace {

[[nodiscard]] std::wstring widen(const std::string_view text) {
  if (text.empty()) return {};
  const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                                        static_cast<int>(text.size()), nullptr, 0);
  if (count <= 0) return {};
  std::wstring result(static_cast<std::size_t>(count), L'\0');
  return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                             static_cast<int>(text.size()), result.data(), count) == count
             ? result
             : std::wstring{};
}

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

[[nodiscard]] std::optional<std::filesystem::path> download_confirmed(const std::string_view address) {
  const std::wstring url = widen(address);
  if (url.empty()) return std::nullopt;
  wchar_t host[256]{};
  wchar_t path[4096]{};
  wchar_t extra[4096]{};
  URL_COMPONENTS components{.dwStructSize = sizeof(URL_COMPONENTS), .lpszHostName = host,
                            .dwHostNameLength = static_cast<DWORD>(std::size(host)), .lpszUrlPath = path,
                            .dwUrlPathLength = static_cast<DWORD>(std::size(path)), .lpszExtraInfo = extra,
                            .dwExtraInfoLength = static_cast<DWORD>(std::size(extra))};
  if (WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), ICU_REJECT_USERPWD, &components) == FALSE ||
      components.nScheme != INTERNET_SCHEME_HTTPS || components.dwHostNameLength == 0) return std::nullopt;
  const std::wstring object = std::wstring(path, components.dwUrlPathLength) +
                              std::wstring(extra, components.dwExtraInfoLength);
  HINTERNET session = WinHttpOpen(L"Naddle-Updater/0.1", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                  WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
  if (!session) return std::nullopt;
  WinHttpSetTimeouts(session, 10000, 10000, 10000, 30000);
  HINTERNET connection = WinHttpConnect(session, host, components.nPort, 0);
  HINTERNET request = connection ? WinHttpOpenRequest(connection, L"GET", object.c_str(), nullptr,
                                                       WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                       WINHTTP_FLAG_SECURE) : nullptr;
  DWORD redirect_policy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
  const BOOL received = request &&
                        WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &redirect_policy,
                                         sizeof(redirect_policy)) &&
                        WinHttpSendRequest(request, nullptr, 0, nullptr, 0, 0, 0) &&
                        WinHttpReceiveResponse(request, nullptr);
  DWORD status = 0, status_size = sizeof(status);
  if (!received || WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                       WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size,
                                       WINHTTP_NO_HEADER_INDEX) == FALSE || status != 200) {
    if (request) WinHttpCloseHandle(request); if (connection) WinHttpCloseHandle(connection); WinHttpCloseHandle(session); return std::nullopt;
  }
  const auto folder = std::filesystem::temp_directory_path() /
                      (L"NaddleUpdate-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
  std::error_code error;
  std::filesystem::create_directory(folder, error);
  if (error) { WinHttpCloseHandle(request); WinHttpCloseHandle(connection); WinHttpCloseHandle(session); return std::nullopt; }
  const auto archive = folder / L"Naddle-update.zip";
  std::ofstream output(archive, std::ios::binary);
  DWORD available = 0;
  while (output && WinHttpQueryDataAvailable(request, &available) && available != 0) {
    std::vector<char> bytes(available); DWORD read = 0;
    if (!WinHttpReadData(request, bytes.data(), available, &read)) break;
    output.write(bytes.data(), read);
  }
  WinHttpCloseHandle(request); WinHttpCloseHandle(connection); WinHttpCloseHandle(session);
  output.close();
  if (!output || !std::filesystem::is_regular_file(archive)) { std::filesystem::remove_all(folder, error); return std::nullopt; }
  return archive;
}

}  // namespace

int main(const int argc, char** argv) {
  if (argc == 4 && std::string_view(argv[1]) == "--download" && std::string_view(argv[3]) == "--confirm") {
    const auto archive = download_confirmed(argv[2]);
    if (!archive) { std::cerr << "Could not download the confirmed HTTPS package.\n"; return EXIT_FAILURE; }
    std::cout << "{\"downloaded\":true,\"archive\":\"" << archive->string() << "\"}\n";
    return EXIT_SUCCESS;
  }
  if (argc != 2 || std::string_view(argv[1]) != "--check") {
    std::cerr << "Usage: naddle-updater --check | --download <https-url> --confirm\n";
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
