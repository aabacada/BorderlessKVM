#pragma once

#include <string>

namespace bkvm {
namespace win {

constexpr const wchar_t* kServiceName = L"BorderlessKVMService";
constexpr const wchar_t* kServiceDisplayName = L"\u65E0\u754C\u952E\u9F20\u540E\u53F0\u670D\u52A1 (BorderlessKVM)";

struct ServiceStatusInfo {
    bool installed = false;
    bool running = false;
};

ServiceStatusInfo QueryServiceStatusInfo();
bool InstallWindowsService();
bool UninstallWindowsService();
bool StartWindowsService();
bool StopWindowsService();
bool RunServiceControlElevated(const std::wstring& flag_arg);

// Entry point when invoked with --service
int RunServiceMain();

} // namespace win
} // namespace bkvm
