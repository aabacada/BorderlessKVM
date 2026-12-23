#include "net/socket_util.h"
#include "ui/main_window.h"
#include "ui/resource.h"
#include "win/dpi.h"

#include <commctrl.h>
#include <objbase.h>
#include <shellapi.h>
#include <windows.h>

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR lpCmdLine, int) {
    // Enforce single instance per user session
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\BorderlessKVM_SingleInstance");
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
    icc.dwICC = ICC_STANDARD_CLASSES | ICC_TAB_CLASSES | ICC_PROGRESS_CLASS;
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
