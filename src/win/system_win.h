#pragma once

#include <cstdint>
#include <string>

namespace bkvm {
namespace win {

std::string GetLocalComputerNameUtf8();
std::string GetExePathUtf8();
bool IsRunningAsAdmin();
bool RestartAsAdmin(const std::wstring& extra_args = L"");
bool SetAutoStartEnabled(bool enable);
bool IsAutoStartEnabled();
bool AddFirewallRules(uint16_t udp_port, uint16_t tcp_port);
void OpenFolderInExplorer(const std::string& path_utf8);
bool LockLocalWorkstation();

} // namespace win
} // namespace bkvm
