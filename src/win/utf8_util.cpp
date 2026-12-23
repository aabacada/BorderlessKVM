#include "win/utf8_util.h"

#include <windows.h>
#include <shlobj.h>

namespace bkvm {
namespace win {

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (len <= 0) return {};
    std::wstring w(len, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &w[0], len);
    return w;
}

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string s(len, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), &s[0], len, nullptr, nullptr);
    return s;
}

std::string GetAppDataConfigPathUtf8() {
    wchar_t path[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, path))) {
        std::wstring p = path;
        p += L"\\BorderlessKVM\\config.ini";
        return WideToUtf8(p);
    }
    return "config.ini";
}

std::string GetDefaultReceiveDirUtf8() {
    wchar_t path[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_DESKTOPDIRECTORY, nullptr, 0, path))) {
        std::wstring p = path;
        p += L"\\\u8DE8\u5C4F\u63A5\u6536\u6587\u4EF6"; // 跨屏接收文件
        return WideToUtf8(p);
    }
    return "received_files";
}

} // namespace win
} // namespace bkvm
