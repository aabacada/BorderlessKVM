#include "ui/progress_popup.h"
#include "ui/strings_zh_cn.h"
#include "win/dpi.h"
#include "win/system_win.h"
#include "win/utf8_util.h"

#include <commctrl.h>
#include <cstdio>

namespace bkvm {
namespace ui {

namespace {
const wchar_t* kProgClass = L"BorderlessKVMProgressPopup";
constexpr int kIdCancel = 301;
constexpr int kIdOpen = 302;
constexpr int kIdClose = 303;
constexpr UINT_PTR kTimerAutoHide = 1;

std::wstring FormatBytes(uint64_t b) {
    char buf[64];
    if (b >= 1024ULL * 1024 * 1024) {
        std::snprintf(buf, sizeof(buf), "%.2f GB", double(b) / (1024.0 * 1024.0 * 1024.0));
    } else if (b >= 1024ULL * 1024) {
        std::snprintf(buf, sizeof(buf), "%.1f MB", double(b) / (1024.0 * 1024.0));
    } else if (b >= 1024ULL) {
        std::snprintf(buf, sizeof(buf), "%.1f KB", double(b) / 1024.0);
    } else {
        std::snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(b));
    }
    return win::Utf8ToWide(buf);
}

} // namespace

bool ProgressPopup::Create(HINSTANCE hinst, HFONT font) {
    font_ = font;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hinst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = kProgClass;
    RegisterClassExW(&wc);

    hwnd_ = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kProgClass, win::Utf8ToWide(str::kAppName).c_str(),
        WS_POPUP | WS_BORDER,
        0, 0, 360, 128,
        nullptr, nullptr, hinst, this);
    if (!hwnd_) return false;

    UINT dpi = win::GetDpiForWindowSafe(hwnd_);
    auto sc = [&](int v) { return win::ScaleByDpi(v, dpi); };

    SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, sc(360), sc(132), SWP_NOACTIVATE | SWP_NOMOVE | SWP_HIDEWINDOW);

    lbl_title_ = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_LEFT,
                                 sc(12), sc(10), sc(336), sc(20), hwnd_, nullptr, hinst, nullptr);
    lbl_file_ = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_PATHELLIPSIS,
                                sc(12), sc(33), sc(336), sc(18), hwnd_, nullptr, hinst, nullptr);
    prog_bar_ = CreateWindowExW(0, PROGRESS_CLASSW, L"", WS_CHILD | WS_VISIBLE | PBS_SMOOTH,
                                sc(12), sc(56), sc(336), sc(18), hwnd_, nullptr, hinst, nullptr);
    SendMessageW(prog_bar_, PBM_SETRANGE32, 0, 1000);

    lbl_stat_ = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_LEFT,
                                sc(12), sc(80), sc(336), sc(18), hwnd_, nullptr, hinst, nullptr);

    btn_cancel_ = CreateWindowExW(0, L"BUTTON", win::Utf8ToWide(str::kBtnCancel).c_str(),
                                  WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                  sc(268), sc(100), sc(80), sc(24), hwnd_, reinterpret_cast<HMENU>(kIdCancel), hinst, nullptr);
    btn_open_ = CreateWindowExW(0, L"BUTTON", win::Utf8ToWide(str::kBtnOpenFolder).c_str(),
                                WS_CHILD | BS_PUSHBUTTON,
                                sc(170), sc(100), sc(92), sc(24), hwnd_, reinterpret_cast<HMENU>(kIdOpen), hinst, nullptr);
    btn_close_ = CreateWindowExW(0, L"BUTTON", win::Utf8ToWide(str::kBtnClose).c_str(),
                                 WS_CHILD | BS_PUSHBUTTON,
                                 sc(268), sc(100), sc(80), sc(24), hwnd_, reinterpret_cast<HMENU>(kIdClose), hinst, nullptr);

    HWND ctrls[] = {lbl_title_, lbl_file_, lbl_stat_, btn_cancel_, btn_open_, btn_close_};
    for (HWND c : ctrls) {
        if (c && font_) SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);
    }
    return true;
}

void ProgressPopup::Destroy() {
    if (hwnd_) {
        KillTimer(hwnd_, kTimerAutoHide);
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

void ProgressPopup::PositionBottomRight() {
    if (!hwnd_) return;
    RECT wa{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    RECT rc{};
    GetWindowRect(hwnd_, &rc);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    UINT dpi = win::GetDpiForWindowSafe(hwnd_);
    int margin = win::ScaleByDpi(14, dpi);
    SetWindowPos(hwnd_, HWND_TOPMOST, wa.right - w - margin, wa.bottom - h - margin, w, h,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void ProgressPopup::UpdateProgress(const FileTransferProgress& p) {
    if (!hwnd_) return;
    KillTimer(hwnd_, kTimerAutoHide);

    current_tid_ = p.transfer_id;
    current_sending_ = p.is_sending;
    target_dir_ = p.target_dir;

    std::wstring title;
    if (p.failed) title = win::Utf8ToWide(str::kProgFailed);
    else if (p.canceled) title = win::Utf8ToWide(str::kProgCanceled);
    else if (p.finished) title = win::Utf8ToWide(str::kProgDone);
    else title = win::Utf8ToWide(p.is_sending ? str::kProgSending : str::kProgReceiving);
    SetWindowTextW(lbl_title_, title.c_str());

    std::wstring fname = p.failed && !p.error_message.empty()
        ? win::Utf8ToWide(p.error_message)
        : win::Utf8ToWide(p.current_name);
    SetWindowTextW(lbl_file_, fname.c_str());

    int permille = 0;
    if (p.finished) permille = 1000;
    else if (p.total_bytes > 0) {
        permille = static_cast<int>((double(p.bytes_done) / double(p.total_bytes)) * 1000.0);
        if (permille > 1000) permille = 1000;
    }
    SendMessageW(prog_bar_, PBM_SETPOS, permille, 0);

    std::wstring stat = std::to_wstring(permille / 10) + L"%  (" +
                        FormatBytes(p.bytes_done) + L" / " + FormatBytes(p.total_bytes) + L")";
    if (!p.finished && !p.canceled && !p.failed && p.bytes_per_sec > 1.0) {
        stat += L"  " + FormatBytes(static_cast<uint64_t>(p.bytes_per_sec)) + L"/s";
    }
    SetWindowTextW(lbl_stat_, stat.c_str());

    bool done_state = (p.finished || p.canceled || p.failed);
    ShowWindow(btn_cancel_, done_state ? SW_HIDE : SW_SHOW);
    ShowWindow(btn_open_, (!p.is_sending && p.finished && !target_dir_.empty()) ? SW_SHOW : SW_HIDE);
    ShowWindow(btn_close_, done_state ? SW_SHOW : SW_HIDE);

    PositionBottomRight();
    if (done_state) {
        SetTimer(hwnd_, kTimerAutoHide, 8000, nullptr);
    }
}

void ProgressPopup::Hide() {
    if (hwnd_) {
        KillTimer(hwnd_, kTimerAutoHide);
        ShowWindow(hwnd_, SW_HIDE);
    }
}

LRESULT CALLBACK ProgressPopup::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_CREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return 0;
    }
    auto* self = reinterpret_cast<ProgressPopup*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_TIMER:
            if (wParam == kTimerAutoHide) {
                self->Hide();
            }
            return 0;
        case WM_COMMAND: {
            int id = LOWORD(wParam);
            if (id == kIdCancel) {
                if (self->on_cancel_) self->on_cancel_(self->current_tid_, self->current_sending_);
            } else if (id == kIdOpen) {
                if (!self->target_dir_.empty()) win::OpenFolderInExplorer(self->target_dir_);
                self->Hide();
            } else if (id == kIdClose) {
                self->Hide();
            }
            return 0;
        }
        default:
            return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

} // namespace ui
} // namespace bkvm
