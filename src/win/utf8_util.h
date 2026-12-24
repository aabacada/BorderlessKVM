#pragma once

#include <string>

namespace bkvm {
namespace win {

std::wstring Utf8ToWide(const std::string& s);
std::string WideToUtf8(const std::wstring& w);
std::string GetAppDataConfigPathUtf8();
std::string GetMachineConfigPathUtf8();
std::string GetLegacyUserConfigPathUtf8();
void MigrateLegacyConfigIfNeeded();
std::string GetExeDirUtf8();
bool EnsureDirectoryExistsUtf8(const std::string& dir_utf8);
std::string GetClipCacheDirUtf8();
std::string GetPasteStageDirUtf8();
std::string GetDefaultReceiveDirUtf8();
bool CreateDesktopShortcutToDir(const std::string& target_dir_utf8, bool overwrite_if_exists = true);

} // namespace win
} // namespace bkvm
