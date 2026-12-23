#include "win/dpi.h"

namespace bkvm {
namespace win {

void InitDpiAwareness() {
    // Try Win10 1703+ PerMonitorV2 dynamically (never statically import!)
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32) {
        using FnSetCtx = BOOL(WINAPI*)(HANDLE);
        auto fn_ctx = reinterpret_cast<FnSetCtx>(GetProcAddress(user32, "SetProcessDpiAwarenessContext"));
        if (fn_ctx) {
            // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 = (HANDLE)-4
            if (fn_ctx(reinterpret_cast<HANDLE>(static_cast<INT_PTR>(-4)))) {
                return;
            }
        }
    }

    // Try Win8.1+ Shcore.dll dynamically
    HMODULE shcore = LoadLibraryW(L"shcore.dll");
    if (shcore) {
        using FnSetAware = HRESULT(WINAPI*)(int);
        auto fn = reinterpret_cast<FnSetAware>(GetProcAddress(shcore, "SetProcessDpiAwareness"));
        if (fn && SUCCEEDED(fn(2))) { // PROCESS_PER_MONITOR_DPI_AWARE
            return;
        }
    }

    // Win7 / Vista fallback
    if (user32) {
        using FnSetDpiAware = BOOL(WINAPI*)();
        auto fn = reinterpret_cast<FnSetDpiAware>(GetProcAddress(user32, "SetProcessDPIAware"));
        if (fn) fn();
    }
}

UINT GetDpiForWindowSafe(HWND hwnd) {
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32 && hwnd) {
        using FnGetDpi = UINT(WINAPI*)(HWND);
        auto fn = reinterpret_cast<FnGetDpi>(GetProcAddress(user32, "GetDpiForWindow"));
        if (fn) {
            UINT dpi = fn(hwnd);
            if (dpi >= 72) return dpi;
        }
    }
    HDC hdc = GetDC(hwnd);
    if (hdc) {
        int dpi = GetDeviceCaps(hdc, LOGPIXELSY);
        ReleaseDC(hwnd, hdc);
        if (dpi >= 72) return static_cast<UINT>(dpi);
    }
    return 96;
}

int ScaleByDpi(int px_at_96, UINT dpi) {
    return MulDiv(px_at_96, static_cast<int>(dpi), 96);
}

} // namespace win
} // namespace bkvm
