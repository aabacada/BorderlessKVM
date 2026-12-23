#include "win/input_hook.h"
#include "core/layout.h"
#include "win/input_inject.h"

#include <cstring>

namespace bkvm {
namespace win {

InputHook* InputHook::s_instance_ = nullptr;

namespace {

HCURSOR CreateBlankCursor() {
    uint8_t and_mask[128];
    uint8_t xor_mask[128];
    std::memset(and_mask, 0xFF, sizeof(and_mask));
    std::memset(xor_mask, 0x00, sizeof(xor_mask));
    return CreateCursor(GetModuleHandleW(nullptr), 0, 0, 32, 32, and_mask, xor_mask);
}

const wchar_t* kCatcherClass = L"BorderlessKVMCursorCatcher";

} // namespace

InputHook::~InputHook() {
    Stop();
}

LRESULT CALLBACK InputHook::CatcherWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_SETCURSOR && s_instance_ && s_instance_->blank_cursor_) {
        SetCursor(s_instance_->blank_cursor_);
        return TRUE;
    }
    if (msg == WM_MOUSEACTIVATE) {
        return MA_NOACTIVATE;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void InputHook::CreateCatcherWindow(HINSTANCE hinst) {
    if (catcher_hwnd_) return;
    blank_cursor_ = CreateBlankCursor();

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = CatcherWndProc;
    wc.hInstance = hinst;
    wc.hCursor = blank_cursor_;
    wc.lpszClassName = kCatcherClass;
    RegisterClassExW(&wc);

    catcher_hwnd_ = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED,
        kCatcherClass, L"",
        WS_POPUP,
        0, 0, 64, 64,
        nullptr, nullptr, hinst, nullptr);
    if (catcher_hwnd_) {
        SetLayeredWindowAttributes(catcher_hwnd_, 0, 1, LWA_ALPHA);
    }
}

void InputHook::DestroyCatcherWindow() {
    if (catcher_hwnd_) {
        DestroyWindow(catcher_hwnd_);
        catcher_hwnd_ = nullptr;
    }
    if (blank_cursor_) {
        DestroyCursor(blank_cursor_);
        blank_cursor_ = nullptr;
    }
}

bool InputHook::Start(HINSTANCE hinst, HookCallbacks callbacks) {
    Stop();
    cb_ = std::move(callbacks);
    s_instance_ = this;
    CreateCatcherWindow(hinst);

    mouse_hook_ = SetWindowsHookExW(WH_MOUSE_LL, MouseProc, hinst, 0);
    kbd_hook_ = SetWindowsHookExW(WH_KEYBOARD_LL, KeyboardProc, hinst, 0);
    return mouse_hook_ != nullptr && kbd_hook_ != nullptr;
}

void InputHook::Stop() {
    capturing_ = false;
    if (mouse_hook_) {
        UnhookWindowsHookEx(mouse_hook_);
        mouse_hook_ = nullptr;
    }
    if (kbd_hook_) {
        UnhookWindowsHookEx(kbd_hook_);
        kbd_hook_ = nullptr;
    }
    DestroyCatcherWindow();
    if (s_instance_ == this) {
        s_instance_ = nullptr;
    }
}

void InputHook::BeginCaptureCursor() {
    int cx = GetSystemMetrics(SM_CXSCREEN) / 2;
    int cy = GetSystemMetrics(SM_CYSCREEN) / 2;
    anchor_x_ = cx;
    anchor_y_ = cy;
    capturing_ = true;
    suppress_next_warp_ = true;

    if (catcher_hwnd_) {
        SetWindowPos(catcher_hwnd_, HWND_TOPMOST, cx - 32, cy - 32, 64, 64,
                     SWP_SHOWWINDOW | SWP_NOACTIVATE);
    }
    SetCursorPos(cx, cy);
}

void InputHook::EndCaptureCursor(const Point2D& restore_pos) {
    capturing_ = false;
    suppress_next_warp_ = false;
    if (catcher_hwnd_) {
        ShowWindow(catcher_hwnd_, SW_HIDE);
    }
    SetCursorPos(restore_pos.x, restore_pos.y);
}

LRESULT CALLBACK InputHook::MouseProc(int code, WPARAM wParam, LPARAM lParam) {
    if (code != HC_ACTION || !s_instance_) {
        return CallNextHookEx(nullptr, code, wParam, lParam);
    }
    InputHook* self = s_instance_;
    auto* ms = reinterpret_cast<MSLLHOOKSTRUCT*>(lParam);

    // Track injected events separately so remote-controlled PC can detect edge exit
    const bool is_injected = (ms->dwExtraInfo == kBkvmExtraInfo);
    if (is_injected) {
        if (wParam == WM_MOUSEMOVE && self->cb_.is_controlled_by_remote && self->cb_.is_controlled_by_remote()) {
            POINT cur{};
            GetCursorPos(&cur);
            ScreenRect vs = GetVirtualScreenRect();
            int32_t dx = ms->pt.x - cur.x;
            int32_t dy = ms->pt.y - cur.y;
            if (dx != 0 || dy != 0) {
                bool avoid = self->cb_.is_avoid_corners ? self->cb_.is_avoid_corners() : true;
                int dz = self->cb_.get_corner_deadzone ? self->cb_.get_corner_deadzone() : 48;
                EdgeCrossing ec = CheckEdgeCrossing(vs, cur.x, cur.y, dx, dy, avoid, dz);
                if (ec.edge != Edge::None && self->cb_.on_controlled_edge_exit) {
                    self->cb_.on_controlled_edge_exit(ec.edge, ec.norm_pos);
                }
            }
        }
        return CallNextHookEx(nullptr, code, wParam, lParam);
    }

    // Track local left button state for edge drag-and-drop detection
    if (wParam == WM_LBUTTONDOWN) self->left_btn_down_ = true;
    else if (wParam == WM_LBUTTONUP) self->left_btn_down_ = false;

    const bool controlling = self->capturing_.load() && self->cb_.is_controlling_remote && self->cb_.is_controlling_remote();

    if (controlling) {
        switch (wParam) {
            case WM_MOUSEMOVE: {
                if (self->suppress_next_warp_) {
                    self->suppress_next_warp_ = false;
                    return 1;
                }
                int32_t dx = ms->pt.x - self->anchor_x_;
                int32_t dy = ms->pt.y - self->anchor_y_;
                if (dx != 0 || dy != 0) {
                    if (self->cb_.on_remote_mouse_rel) {
                        self->cb_.on_remote_mouse_rel(dx, dy);
                    }
                }
                return 1; // Block local cursor movement so it stays anchored on blank cursor window
            }
            case WM_LBUTTONDOWN:
                if (self->cb_.on_remote_mouse_button) self->cb_.on_remote_mouse_button(MouseButtonKind::Left, true);
                return 1;
            case WM_LBUTTONUP:
                if (self->cb_.on_remote_mouse_button) self->cb_.on_remote_mouse_button(MouseButtonKind::Left, false);
                return 1;
            case WM_RBUTTONDOWN:
                if (self->cb_.on_remote_mouse_button) self->cb_.on_remote_mouse_button(MouseButtonKind::Right, true);
                return 1;
            case WM_RBUTTONUP:
                if (self->cb_.on_remote_mouse_button) self->cb_.on_remote_mouse_button(MouseButtonKind::Right, false);
                return 1;
            case WM_MBUTTONDOWN:
                if (self->cb_.on_remote_mouse_button) self->cb_.on_remote_mouse_button(MouseButtonKind::Middle, true);
                return 1;
            case WM_MBUTTONUP:
                if (self->cb_.on_remote_mouse_button) self->cb_.on_remote_mouse_button(MouseButtonKind::Middle, false);
                return 1;
            case WM_XBUTTONDOWN:
            case WM_XBUTTONUP: {
                bool down = (wParam == WM_XBUTTONDOWN);
                WORD xbtn = HIWORD(ms->mouseData);
                MouseButtonKind k = (xbtn == XBUTTON2) ? MouseButtonKind::X2 : MouseButtonKind::X1;
                if (self->cb_.on_remote_mouse_button) self->cb_.on_remote_mouse_button(k, down);
                return 1;
            }
            case WM_MOUSEWHEEL: {
                int32_t delta = static_cast<short>(HIWORD(ms->mouseData));
                if (self->cb_.on_remote_mouse_wheel) self->cb_.on_remote_mouse_wheel(delta, false);
                return 1;
            }
            case WM_MOUSEHWHEEL: {
                int32_t delta = static_cast<short>(HIWORD(ms->mouseData));
                if (self->cb_.on_remote_mouse_wheel) self->cb_.on_remote_mouse_wheel(delta, true);
                return 1;
            }
            default:
                return 1;
        }
    }

    // Local mode: detect edge crossing
    if (wParam == WM_MOUSEMOVE &&
        self->cb_.is_sharing_enabled && self->cb_.is_sharing_enabled() &&
        !(self->cb_.is_controlled_by_remote && self->cb_.is_controlled_by_remote())) {
        POINT cur{};
        GetCursorPos(&cur);
        ScreenRect vs = GetVirtualScreenRect();
        int32_t dx = ms->pt.x - cur.x;
        int32_t dy = ms->pt.y - cur.y;
        bool avoid = self->cb_.is_avoid_corners ? self->cb_.is_avoid_corners() : true;
        int dz = self->cb_.get_corner_deadzone ? self->cb_.get_corner_deadzone() : 48;

        EdgeCrossing ec = CheckEdgeCrossing(vs, cur.x, cur.y, dx, dy, avoid, dz);
        if (ec.edge != Edge::None && self->cb_.on_local_edge_cross) {
            if (self->cb_.on_local_edge_cross(ec.edge, ec.norm_pos, self->left_btn_down_)) {
                return 1;
            }
        }
    }

    return CallNextHookEx(nullptr, code, wParam, lParam);
}

LRESULT CALLBACK InputHook::KeyboardProc(int code, WPARAM wParam, LPARAM lParam) {
    if (code != HC_ACTION || !s_instance_) {
        return CallNextHookEx(nullptr, code, wParam, lParam);
    }
    InputHook* self = s_instance_;
    auto* kb = reinterpret_cast<KBDLLHOOKSTRUCT*>(lParam);
    if (kb->dwExtraInfo == kBkvmExtraInfo) {
        return CallNextHookEx(nullptr, code, wParam, lParam);
    }

    const bool controlling = self->capturing_.load() && self->cb_.is_controlling_remote && self->cb_.is_controlling_remote();
    if (!controlling) {
        return CallNextHookEx(nullptr, code, wParam, lParam);
    }

    const bool is_up = (wParam == WM_KEYUP || wParam == WM_SYSKEYUP);
    const bool is_ext = (kb->flags & LLKHF_EXTENDED) != 0;

    // Emergency escape hotkey: Ctrl + Alt + Home
    if (!is_up && kb->vkCode == VK_HOME &&
        (GetAsyncKeyState(VK_CONTROL) & 0x8000) &&
        (GetAsyncKeyState(VK_MENU) & 0x8000)) {
        if (self->cb_.on_emergency_escape) self->cb_.on_emergency_escape();
        return 1;
    }

    if (self->cb_.on_remote_key) {
        self->cb_.on_remote_key(
            static_cast<uint16_t>(kb->vkCode),
            static_cast<uint16_t>(kb->scanCode),
            is_up,
            is_ext);
    }
    return 1;
}

} // namespace win
} // namespace bkvm
