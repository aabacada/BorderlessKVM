#include "win/input_hook.h"
#include "core/layout.h"
#include "win/input_inject.h"

#include <cstdlib>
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
const wchar_t* kRawInputClass = L"BorderlessKVMRawInputWnd";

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

LRESULT CALLBACK InputHook::RawInputWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_INPUT && s_instance_) {
        UINT size = 0;
        if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER)) == 0 &&
            size > 0 && size <= 1024) {
            uint8_t buf[1024];
            if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT, buf, &size, sizeof(RAWINPUTHEADER)) == size) {
                auto* ri = reinterpret_cast<RAWINPUT*>(buf);
                if (ri->header.dwType == RIM_TYPEMOUSE) {
                    const RAWMOUSE& rm = ri->data.mouse;
                    if ((rm.usFlags & MOUSE_MOVE_ABSOLUTE) == 0 && (rm.lLastX != 0 || rm.lLastY != 0)) {
                        s_instance_->HandleRawMouse(rm.lLastX, rm.lLastY);
                    }
                }
            }
        }
        return 0;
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

void InputHook::CreateRawInputWindow(HINSTANCE hinst) {
    if (raw_hwnd_) return;
    raw_input_ok_ = false;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = RawInputWndProc;
    wc.hInstance = hinst;
    wc.lpszClassName = kRawInputClass;
    RegisterClassExW(&wc);

    // Use a hidden WS_POPUP tool window instead of HWND_MESSAGE for better Windows 7 WM_INPUT delivery.
    raw_hwnd_ = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kRawInputClass, L"",
        WS_POPUP,
        0, 0, 0, 0,
        nullptr, nullptr, hinst, nullptr);
    if (raw_hwnd_) {
        RAWINPUTDEVICE rid{};
        rid.usUsagePage = 0x01; // Generic Desktop
        rid.usUsage = 0x02;     // Mouse
        rid.dwFlags = RIDEV_INPUTSINK;
        rid.hwndTarget = raw_hwnd_;
        raw_input_ok_ = (RegisterRawInputDevices(&rid, 1, sizeof(rid)) != FALSE);
    }
}

void InputHook::DestroyRawInputWindow() {
    raw_input_ok_ = false;
    if (raw_hwnd_) {
        RAWINPUTDEVICE rid{};
        rid.usUsagePage = 0x01;
        rid.usUsage = 0x02;
        rid.dwFlags = RIDEV_REMOVE;
        rid.hwndTarget = nullptr;
        RegisterRawInputDevices(&rid, 1, sizeof(rid));
        DestroyWindow(raw_hwnd_);
        raw_hwnd_ = nullptr;
    }
}

bool InputHook::Start(HINSTANCE hinst, HookCallbacks callbacks) {
    Stop();
    cb_ = std::move(callbacks);
    s_instance_ = this;
    CreateCatcherWindow(hinst);
    CreateRawInputWindow(hinst);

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
    DestroyRawInputWindow();
    DestroyCatcherWindow();
    if (s_instance_ == this) {
        s_instance_ = nullptr;
    }
}

void InputHook::MarkLocalCooldown(DWORD ms) {
    cooldown_until_tick_.store(GetTickCount() + ms);
    last_bump_edge_ = Edge::None;
    bump_count_ = 0;
}

bool InputHook::InCooldown() const {
    DWORD until = cooldown_until_tick_.load();
    if (until == 0) return false;
    DWORD now = GetTickCount();
    return static_cast<LONG>(until - now) > 0;
}

void InputHook::BeginCaptureCursor() {
    int cx = GetSystemMetrics(SM_CXSCREEN) / 2;
    int cy = GetSystemMetrics(SM_CYSCREEN) / 2;
    anchor_x_ = cx;
    anchor_y_ = cy;
    last_bump_edge_ = Edge::None;
    bump_count_ = 0;
    capture_start_tick_.store(GetTickCount());
    suppress_next_warp_ = true;
    capturing_ = true;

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
    MarkLocalCooldown(150);
}

void InputHook::HandleRawMouse(int32_t dx, int32_t dy) {
    if (capturing_.load()) return;
    if (InCooldown()) return;
    if (!cb_.is_sharing_enabled || !cb_.is_sharing_enabled()) return;
    if (cb_.is_controlling_remote && cb_.is_controlling_remote()) return;
    if (cb_.is_controlled_by_remote && cb_.is_controlled_by_remote()) return;

    POINT cur{};
    GetCursorPos(&cur);
    ScreenRect vs = GetVirtualScreenRect();
    bool avoid = cb_.is_avoid_corners ? cb_.is_avoid_corners() : true;
    int dz = cb_.get_corner_deadzone ? cb_.get_corner_deadzone() : 48;

    EdgeCrossing ec = CheckEdgeCrossing(vs, cur.x, cur.y, dx, dy, avoid, dz);
    if (ec.edge != Edge::None && cb_.on_local_edge_cross) {
        if (cb_.on_local_edge_cross(ec.edge, ec.norm_pos, left_btn_down_)) {
            BeginCaptureCursor();
        }
    }
}

LRESULT CALLBACK InputHook::MouseProc(int code, WPARAM wParam, LPARAM lParam) {
    if (code != HC_ACTION || !s_instance_) {
        return CallNextHookEx(nullptr, code, wParam, lParam);
    }
    InputHook* self = s_instance_;
    auto* ms = reinterpret_cast<MSLLHOOKSTRUCT*>(lParam);

    // Ignore our own injected events (edge-exit is evaluated in unclamped MouseMoveRel handler)
    if (ms->dwExtraInfo == kBkvmExtraInfo) {
        return CallNextHookEx(nullptr, code, wParam, lParam);
    }

    // Track local left button state for edge drag-and-drop detection
    if (wParam == WM_LBUTTONDOWN) self->left_btn_down_ = true;
    else if (wParam == WM_LBUTTONUP) self->left_btn_down_ = false;

    const bool controlling = self->capturing_.load() && self->cb_.is_controlling_remote && self->cb_.is_controlling_remote();

    if (controlling) {
        switch (wParam) {
            case WM_MOUSEMOVE: {
                // 1) Ignore exact echo of SetCursorPos(anchor_x_, anchor_y_)
                if (ms->pt.x == self->anchor_x_ && ms->pt.y == self->anchor_y_) {
                    self->suppress_next_warp_ = false;
                    return 1;
                }
                int32_t dx = ms->pt.x - self->anchor_x_;
                int32_t dy = ms->pt.y - self->anchor_y_;
                // 2) Within the first 120ms after capture starts, drop stale pre-warp edge coordinates
                //    (which previously produced dx = ±width/2 and jumped the remote cursor to screen center!)
                DWORD elapsed = GetTickCount() - self->capture_start_tick_.load();
                if (elapsed < 120 && (std::abs(dx) > 160 || std::abs(dy) > 160)) {
                    self->suppress_next_warp_ = false;
                    return 1;
                }
                if (self->suppress_next_warp_) {
                    self->suppress_next_warp_ = false;
                    return 1;
                }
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

    // Local mode: detect edge crossing (skip during post-return cooldown)
    if (wParam == WM_MOUSEMOVE &&
        !self->InCooldown() &&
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

        // Consecutive edge-bump fallback for Win7 drivers that clamp ms->pt AND drop WM_INPUT
        if (ec.edge == Edge::None) {
            Edge wall = Edge::None;
            int32_t push_dx = 0, push_dy = 0;
            if (cur.x <= vs.left && ms->pt.x <= vs.left) {
                wall = Edge::Left; push_dx = -1;
            } else if (cur.x >= vs.right() - 1 && ms->pt.x >= vs.right() - 1) {
                wall = Edge::Right; push_dx = 1;
            } else if (cur.y <= vs.top && ms->pt.y <= vs.top) {
                wall = Edge::Top; push_dy = -1;
            } else if (cur.y >= vs.bottom() - 1 && ms->pt.y >= vs.bottom() - 1) {
                wall = Edge::Bottom; push_dy = 1;
            }
            if (wall != Edge::None) {
                DWORD now = GetTickCount();
                if (wall == self->last_bump_edge_ && (now - self->last_bump_tick_) <= 180) {
                    self->bump_count_ += 1;
                } else {
                    self->last_bump_edge_ = wall;
                    self->bump_count_ = 1;
                }
                self->last_bump_tick_ = now;
                if (self->bump_count_ >= 3) {
                    ec = CheckEdgeCrossing(vs, cur.x, cur.y, push_dx, push_dy, avoid, dz);
                    self->bump_count_ = 0;
                }
            } else {
                self->last_bump_edge_ = Edge::None;
                self->bump_count_ = 0;
            }
        } else {
            self->last_bump_edge_ = Edge::None;
            self->bump_count_ = 0;
        }

        if (ec.edge != Edge::None && self->cb_.on_local_edge_cross) {
            if (self->cb_.on_local_edge_cross(ec.edge, ec.norm_pos, self->left_btn_down_)) {
                self->BeginCaptureCursor();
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

    const bool is_up = (wParam == WM_KEYUP || wParam == WM_SYSKEYUP);
    const bool is_ext = (kb->flags & LLKHF_EXTENDED) != 0;
    const bool ctrl_down = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool alt_down = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
    const bool shift_down = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    const bool controlling = self->capturing_.load() && self->cb_.is_controlling_remote && self->cb_.is_controlling_remote();

    // Emergency escape hotkey: Ctrl + Alt + Home
    if (!is_up && ctrl_down && alt_down && kb->vkCode == VK_HOME && controlling) {
        if (self->cb_.on_emergency_escape) self->cb_.on_emergency_escape();
        return 1;
    }

    // Global hotkeys (active in both Local and ControllingRemote modes when enabled)
    if (!is_up && ctrl_down && alt_down &&
        self->cb_.is_hotkeys_enabled && self->cb_.is_hotkeys_enabled() &&
        self->cb_.on_hotkey_action) {
        int cmd = 0;
        if (kb->vkCode >= '1' && kb->vkCode <= '4') {
            cmd = static_cast<int>(kb->vkCode - '0'); // 1..4
        } else if (kb->vkCode == 'L') {
            cmd = 100; // Lock all PCs
        } else if (kb->vkCode == 'P') {
            cmd = 101; // Pause/Resume sharing
        }
        if (cmd != 0) {
            self->cb_.on_hotkey_action(cmd);
            return 1;
        }
    }

    // On-demand remote file paste intercept in Local mode: Ctrl+V or Shift+Insert
    if (!controlling && !is_up && self->cb_.on_local_paste_key) {
        bool is_paste = (ctrl_down && !alt_down && !shift_down && kb->vkCode == 'V') ||
                        (shift_down && !ctrl_down && !alt_down && kb->vkCode == VK_INSERT);
        if (is_paste && self->cb_.on_local_paste_key()) {
            return 1;
        }
    }

    if (!controlling) {
        return CallNextHookEx(nullptr, code, wParam, lParam);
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
