#include "core/protocol.h"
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

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        for (int i = 1; i < argc; ++i) {
            if (wcscmp(argv[i], L"--send-to") == 0 && i + 2 < argc) {
                uint64_t peer_id = _wcstoui64(argv[i + 1], nullptr, 10);
                std::string path_utf8 = bkvm::win::WideToUtf8(argv[i + 2]);
                LocalFree(argv);
                argv = nullptr;

                HWND existing = FindWindowW(bkvm::ui::MainWindow::WindowClassName(), nullptr);
                if (existing && peer_id != 0 && !path_utf8.empty()) {
                    bkvm::ByteWriter w;
                    w.WriteU64(peer_id);
                    w.WriteString(path_utf8);
                    COPYDATASTRUCT cds{};
                    cds.dwData = bkvm::ui::MainWindow::kCopyDataSendToPeer;
                    cds.cbData = static_cast<DWORD>(w.Data().size());
                    cds.lpData = const_cast<uint8_t*>(w.Data().data());
                    SendMessageW(existing, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&cds));
                    return 0;
                }
                if (!existing) {
                    MessageBoxW(nullptr,
                                L"\u8BF7\u5148\u8FD0\u884C\u65E0\u754C\u952E\u9F20\u5E76\u8FDE\u63A5\u76EE\u6807\u7535\u8111\u3002",
                                L"\u65E0\u754C\u952E\u9F20",
                                MB_ICONINFORMATION | MB_OK);
                    return 1;
                }
                return 0;
            }
        }
        LocalFree(argv);
    }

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
