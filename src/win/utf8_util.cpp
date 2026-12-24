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

std::string GetLegacyUserConfigPathUtf8() {
    wchar_t path[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, path))) {
        std::wstring p = path;
        p += L"\\BorderlessKVM\\config.ini";
        return WideToUtf8(p);
    }
    return "config.ini";
}

std::string GetMachineConfigPathUtf8() {
    wchar_t path[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_COMMON_APPDATA, nullptr, 0, path))) {
        std::wstring p = path;
        p += L"\\BorderlessKVM\\config.ini";
        return WideToUtf8(p);
    }
    return GetLegacyUserConfigPathUtf8();
}

std::string GetAppDataConfigPathUtf8() {
    // Prefer ProgramData shared config so standalone & service modes share the same settings.
    // Falls back to %APPDATA% if ProgramData is unavailable.
    std::string machine = GetMachineConfigPathUtf8();
    if (!machine.empty()) {
        DWORD attr = GetFileAttributesW(Utf8ToWide(machine).c_str());
        if (attr != INVALID_FILE_ATTRIBUTES) {
            return machine;
        }
    }
    return GetLegacyUserConfigPathUtf8();
}

void MigrateLegacyConfigIfNeeded() {
    std::string machine = GetMachineConfigPathUtf8();
    std::string legacy = GetLegacyUserConfigPathUtf8();
    if (machine.empty() || legacy.empty() || machine == legacy) return;
    std::wstring wm = Utf8ToWide(machine);
    std::wstring wl = Utf8ToWide(legacy);
    if (GetFileAttributesW(wm.c_str()) != INVALID_FILE_ATTRIBUTES) return;
    if (GetFileAttributesW(wl.c_str()) == INVALID_FILE_ATTRIBUTES) return;

    size_t pos = wm.find_last_of(L"\\/");
    if (pos != std::wstring::npos) {
        std::wstring dir = wm.substr(0, pos);
        CreateDirectoryW(dir.c_str(), nullptr);
    }
    CopyFileW(wl.c_str(), wm.c_str(), TRUE);
}

std::string GetClipCacheDirUtf8() {
    wchar_t tmp[MAX_PATH] = {};
    DWORD n = GetTempPathW(MAX_PATH, tmp);
    std::wstring base = (n > 0) ? std::wstring(tmp, n) : std::wstring(L".\\");
    wchar_t long_buf[MAX_PATH] = {};
    DWORD ln = GetLongPathNameW(base.c_str(), long_buf, MAX_PATH);
    if (ln > 0 && ln < MAX_PATH) {
        base.assign(long_buf, ln);
    }
    if (!base.empty() && base.back() != L'\\' && base.back() != L'/') base.push_back(L'\\');
    std::wstring p = base + L"BorderlessKVM\\ClipCache";
    CreateDirectoryW((base + L"BorderlessKVM").c_str(), nullptr);
    CreateDirectoryW(p.c_str(), nullptr);
    return WideToUtf8(p);
}

std::string GetPasteStageDirUtf8() {
    wchar_t tmp[MAX_PATH] = {};
    DWORD n = GetTempPathW(MAX_PATH, tmp);
    std::wstring base = (n > 0) ? std::wstring(tmp, n) : std::wstring(L".\\");
    wchar_t long_buf[MAX_PATH] = {};
    DWORD ln = GetLongPathNameW(base.c_str(), long_buf, MAX_PATH);
    if (ln > 0 && ln < MAX_PATH) {
        base.assign(long_buf, ln);
    }
    if (!base.empty() && base.back() != L'\\' && base.back() != L'/') base.push_back(L'\\');
    std::wstring p = base + L"BorderlessKVM\\PasteStage";
    CreateDirectoryW((base + L"BorderlessKVM").c_str(), nullptr);
    CreateDirectoryW(p.c_str(), nullptr);
    return WideToUtf8(p);
}

std::string GetDefaultReceiveDirUtf8() {
    return GetClipCacheDirUtf8();
}

} // namespace win
} // namespace bkvm
