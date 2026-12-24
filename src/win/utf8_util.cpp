#include "win/utf8_util.h"

#include <windows.h>
#include <objbase.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shlguid.h>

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

std::string GetExeDirUtf8() {
    wchar_t exe[MAX_PATH] = {};
    DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return ".";
    std::wstring w(exe, n);
    size_t pos = w.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return ".";
    return WideToUtf8(w.substr(0, pos));
}

bool EnsureDirectoryExistsUtf8(const std::string& dir_utf8) {
    if (dir_utf8.empty()) return false;
    std::wstring w = Utf8ToWide(dir_utf8);
    if (w.empty()) return false;
    for (size_t i = 0; i <= w.size(); ++i) {
        if (i == w.size() || w[i] == L'\\' || w[i] == L'/') {
            if (i > 2) {
                std::wstring sub = w.substr(0, i);
                CreateDirectoryW(sub.c_str(), nullptr);
            }
        }
    }
    DWORD attr = GetFileAttributesW(w.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

std::string GetDefaultReceiveDirUtf8() {
    UINT dt = GetDriveTypeW(L"D:\\");
    DWORD root_attr = GetFileAttributesW(L"D:\\");
    if (root_attr != INVALID_FILE_ATTRIBUTES &&
        dt != DRIVE_UNKNOWN && dt != DRIVE_NO_ROOT_DIR && dt != DRIVE_CDROM) {
        std::wstring d_dir = L"D:\\\u8DE8\u5C4F\u63A5\u6536\u6587\u4EF6"; // D:\跨屏接收文件
        CreateDirectoryW(d_dir.c_str(), nullptr);
        DWORD da = GetFileAttributesW(d_dir.c_str());
        if (da != INVALID_FILE_ATTRIBUTES && (da & FILE_ATTRIBUTE_DIRECTORY)) {
            return WideToUtf8(d_dir);
        }
    }
    std::string exe_dir = GetExeDirUtf8();
    return exe_dir.empty() ? "." : exe_dir;
}

bool CreateDesktopShortcutToDir(const std::string& target_dir_utf8, bool overwrite_if_exists) {
    if (target_dir_utf8.empty()) return false;
    EnsureDirectoryExistsUtf8(target_dir_utf8);

    wchar_t desktop[MAX_PATH] = {};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_DESKTOPDIRECTORY, nullptr, 0, desktop))) {
        return false;
    }
    std::wstring lnk_path = std::wstring(desktop) + L"\\\u8DE8\u5C4F\u63A5\u6536\u6587\u4EF6.lnk"; // 跨屏接收文件.lnk
    if (!overwrite_if_exists && GetFileAttributesW(lnk_path.c_str()) != INVALID_FILE_ATTRIBUTES) {
        return true;
    }

    HRESULT hr_com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool need_uninit = SUCCEEDED(hr_com);

    IShellLinkW* psl = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, reinterpret_cast<void**>(&psl));
    bool ok = false;
    if (SUCCEEDED(hr) && psl) {
        std::wstring target_w = Utf8ToWide(target_dir_utf8);
        psl->SetPath(target_w.c_str());
        psl->SetDescription(L"\u65E0\u754C\u952E\u9F20 \u8DE8\u5C4F\u63A5\u6536\u6587\u4EF6\u76EE\u5F55");
        IPersistFile* ppf = nullptr;
        if (SUCCEEDED(psl->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&ppf))) && ppf) {
            ok = SUCCEEDED(ppf->Save(lnk_path.c_str(), TRUE));
            ppf->Release();
        }
        psl->Release();
    }
    if (need_uninit) CoUninitialize();
    return ok;
}

} // namespace win
} // namespace bkvm
