#include <Windows.h>
#include <TlHelp32.h>
#include <winhttp.h>

#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <naddle/update/release.hpp>
#include <naddle/update/rollback.hpp>
#include <string>
#include <string_view>
#include <vector>

namespace {

const std::array<std::filesystem::path, 5> application_files = {
    L"naddle-recorder-host.exe", L"naddle-desktop.exe", L"naddle-library.exe",
    L"naddle-settings.exe", L"naddle-report.exe"};

[[nodiscard]] std::filesystem::path executable_directory() {
  std::wstring buffer(32768, L'\0');
  const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
  if (length == 0 || length == buffer.size()) return {};
  buffer.resize(length);
  return std::filesystem::path(buffer).parent_path();
}

void stop_recorder_host() {
#ifndef NADDLE_UPDATER_TEST_FIXTURE
  const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snapshot == INVALID_HANDLE_VALUE) return;
  PROCESSENTRY32W process{.dwSize = sizeof(PROCESSENTRY32W)};
  if (Process32FirstW(snapshot, &process) != FALSE) {
    do {
      if (_wcsicmp(process.szExeFile, L"naddle-recorder-host.exe") == 0) {
        const HANDLE handle = OpenProcess(PROCESS_TERMINATE, FALSE, process.th32ProcessID);
        if (handle != nullptr) { TerminateProcess(handle, 0); CloseHandle(handle); }
      }
    } while (Process32NextW(snapshot, &process) != FALSE);
  }
  CloseHandle(snapshot);
#endif
}

void start_recorder_host(const std::filesystem::path& directory) {
#ifdef NADDLE_UPDATER_TEST_FIXTURE
  static_cast<void>(directory);
#else
  std::wstring command = L"\"" + (directory / L"naddle-recorder-host.exe").wstring() + L"\" --background";
  STARTUPINFOW startup{.cb = sizeof(STARTUPINFOW), .dwFlags = STARTF_USESHOWWINDOW, .wShowWindow = SW_HIDE};
  PROCESS_INFORMATION process{};
  if (CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                     directory.c_str(), &startup, &process) != FALSE) {
    CloseHandle(process.hThread); CloseHandle(process.hProcess);
  }
#endif
}

[[nodiscard]] bool install_confirmed(const std::filesystem::path& staged,
                                     const std::filesystem::path& installed) {
  if (installed.empty() || !std::filesystem::is_directory(staged)) return false;
  std::error_code error;
  for (const auto& file : application_files) {
    if (!std::filesystem::is_regular_file(staged / file, error)) return false;
    error.clear();
  }
  const auto rollback = installed / L".naddle-rollback";
  if (!naddle::update::create_rollback_snapshot(installed, rollback, application_files)) return false;
  stop_recorder_host();
  for (const auto& file : application_files) {
    std::filesystem::copy_file(staged / file, installed / file,
                               std::filesystem::copy_options::overwrite_existing, error);
    if (error) {
      const bool restored = naddle::update::restore_rollback_snapshot(installed, rollback);
      static_cast<void>(restored);
      start_recorder_host(installed);
      return false;
    }
  }
  start_recorder_host(installed);
  return true;
}

[[nodiscard]] bool rollback_confirmed(const std::filesystem::path& installed) {
  if (installed.empty()) return false;
  stop_recorder_host();
  const bool restored = naddle::update::restore_rollback_snapshot(installed, installed / L".naddle-rollback");
  start_recorder_host(installed);
  return restored;
}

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
  const auto staged = folder / L"staged";
  std::wstring escaped_archive = archive.wstring();
  std::wstring escaped_staged = staged.wstring();
  const auto escape_single_quotes = [](std::wstring& value) {
    std::size_t index = 0;
    while ((index = value.find(L'\'', index)) != std::wstring::npos) {
      value.insert(index, 1, L'\'');
      index += 2;
    }
  };
  escape_single_quotes(escaped_archive);
  escape_single_quotes(escaped_staged);
  std::wstring command = L"powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -Command \"Expand-Archive -LiteralPath '" +
                         escaped_archive + L"' -DestinationPath '" + escaped_staged + L"' -Force\"";
  STARTUPINFOW startup{.cb = sizeof(STARTUPINFOW), .dwFlags = STARTF_USESHOWWINDOW, .wShowWindow = SW_HIDE};
  PROCESS_INFORMATION process{};
  if (CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                     folder.c_str(), &startup, &process) == FALSE) {
    std::filesystem::remove_all(folder, error);
    return std::nullopt;
  }
  WaitForSingleObject(process.hProcess, 30000);
  DWORD exit_code = EXIT_FAILURE;
  GetExitCodeProcess(process.hProcess, &exit_code);
  CloseHandle(process.hThread);
  CloseHandle(process.hProcess);
  if (exit_code != EXIT_SUCCESS) { std::filesystem::remove_all(folder, error); return std::nullopt; }
  for (const auto& entry : std::filesystem::directory_iterator(staged, error)) {
    if (entry.is_directory(error)) return entry.path();
  }
  std::filesystem::remove_all(folder, error);
  return std::nullopt;
}

}  // namespace

int main(int argc, char** argv) {
  auto installed = executable_directory();
#ifdef NADDLE_UPDATER_TEST_FIXTURE
  // This switch exists only in the test target. Refuse to operate without a
  // canonical fixture below TEMP, and never stop or launch real recorder hosts.
  if (argc < 5 || std::string_view(argv[argc - 2]) != "--test-application-root") return EXIT_FAILURE;
  try {
    installed = std::filesystem::canonical(std::filesystem::path(widen(argv[argc - 1])));
    const auto fixture = installed.parent_path();
    const auto temporary = std::filesystem::canonical(std::filesystem::temp_directory_path());
    if (installed.filename() != L"installed" || fixture.parent_path() != temporary ||
        !fixture.filename().wstring().starts_with(L"naddle-update-tests-") ||
        fixture.filename() == L"naddle-update-tests-") return EXIT_FAILURE;
    // Reject junctions as well as symbolic links anywhere in the fixture.
    const auto reparse = [](const std::filesystem::path& path) {
      const DWORD attributes = GetFileAttributesW(path.c_str());
      return attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
    };
    if (reparse(fixture)) return EXIT_FAILURE;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(fixture)) {
      if (reparse(entry.path())) return EXIT_FAILURE;
    }
    argc -= 2;
    if (std::string_view(argv[1]) == "--install") {
      if (argc < 3 || std::filesystem::canonical(std::filesystem::path(widen(argv[2]))) != fixture / L"staged")
        return EXIT_FAILURE;
    } else if (std::string_view(argv[1]) != "--rollback") {
      return EXIT_FAILURE;
    }
  } catch (const std::filesystem::filesystem_error&) {
    return EXIT_FAILURE;
  }
#endif
  if (argc == 4 && std::string_view(argv[1]) == "--install" && std::string_view(argv[3]) == "--confirm") {
    if (!install_confirmed(std::filesystem::path(widen(argv[2])), installed)) { std::cerr << "Could not install the confirmed staged update.\n"; return EXIT_FAILURE; }
    std::cout << "{\"installed\":true}\n";
    return EXIT_SUCCESS;
  }
  if (argc == 3 && std::string_view(argv[1]) == "--rollback" && std::string_view(argv[2]) == "--confirm") {
    if (!rollback_confirmed(installed)) { std::cerr << "Could not apply the confirmed rollback.\n"; return EXIT_FAILURE; }
    std::cout << "{\"rolled_back\":true}\n";
    return EXIT_SUCCESS;
  }
  if (argc == 4 && std::string_view(argv[1]) == "--download" && std::string_view(argv[3]) == "--confirm") {
    const auto archive = download_confirmed(argv[2]);
    if (!archive) { std::cerr << "Could not download the confirmed HTTPS package.\n"; return EXIT_FAILURE; }
    std::cout << "{\"downloaded\":true,\"staged\":\"" << archive->string() << "\"}\n";
    return EXIT_SUCCESS;
  }
  if (argc != 2 || std::string_view(argv[1]) != "--check") {
    std::cerr << "Usage: naddle-updater --check | --download <https-url> --confirm | --install <staged-dir> --confirm | --rollback --confirm\n";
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
#include <array>
