#include "net/socket_util.h"
#include "ui/main_window.h"
#include "ui/resource.h"
#include "win/dpi.h"
#include "win/service_win.h"
#include "win/utf8_util.h"
#include "win/worker_host.h"

#include <commctrl.h>
#include <objbase.h>
#include <shellapi.h>
#include <windows.h>

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR lpCmdLine, int) {
    bkvm::win::MigrateLegacyConfigIfNeeded();

    if (lpCmdLine) {
        if (wcsstr(lpCmdLine, L"--service") != nullptr) {
            return bkvm::win::RunServiceMain();
        }
        if (wcsstr(lpCmdLine, L"--worker") != nullptr) {
            return bkvm::win::RunWorkerMain(hInstance);
        }
        if (wcsstr(lpCmdLine, L"--install-service") != nullptr) {
            return bkvm::win::InstallWindowsService() ? 0 : 1;
        }
        if (wcsstr(lpCmdLine, L"--start-service") != nullptr) {
            return bkvm::win::StartWindowsService() ? 0 : 1;
        }
        if (wcsstr(lpCmdLine, L"--stop-service") != nullptr) {
            return bkvm::win::StopWindowsService() ? 0 : 1;
        }
        if (wcsstr(lpCmdLine, L"--uninstall-service") != nullptr) {
            return bkvm::win::UninstallWindowsService() ? 0 : 1;
        }
    }

    // Enforce single UI instance per user session (separate mutex from worker)
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\BorderlessKVM_UI_Instance");
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND existing = FindWindowW(bkvm::ui::MainWindow::WindowClassName(), nullptr);
        if (existing) {
            PostMessageW(existing, WM_BKVM_SHOW_WINDOW, 0, 0);
        }
        CloseHandle(mutex);
        return 0;
    }

    bkvm::win::InitDpiAwareness();

    INITCOMMONCONTROLSEX icc{};
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_STANDARD_CLASSES | ICC_TAB_CLASSES | ICC_PROGRESS_CLASS | ICC_BAR_CLASSES;
    InitCommonControlsEx(&icc);

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bkvm::net::InitSockets();

    bool start_minimized = (lpCmdLine && wcsstr(lpCmdLine, L"--minimized") != nullptr);

    int exit_code = 0;
    {
        bkvm::ui::MainWindow app;
        if (app.Initialize(hInstance, start_minimized)) {
            exit_code = app.RunMessageLoop();
        } else {
            exit_code = 1;
        }
    }

    bkvm::net::CleanupSockets();
    CoUninitialize();
    if (mutex) CloseHandle(mutex);
    return exit_code;
}
