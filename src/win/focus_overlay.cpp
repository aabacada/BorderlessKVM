#include "win/focus_overlay.h"

namespace bkvm {
namespace win {

namespace {
const wchar_t* kOverlayClass = L"BorderlessKVMFocusOverlay";
const COLORREF kColorKey = RGB(0, 0, 0);
const COLORREF kGlowColor = RGB(0, 180, 255);
} // namespace

FocusOverlay::~FocusOverlay() {
    Destroy();
}

bool FocusOverlay::Create(HINSTANCE hinst) {
    if (hwnd_) return true;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hinst;
    wc.lpszClassName = kOverlayClass;
    RegisterClassExW(&wc);

    hwnd_ = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kOverlayClass, L"",
        WS_POPUP,
        0, 0, 100, 100,
        nullptr, nullptr, hinst, this);
    if (!hwnd_) return false;
    SetLayeredWindowAttributes(hwnd_, kColorKey, 220, LWA_COLORKEY | LWA_ALPHA);
    return true;
}

void FocusOverlay::Destroy() {
    if (hwnd_) {
        if (timer_id_) {
            KillTimer(hwnd_, timer_id_);
            timer_id_ = 0;
        }
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

void FocusOverlay::Flash(const ScreenRect& screen, DWORD duration_ms) {
    if (!hwnd_ || !screen.valid()) return;
    fade_step_ = 0;
    SetWindowPos(hwnd_, HWND_TOPMOST,
                 screen.left, screen.top, screen.width, screen.height,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    SetLayeredWindowAttributes(hwnd_, kColorKey, 220, LWA_COLORKEY | LWA_ALPHA);
    InvalidateRect(hwnd_, nullptr, TRUE);

    if (timer_id_) KillTimer(hwnd_, timer_id_);
    UINT interval = static_cast<UINT>(duration_ms / kMaxFadeSteps);
    if (interval < 20) interval = 20;
    timer_id_ = SetTimer(hwnd_, 1, interval, nullptr);
}

LRESULT CALLBACK FocusOverlay::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_CREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return 0;
    }
    auto* self = reinterpret_cast<FocusOverlay*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
        case WM_PAINT:
            self->OnPaint();
            return 0;
        case WM_TIMER:
            if (wParam == 1) self->OnTimer();
            return 0;
        case WM_NCHITTEST:
            return HTTRANSPARENT;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void FocusOverlay::OnTimer() {
    ++fade_step_;
    if (fade_step_ >= kMaxFadeSteps) {
        if (timer_id_) {
            KillTimer(hwnd_, timer_id_);
            timer_id_ = 0;
        }
        ShowWindow(hwnd_, SW_HIDE);
        return;
    }
    BYTE alpha = static_cast<BYTE>(220 * (kMaxFadeSteps - fade_step_) / kMaxFadeSteps);
    SetLayeredWindowAttributes(hwnd_, kColorKey, alpha, LWA_COLORKEY | LWA_ALPHA);
}

void FocusOverlay::OnPaint() {
    PAINTSTRUCT ps{};
    HDC hdc = BeginPaint(hwnd_, &ps);
    RECT rc{};
    GetClientRect(hwnd_, &rc);

    HBRUSH bg = CreateSolidBrush(kColorKey);
    FillRect(hdc, &rc, bg);
    DeleteObject(bg);

    int thickness = 6;
    HBRUSH border = CreateSolidBrush(kGlowColor);
    RECT top_r{0, 0, rc.right, thickness};
    RECT bot_r{0, rc.bottom - thickness, rc.right, rc.bottom};
    RECT left_r{0, 0, thickness, rc.bottom};
    RECT right_r{rc.right - thickness, 0, rc.right, rc.bottom};
    FillRect(hdc, &top_r, border);
    FillRect(hdc, &bot_r, border);
    FillRect(hdc, &left_r, border);
    FillRect(hdc, &right_r, border);
    DeleteObject(border);

    EndPaint(hwnd_, &ps);
}

} // namespace win
} // namespace bkvm
