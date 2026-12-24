#include "win/focus_overlay.h"

namespace bkvm {
namespace win {

namespace {
const wchar_t* kOverlayBarClass = L"BorderlessKVMFocusOverlayBar";
const COLORREF kGlowColor = RGB(239, 44, 44);
HBRUSH g_glow_brush = nullptr;
} // namespace

FocusOverlay::~FocusOverlay() {
    Destroy();
}

bool FocusOverlay::Create(HINSTANCE hinst) {
    if (bars_[0]) return true;
    if (!g_glow_brush) {
        g_glow_brush = CreateSolidBrush(kGlowColor);
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hinst;
    wc.hbrBackground = g_glow_brush;
    wc.lpszClassName = kOverlayBarClass;
    RegisterClassExW(&wc);

    for (int i = 0; i < 4; ++i) {
        bars_[i] = CreateWindowExW(
            WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
            kOverlayBarClass, L"",
            WS_POPUP,
            0, 0, kThickness, kThickness,
            nullptr, nullptr, hinst, (i == 0) ? this : nullptr);
        if (!bars_[i]) return false;
        SetLayeredWindowAttributes(bars_[i], 0, kInitialAlpha, LWA_ALPHA);
    }
    return true;
}

void FocusOverlay::Destroy() {
    if (bars_[0] && timer_id_) {
        KillTimer(bars_[0], timer_id_);
        timer_id_ = 0;
    }
    for (int i = 0; i < 4; ++i) {
        if (bars_[i]) {
            DestroyWindow(bars_[i]);
            bars_[i] = nullptr;
        }
    }
}

void FocusOverlay::Flash(const ScreenRect& screen, DWORD duration_ms) {
    if (!bars_[0] || !screen.valid()) return;
    fade_step_ = 0;

    // Position the 4 solid border bars (top, bottom, left, right)
    const int x = screen.left;
    const int y = screen.top;
    const int w = screen.width;
    const int h = screen.height;
    const int t = kThickness;

    RECT rects[4] = {
        {x, y, x + w, y + t},
        {x, y + h - t, x + w, y + h},
        {x, y + t, x + t, y + h - t},
        {x + w - t, y + t, x + w, y + h - t},
    };

    for (int i = 0; i < 4; ++i) {
        if (!bars_[i]) continue;
        SetLayeredWindowAttributes(bars_[i], 0, kInitialAlpha, LWA_ALPHA);
        SetWindowPos(bars_[i], HWND_TOPMOST,
                     rects[i].left, rects[i].top,
                     rects[i].right - rects[i].left,
                     rects[i].bottom - rects[i].top,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
        RedrawWindow(bars_[i], nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_UPDATENOW);
    }

    if (timer_id_) KillTimer(bars_[0], timer_id_);
    UINT interval = static_cast<UINT>(duration_ms / kMaxFadeSteps);
    if (interval < 25) interval = 25;
    timer_id_ = SetTimer(bars_[0], 1, interval, nullptr);
}

LRESULT CALLBACK FocusOverlay::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_CREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return 0;
    }
    auto* self = reinterpret_cast<FocusOverlay*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg) {
        case WM_TIMER:
            if (self && wParam == 1) self->OnTimer();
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
        if (bars_[0] && timer_id_) {
            KillTimer(bars_[0], timer_id_);
            timer_id_ = 0;
        }
        for (int i = 0; i < 4; ++i) {
            if (bars_[i]) ShowWindow(bars_[i], SW_HIDE);
        }
        return;
    }
    const int hold_steps = kMaxFadeSteps / 2;
    BYTE alpha = kInitialAlpha;
    if (fade_step_ > hold_steps) {
        int rem = kMaxFadeSteps - fade_step_;
        int fade_span = kMaxFadeSteps - hold_steps;
        alpha = static_cast<BYTE>(kInitialAlpha * rem / fade_span);
    }
    for (int i = 0; i < 4; ++i) {
        if (bars_[i]) SetLayeredWindowAttributes(bars_[i], 0, alpha, LWA_ALPHA);
    }
}

} // namespace win
} // namespace bkvm
