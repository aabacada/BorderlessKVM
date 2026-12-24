#include "win/service_win.h"
#include "win/system_win.h"

#include <windows.h>
#include <winsvc.h>
#include <shellapi.h>
#include <string>

#include <tlhelp32.h>

namespace bkvm {
namespace win {

namespace {

SERVICE_STATUS g_svc_status{};
SERVICE_STATUS_HANDLE g_svc_handle = nullptr;
HANDLE g_stop_event = nullptr;
HANDLE g_worker_proc = nullptr;

void ReportServiceState(DWORD state, DWORD exit_code = NO_ERROR, DWORD wait_hint = 0) {
    static DWORD checkpoint = 1;
    g_svc_status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    g_svc_status.dwCurrentState = state;
    g_svc_status.dwWin32ExitCode = exit_code;
    g_svc_status.dwWaitHint = wait_hint;
    if (state == SERVICE_START_PENDING) g_svc_status.dwControlsAccepted = 0;
    else g_svc_status.dwControlsAccepted = SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN;
    if (state == SERVICE_RUNNING || state == SERVICE_STOPPED) g_svc_status.dwCheckPoint = 0;
    else g_svc_status.dwCheckPoint = checkpoint++;
    if (g_svc_handle) SetServiceStatus(g_svc_handle, &g_svc_status);
}

void TerminateWorker() {
    if (g_worker_proc) {
        TerminateProcess(g_worker_proc, 0);
        WaitForSingleObject(g_worker_proc, 3000);
        CloseHandle(g_worker_proc);
        g_worker_proc = nullptr;
    }
}

HANDLE FindWinlogonPrimaryTokenForSession(DWORD session_id) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return nullptr;

    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    HANDLE primary_tok = nullptr;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, L"winlogon.exe") == 0) {
                DWORD pid_sess = 0xFFFFFFFFu;
                if (ProcessIdToSessionId(pe.th32ProcessID, &pid_sess) && pid_sess == session_id) {
                    HANDLE proc = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, pe.th32ProcessID);
                    if (!proc) {
                        proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
                    }
                    if (proc) {
                        HANDLE tok = nullptr;
                        if (OpenProcessToken(proc, TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY, &tok)) {
                            DuplicateTokenEx(
                                tok,
                                TOKEN_ALL_ACCESS,
                                nullptr,
                                SecurityImpersonation,
                                TokenPrimary,
                                &primary_tok);
                            CloseHandle(tok);
                        }
                        CloseHandle(proc);
                    }
                    if (primary_tok) break;
                }
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return primary_tok;
}

bool SpawnWorkerInActiveSession(DWORD session_id) {
    wchar_t exe[MAX_PATH] = {};
    if (GetModuleFileNameW(nullptr, exe, MAX_PATH) == 0) return false;

    // Prefer winlogon.exe's SYSTEM primary token in the target session (standard WinSta0\Default+Winlogon access).
    // Do NOT force TokenUIAccess=1 on an unsigned LocalSystem binary, which triggers Win7/Win11 input/hook blocks.
    HANDLE primary_tok = FindWinlogonPrimaryTokenForSession(session_id);
    if (!primary_tok) {
        HANDLE self_tok = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY, &self_tok)) {
            return false;
        }
        BOOL dup_ok = DuplicateTokenEx(
            self_tok,
            TOKEN_ALL_ACCESS,
            nullptr,
            SecurityImpersonation,
            TokenPrimary,
            &primary_tok);
        CloseHandle(self_tok);
        if (!dup_ok || !primary_tok) return false;
    }

    SetTokenInformation(primary_tok, TokenSessionId, &session_id, sizeof(session_id));

    std::wstring cmd = L"\"";
    cmd += exe;
    cmd += L"\" --worker";

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_FORCEOFFFEEDBACK;
    si.lpDesktop = const_cast<wchar_t*>(L"winsta0\\default");

    PROCESS_INFORMATION pi{};
    BOOL created = CreateProcessAsUserW(
        primary_tok,
        exe,
        &cmd[0],
        nullptr,
        nullptr,
        FALSE,
        CREATE_NO_WINDOW | NORMAL_PRIORITY_CLASS,
        nullptr,
        nullptr,
        &si,
        &pi);
    CloseHandle(primary_tok);

    if (!created) return false;
    if (pi.hThread) CloseHandle(pi.hThread);
    g_worker_proc = pi.hProcess;
    return true;
}

DWORD WINAPI ServiceCtrlHandler(DWORD ctrl, DWORD, LPVOID, LPVOID) {
    switch (ctrl) {
        case SERVICE_CONTROL_STOP:
        case SERVICE_CONTROL_SHUTDOWN:
            ReportServiceState(SERVICE_STOP_PENDING, NO_ERROR, 5000);
            if (g_stop_event) SetEvent(g_stop_event);
            return NO_ERROR;
        default:
            break;
    }
    return NO_ERROR;
}

void WINAPI ServiceMainEntry(DWORD, LPWSTR*) {
    g_svc_handle = RegisterServiceCtrlHandlerExW(kServiceName, ServiceCtrlHandler, nullptr);
    if (!g_svc_handle) return;

    ReportServiceState(SERVICE_START_PENDING, NO_ERROR, 3000);
    g_stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!g_stop_event) {
        ReportServiceState(SERVICE_STOPPED, GetLastError());
        return;
    }

    ReportServiceState(SERVICE_RUNNING);

    DWORD current_session = 0xFFFFFFFFu;
    do {
        DWORD active_session = WTSGetActiveConsoleSessionId();
        if (active_session != 0xFFFFFFFFu) {
            bool need_spawn = false;
            if (!g_worker_proc) {
                need_spawn = true;
            } else {
                DWORD exit_code = 0;
                if (!GetExitCodeProcess(g_worker_proc, &exit_code) || exit_code != STILL_ACTIVE) {
                    CloseHandle(g_worker_proc);
                    g_worker_proc = nullptr;
                    need_spawn = true;
                } else if (active_session != current_session) {
                    TerminateWorker();
                    need_spawn = true;
                }
            }
            if (need_spawn) {
                if (SpawnWorkerInActiveSession(active_session)) {
                    current_session = active_session;
                }
            }
        }
    } while (WaitForSingleObject(g_stop_event, 500) == WAIT_TIMEOUT);

    TerminateWorker();
    CloseHandle(g_stop_event);
    g_stop_event = nullptr;
    ReportServiceState(SERVICE_STOPPED);
}

} // namespace

ServiceStatusInfo QueryServiceStatusInfo() {
    ServiceStatusInfo info;
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) return info;
    SC_HANDLE svc = OpenServiceW(scm, kServiceName, SERVICE_QUERY_STATUS);
    if (svc) {
        info.installed = true;
        SERVICE_STATUS_PROCESS ssp{};
        DWORD bytes = 0;
        if (QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO,
                                 reinterpret_cast<LPBYTE>(&ssp), sizeof(ssp), &bytes)) {
            info.running = (ssp.dwCurrentState == SERVICE_RUNNING || ssp.dwCurrentState == SERVICE_START_PENDING);
        }
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
    return info;
}

bool InstallWindowsService() {
    wchar_t exe[MAX_PATH] = {};
    if (GetModuleFileNameW(nullptr, exe, MAX_PATH) == 0) return false;
    std::wstring bin_path = L"\"";
    bin_path += exe;
    bin_path += L"\" --service";

    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ALL_ACCESS);
    if (!scm) return false;

    SC_HANDLE svc = OpenServiceW(scm, kServiceName, SERVICE_ALL_ACCESS);
    if (svc) {
        ChangeServiceConfigW(
            svc,
            SERVICE_WIN32_OWN_PROCESS,
            SERVICE_AUTO_START,
            SERVICE_ERROR_NORMAL,
            bin_path.c_str(),
            nullptr, nullptr, nullptr, nullptr, nullptr,
            kServiceDisplayName);
    } else {
        svc = CreateServiceW(
            scm,
            kServiceName,
            kServiceDisplayName,
            SERVICE_ALL_ACCESS,
            SERVICE_WIN32_OWN_PROCESS,
            SERVICE_AUTO_START,
            SERVICE_ERROR_NORMAL,
            bin_path.c_str(),
            nullptr, nullptr, nullptr,
            nullptr, // LocalSystem
            nullptr);
    }

    if (!svc) {
        CloseServiceHandle(scm);
        return false;
    }

    // Configure auto-restart on unexpected failure
    SC_ACTION actions[3]{};
    actions[0].Type = SC_ACTION_RESTART;
    actions[0].Delay = 3000;
    actions[1].Type = SC_ACTION_RESTART;
    actions[1].Delay = 5000;
    actions[2].Type = SC_ACTION_NONE;
    actions[2].Delay = 0;

    SERVICE_FAILURE_ACTIONSW sfa{};
    sfa.dwResetPeriod = 86400;
    sfa.cActions = 3;
    sfa.lpsaActions = actions;
    ChangeServiceConfig2W(svc, SERVICE_CONFIG_FAILURE_ACTIONS, &sfa);

    SERVICE_DESCRIPTIONW desc{};
    desc.lpDescription = const_cast<wchar_t*>(
        L"\u63D0\u4F9B\u5F00\u673A\u9501\u5C4F\u754C\u9762\u4E0B\u7684\u8DE8\u5C4F\u952E\u9F20\u5171\u4EAB\u652F\u6301\u3002");
    ChangeServiceConfig2W(svc, SERVICE_CONFIG_DESCRIPTION, &desc);

    StartServiceW(svc, 0, nullptr);
    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return true;
}

bool UninstallWindowsService() {
    StopWindowsService();
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ALL_ACCESS);
    if (!scm) return false;
    SC_HANDLE svc = OpenServiceW(scm, kServiceName, DELETE | SERVICE_STOP | SERVICE_QUERY_STATUS);
    if (!svc) {
        CloseServiceHandle(scm);
        return true;
    }
    BOOL ok = DeleteService(svc);
    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return ok != FALSE;
}

bool StartWindowsService() {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) return false;
    SC_HANDLE svc = OpenServiceW(scm, kServiceName, SERVICE_START | SERVICE_QUERY_STATUS);
    if (!svc) {
        CloseServiceHandle(scm);
        return false;
    }
    BOOL ok = StartServiceW(svc, 0, nullptr);
    if (!ok && GetLastError() == ERROR_SERVICE_ALREADY_RUNNING) ok = TRUE;
    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return ok != FALSE;
}

bool StopWindowsService() {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) return false;
    SC_HANDLE svc = OpenServiceW(scm, kServiceName, SERVICE_STOP | SERVICE_QUERY_STATUS);
    if (!svc) {
        CloseServiceHandle(scm);
        return true;
    }
    SERVICE_STATUS st{};
    ControlService(svc, SERVICE_CONTROL_STOP, &st);
    for (int i = 0; i < 30; ++i) {
        if (QueryServiceStatus(svc, &st) && st.dwCurrentState == SERVICE_STOPPED) {
            break;
        }
        Sleep(150);
    }
    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return true;
}

bool RunServiceControlElevated(const std::wstring& flag_arg) {
    wchar_t exe[MAX_PATH] = {};
    if (GetModuleFileNameW(nullptr, exe, MAX_PATH) == 0) return false;

    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = IsRunningAsAdmin() ? L"open" : L"runas";
    sei.lpFile = exe;
    sei.lpParameters = flag_arg.c_str();
    sei.nShow = SW_HIDE;
    if (!ShellExecuteExW(&sei)) return false;
    if (sei.hProcess) {
        WaitForSingleObject(sei.hProcess, 15000);
        DWORD code = 1;
        GetExitCodeProcess(sei.hProcess, &code);
        CloseHandle(sei.hProcess);
        return code == 0;
    }
    return true;
}

int RunServiceMain() {
    SERVICE_TABLE_ENTRYW table[] = {
        {const_cast<wchar_t*>(kServiceName), ServiceMainEntry},
        {nullptr, nullptr},
    };
    if (!StartServiceCtrlDispatcherW(table)) {
        return 1;
    }
    return 0;
}

} // namespace win
} // namespace bkvm
