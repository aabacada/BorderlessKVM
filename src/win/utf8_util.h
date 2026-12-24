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
std::string GetClipCacheDirUtf8();
std::string GetPasteStageDirUtf8();
std::string GetDefaultReceiveDirUtf8();

} // namespace win
} // namespace bkvm
