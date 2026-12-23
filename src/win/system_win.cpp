#include "win/system_win.h"
#include "win/utf8_util.h"

#include <windows.h>
#include <shellapi.h>

namespace bkvm {
namespace win {

namespace {
const wchar_t* kRunKeyPath = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
const wchar_t* kRunValueName = L"BorderlessKVM";
} // namespace

std::string GetLocalComputerNameUtf8() {
    wchar_t buf[256] = {};
    DWORD sz = 256;
    if (GetComputerNameW(buf, &sz)) {
        return WideToUtf8(buf);
    }
    return "Windows-PC";
}

std::string GetExePathUtf8() {
    wchar_t buf[MAX_PATH] = {};
    DWORD len = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (len > 0) return WideToUtf8(std::wstring(buf, len));
    return {};
}

bool IsRunningAsAdmin() {
    BOOL is_admin = FALSE;
    PSID admin_group = nullptr;
    SID_IDENTIFIER_AUTHORITY nt_auth = SECURITY_NT_AUTHORITY;
    if (AllocateAndInitializeSid(&nt_auth, 2, SECURITY_BUILTIN_DOMAIN_RID,
                                 DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &admin_group)) {
        CheckTokenMembership(nullptr, admin_group, &is_admin);
        FreeSid(admin_group);
    }
    return is_admin != FALSE;
}

bool RestartAsAdmin(const std::wstring& extra_args) {
    wchar_t exe[MAX_PATH] = {};
    if (GetModuleFileNameW(nullptr, exe, MAX_PATH) == 0) return false;
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.lpVerb = L"runas";
    sei.lpFile = exe;
    sei.lpParameters = extra_args.empty() ? nullptr : extra_args.c_str();
    sei.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&sei) != FALSE;
}

bool SetAutoStartEnabled(bool enable) {
    HKEY hkey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKeyPath, 0, KEY_SET_VALUE, &hkey) != ERROR_SUCCESS) {
        return false;
    }
    bool ok = false;
    if (enable) {
        wchar_t exe[MAX_PATH] = {};
        if (GetModuleFileNameW(nullptr, exe, MAX_PATH) > 0) {
            std::wstring cmd = L"\"";
            cmd += exe;
            cmd += L"\" --minimized";
            DWORD bytes = static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t));
            ok = RegSetValueExW(hkey, kRunValueName, 0, REG_SZ,
                                reinterpret_cast<const BYTE*>(cmd.c_str()), bytes) == ERROR_SUCCESS;
        }
    } else {
        LSTATUS rc = RegDeleteValueW(hkey, kRunValueName);
        ok = (rc == ERROR_SUCCESS || rc == ERROR_FILE_NOT_FOUND);
    }
    RegCloseKey(hkey);
    return ok;
}

bool IsAutoStartEnabled() {
    HKEY hkey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKeyPath, 0, KEY_QUERY_VALUE, &hkey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0;
    DWORD sz = 0;
    LSTATUS rc = RegQueryValueExW(hkey, kRunValueName, nullptr, &type, nullptr, &sz);
    RegCloseKey(hkey);
    return rc == ERROR_SUCCESS && type == REG_SZ;
}

bool AddFirewallRules(uint16_t udp_port, uint16_t tcp_port) {
    wchar_t exe[MAX_PATH] = {};
    if (GetModuleFileNameW(nullptr, exe, MAX_PATH) == 0) return false;

    std::wstring cmd = L"/c "
        L"netsh advfirewall firewall delete rule name=\"BorderlessKVM UDP\" >nul 2>&1 & "
        L"netsh advfirewall firewall delete rule name=\"BorderlessKVM TCP\" >nul 2>&1 & "
        L"netsh advfirewall firewall add rule name=\"BorderlessKVM UDP\" dir=in action=allow protocol=UDP localport="
        + std::to_wstring(udp_port) + L" program=\"" + exe + L"\" enable=yes & "
        L"netsh advfirewall firewall add rule name=\"BorderlessKVM TCP\" dir=in action=allow protocol=TCP localport="
        + std::to_wstring(tcp_port) + L" program=\"" + exe + L"\" enable=yes";

    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = IsRunningAsAdmin() ? L"open" : L"runas";
    sei.lpFile = L"cmd.exe";
    sei.lpParameters = cmd.c_str();
    sei.nShow = SW_HIDE;

    if (!ShellExecuteExW(&sei)) return false;
    if (sei.hProcess) {
        WaitForSingleObject(sei.hProcess, 8000);
        DWORD exit_code = 1;
        GetExitCodeProcess(sei.hProcess, &exit_code);
        CloseHandle(sei.hProcess);
        return exit_code == 0;
    }
    return true;
}

void OpenFolderInExplorer(const std::string& path_utf8) {
    std::wstring wp = Utf8ToWide(path_utf8);
    if (wp.empty()) return;
    CreateDirectoryW(wp.c_str(), nullptr);
    ShellExecuteW(nullptr, L"open", wp.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

bool LockLocalWorkstation() {
    return LockWorkStation() != FALSE;
}

} // namespace win
} // namespace bkvm
