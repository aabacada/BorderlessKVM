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

constexpr UINT WM_BKVM_HOOK_BEGIN = WM_APP + 50;
constexpr UINT WM_BKVM_HOOK_END = WM_APP + 51;
constexpr UINT WM_BKVM_HOOK_CANCEL = WM_APP + 52;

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
    if (s_instance_) {
        if (msg == WM_INPUT) {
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
            // Per Win32 docs, DefWindowProc must be called for WM_INPUT cleanup.
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }
        if (msg == WM_BKVM_HOOK_BEGIN) {
            uint64_t gen = static_cast<uint64_t>(static_cast<uint32_t>(wParam)) |
                           (static_cast<uint64_t>(static_cast<uint32_t>(lParam)) << 32);
            s_instance_->BeginCaptureImpl(gen, true);
            return 0;
        }
        if (msg == WM_BKVM_HOOK_END) {
            uint64_t gen = static_cast<uint64_t>(static_cast<uint32_t>(wParam)) |
                           (static_cast<uint64_t>(static_cast<uint32_t>(lParam)) << 32);
            Point2D pos{};
            {
                std::lock_guard<std::mutex> lk(s_instance_->pending_mutex_);
                pos = s_instance_->pending_restore_pos_;
            }
            s_instance_->EndCaptureImpl(pos, gen, true);
            return 0;
        }
        if (msg == WM_BKVM_HOOK_CANCEL) {
            uint64_t gen = static_cast<uint64_t>(static_cast<uint32_t>(wParam)) |
                           (static_cast<uint64_t>(static_cast<uint32_t>(lParam)) << 32);
            s_instance_->CancelCaptureImpl(gen, true);
            return 0;
        }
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
    if (raw_hwnd_.load()) return;
    raw_input_ok_ = false;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = RawInputWndProc;
    wc.hInstance = hinst;
    wc.lpszClassName = kRawInputClass;
    RegisterClassExW(&wc);

    // Use a hidden WS_POPUP tool window instead of HWND_MESSAGE for better Windows 7 WM_INPUT delivery.
    HWND rw = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kRawInputClass, L"",
        WS_POPUP,
        0, 0, 0, 0,
        nullptr, nullptr, hinst, nullptr);
    raw_hwnd_.store(rw);
    if (rw) {
        RAWINPUTDEVICE rid{};
        rid.usUsagePage = 0x01; // Generic Desktop
        rid.usUsage = 0x02;     // Mouse
        rid.dwFlags = RIDEV_INPUTSINK;
        rid.hwndTarget = rw;
        raw_input_ok_ = (RegisterRawInputDevices(&rid, 1, sizeof(rid)) != FALSE);
    }
}

void InputHook::DestroyRawInputWindow() {
    raw_input_ok_ = false;
    HWND rw = raw_hwnd_.exchange(nullptr);
    if (rw) {
        RAWINPUTDEVICE rid{};
        rid.usUsagePage = 0x01;
        rid.usUsage = 0x02;
        rid.dwFlags = RIDEV_REMOVE;
        rid.hwndTarget = nullptr;
        RegisterRawInputDevices(&rid, 1, sizeof(rid));
        DestroyWindow(rw);
    }
}

bool InputHook::Start(HINSTANCE hinst, HookCallbacks callbacks) {
    Stop();
    cb_ = std::move(callbacks);
    last_mouse_hook_error_ = 0;
    last_kbd_hook_error_ = 0;
    s_instance_ = this;
    CreateCatcherWindow(hinst);
    CreateRawInputWindow(hinst);

    mouse_hook_ = SetWindowsHookExW(WH_MOUSE_LL, MouseProc, hinst, 0);
    if (!mouse_hook_) last_mouse_hook_error_ = GetLastError();
    kbd_hook_ = SetWindowsHookExW(WH_KEYBOARD_LL, KeyboardProc, hinst, 0);
    if (!kbd_hook_) last_kbd_hook_error_ = GetLastError();
    return mouse_hook_ != nullptr && kbd_hook_ != nullptr;
}

void InputHook::Stop() {
    capturing_ = false;
    capture_pending_ = false;
    anchor_set_ok_ = false;
    capture_gen_.fetch_add(1);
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

void InputHook::RequestBeginCapture() {
    uint64_t gen = capture_gen_.fetch_add(1) + 1;
    last_bump_edge_ = Edge::None;
    bump_count_ = 0;
    capture_start_tick_.store(GetTickCount());
    capture_pending_ = true;
    anchor_set_ok_ = false;
    capturing_ = true;

    HWND rw = raw_hwnd_.load();
    if (!rw || !PostMessageW(rw, WM_BKVM_HOOK_BEGIN,
                             static_cast<WPARAM>(gen & 0xFFFFFFFFull),
                             static_cast<LPARAM>((gen >> 32) & 0xFFFFFFFFull))) {
        capture_pending_ = false;
        capturing_ = false;
    }
}

void InputHook::RequestEndCapture(const Point2D& restore_pos) {
    uint64_t gen = capture_gen_.fetch_add(1) + 1;
    {
        std::lock_guard<std::mutex> lk(pending_mutex_);
        pending_restore_pos_ = restore_pos;
    }
    capture_pending_ = false;
    anchor_set_ok_ = false;
    capturing_ = false;
    MarkLocalCooldown(200);

    HWND rw = raw_hwnd_.load();
    if (rw) {
        PostMessageW(rw, WM_BKVM_HOOK_END,
                     static_cast<WPARAM>(gen & 0xFFFFFFFFull),
                     static_cast<LPARAM>((gen >> 32) & 0xFFFFFFFFull));
    }
}

void InputHook::RequestCancelCapture() {
    uint64_t gen = capture_gen_.fetch_add(1) + 1;
    capture_pending_ = false;
    anchor_set_ok_ = false;
    capturing_ = false;
    last_bump_edge_ = Edge::None;
    bump_count_ = 0;

    HWND rw = raw_hwnd_.load();
    if (rw) {
        PostMessageW(rw, WM_BKVM_HOOK_CANCEL,
                     static_cast<WPARAM>(gen & 0xFFFFFFFFull),
                     static_cast<LPARAM>((gen >> 32) & 0xFFFFFFFFull));
    }
}

void InputHook::BeginCaptureCursor() {
    uint64_t gen = capture_gen_.fetch_add(1) + 1;
    BeginCaptureImpl(gen, false);
}

void InputHook::EndCaptureCursor(const Point2D& restore_pos) {
    uint64_t gen = capture_gen_.fetch_add(1) + 1;
    EndCaptureImpl(restore_pos, gen, false);
}

void InputHook::CancelCaptureCursor() {
    uint64_t gen = capture_gen_.fetch_add(1) + 1;
    CancelCaptureImpl(gen, false);
}

void InputHook::BeginCaptureImpl(uint64_t expected_gen, bool check_gen) {
    if (check_gen && expected_gen != capture_gen_.load()) return;
    if (cb_.is_controlling_remote && !cb_.is_controlling_remote()) {
        capturing_ = false;
        capture_pending_ = false;
        anchor_set_ok_ = false;
        if (catcher_hwnd_) ShowWindow(catcher_hwnd_, SW_HIDE);
        return;
    }

    int cx = GetSystemMetrics(SM_CXSCREEN) / 2;
    int cy = GetSystemMetrics(SM_CYSCREEN) / 2;
    ScreenRect vs = GetVirtualScreenRect();

    BOOL moved = SetCursorPos(cx, cy);
    POINT actual{};
    bool got_pos = (GetCursorPos(&actual) != FALSE);
    if (!got_pos) {
        actual.x = cx;
        actual.y = cy;
    }

    anchor_x_ = actual.x;
    anchor_y_ = actual.y;
    bool inside_safe = vs.valid() &&
        actual.x >= vs.left + 10 && actual.x <= vs.right() - 11 &&
        actual.y >= vs.top + 10 && actual.y <= vs.bottom() - 11;
    anchor_set_ok_.store(moved != FALSE && inside_safe);

    last_bump_edge_ = Edge::None;
    bump_count_ = 0;
    capture_start_tick_.store(GetTickCount());
    suppress_next_warp_ = true;
    capturing_ = true;

    if (catcher_hwnd_) {
        SetWindowPos(catcher_hwnd_, HWND_TOPMOST,
                     anchor_x_ - 32, anchor_y_ - 32, 64, 64,
                     SWP_SHOWWINDOW | SWP_NOACTIVATE);
    }
    capture_pending_ = false;
}

void InputHook::EndCaptureImpl(const Point2D& restore_pos, uint64_t expected_gen, bool check_gen) {
    if (check_gen && expected_gen != capture_gen_.load()) return;
    if (cb_.is_controlling_remote && cb_.is_controlling_remote()) return;

    capturing_ = false;
    capture_pending_ = false;
    anchor_set_ok_ = false;
    suppress_next_warp_ = false;
    if (catcher_hwnd_) {
        ShowWindow(catcher_hwnd_, SW_HIDE);
    }
    MoveCursorToPointSafe(restore_pos.x, restore_pos.y);
    MarkLocalCooldown(200);
}

void InputHook::CancelCaptureImpl(uint64_t expected_gen, bool check_gen) {
    if (check_gen && expected_gen != capture_gen_.load()) return;
    if (cb_.is_controlling_remote && cb_.is_controlling_remote()) return;

    capturing_ = false;
    capture_pending_ = false;
    anchor_set_ok_ = false;
    suppress_next_warp_ = false;
    if (catcher_hwnd_) {
        ShowWindow(catcher_hwnd_, SW_HIDE);
    }
    last_bump_edge_ = Edge::None;
    bump_count_ = 0;
}

void InputHook::NotifyRemoteFocusEntered() {
    DWORD now = GetTickCount();
    remote_enter_tick_.store(now);
    last_remote_inject_tick_.store(now);
    reclaim_motion_accum_.store(0);
}

void InputHook::NotifyRemoteInputActivity() {
    last_remote_inject_tick_.store(GetTickCount());
    reclaim_motion_accum_.store(0);
}

void InputHook::HandleRawMouse(int32_t dx, int32_t dy) {
    if (capturing_.load()) {
        // Self-heal if focus state left ControllingRemote without ending capture.
        if (cb_.is_controlling_remote && !cb_.is_controlling_remote()) {
            CancelCaptureImpl(capture_gen_.load(), false);
            return;
        }
        // Fallback: if SetCursorPos was blocked (e.g., UIPI/ClipCursor on Win7),
        // forward raw WM_INPUT relative deltas directly while MouseProc blocks local motion.
        if (!capture_pending_.load() && !anchor_set_ok_.load()) {
            if (cb_.on_remote_mouse_rel) {
                cb_.on_remote_mouse_rel(dx, dy);
            }
        }
        return;
    }

    if (InCooldown()) return;
    if (!cb_.is_sharing_enabled || !cb_.is_sharing_enabled()) return;
    if (cb_.is_controlling_remote && cb_.is_controlling_remote()) return;
    if (cb_.is_controlled_by_remote && cb_.is_controlled_by_remote()) {
        if ((GetTickCount() - remote_enter_tick_.load()) < 150) {
            return;
        }
    }

    POINT cur{};
    if (!GetCursorPos(&cur)) return;
    ScreenRect vs = GetVirtualScreenRect();

    EdgeCrossing ec = CheckEdgeCrossing(vs, cur.x, cur.y, dx, dy);
    if (ec.edge != Edge::None && cb_.on_local_edge_cross) {
        if (cb_.on_local_edge_cross(ec.edge, ec.norm_pos)) {
            RequestBeginCapture();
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

    const bool is_controlling = self->cb_.is_controlling_remote && self->cb_.is_controlling_remote();
    if (self->capturing_.load() && !is_controlling) {
        // Self-heal stale capture without blocking inside WH_MOUSE_LL.
        self->RequestCancelCapture();
    }

    const bool controlling = self->capturing_.load() && is_controlling;

    if (controlling) {
        switch (wParam) {
            case WM_MOUSEMOVE: {
                if (self->capture_pending_.load()) {
                    return 1;
                }
                if (!self->anchor_set_ok_.load()) {
                    // Raw Input fallback handles relative motion when SetCursorPos cannot anchor.
                    return 1;
                }
                // 1) Ignore exact echo of SetCursorPos(anchor_x_, anchor_y_)
                if (ms->pt.x == self->anchor_x_ && ms->pt.y == self->anchor_y_) {
                    self->suppress_next_warp_ = false;
                    return 1;
                }
                int32_t dx = ms->pt.x - self->anchor_x_;
                int32_t dy = ms->pt.y - self->anchor_y_;
                // 2) Within the first 150ms after capture starts, drop stale pre-warp edge coordinates
                //    (which previously produced dx = +-width/2 and jumped the remote cursor to screen center!)
                DWORD elapsed = GetTickCount() - self->capture_start_tick_.load();
                if (elapsed < 150 && (std::abs(dx) > 160 || std::abs(dy) > 160)) {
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

    const bool is_controlled = self->cb_.is_controlled_by_remote && self->cb_.is_controlled_by_remote();
    if (is_controlled) {
        DWORD now = GetTickCount();
        bool past_enter = (now - self->remote_enter_tick_.load()) >= 200;
        bool remote_idle = (now - self->last_remote_inject_tick_.load()) >= 250;
        if (past_enter && remote_idle &&
            (wParam == WM_LBUTTONDOWN || wParam == WM_RBUTTONDOWN || wParam == WM_MBUTTONDOWN)) {
            self->reclaim_motion_accum_.store(0);
            if (self->cb_.on_local_reclaim_from_remote) {
                self->cb_.on_local_reclaim_from_remote();
            }
        }
    }

    // Local (or physically-reclaiming) mode: detect edge crossing (skip during post-return cooldown)
    if (wParam == WM_MOUSEMOVE &&
        !self->InCooldown() &&
        self->cb_.is_sharing_enabled && self->cb_.is_sharing_enabled()) {
        POINT cur{};
        if (!GetCursorPos(&cur)) {
            return CallNextHookEx(nullptr, code, wParam, lParam);
        }
        ScreenRect vs = GetVirtualScreenRect();
        int32_t dx = ms->pt.x - cur.x;
        int32_t dy = ms->pt.y - cur.y;

        if (is_controlled) {
            DWORD now = GetTickCount();
            if ((now - self->remote_enter_tick_.load()) < 150) {
                return CallNextHookEx(nullptr, code, wParam, lParam);
            }
            if ((now - self->last_remote_inject_tick_.load()) >= 250) {
                int32_t mag = std::abs(dx) + std::abs(dy);
                if (mag > 0 && self->reclaim_motion_accum_.fetch_add(mag) + mag >= 60) {
                    self->reclaim_motion_accum_.store(0);
                    if (self->cb_.on_local_reclaim_from_remote) {
                        self->cb_.on_local_reclaim_from_remote();
                    }
                }
            }
        }

        EdgeCrossing ec = CheckEdgeCrossing(vs, cur.x, cur.y, dx, dy);

        // Consecutive edge-bump fallback for Win7/Win11 drivers that clamp ms->pt AND drop/delay WM_INPUT.
        // Allow slight diagonal motion (<= 16px) so natural angled edge pushes cross reliably.
        if (ec.edge == Edge::None) {
            Edge wall = Edge::None;
            int32_t push_dx = 0, push_dy = 0;
            if (cur.x <= vs.left && ms->pt.x <= vs.left && std::abs(dy) <= 16) {
                wall = Edge::Left; push_dx = -1;
            } else if (cur.x >= vs.right() - 1 && ms->pt.x >= vs.right() - 1 && std::abs(dy) <= 16) {
                wall = Edge::Right; push_dx = 1;
            } else if (cur.y <= vs.top && ms->pt.y <= vs.top && std::abs(dx) <= 16) {
                wall = Edge::Top; push_dy = -1;
            } else if (cur.y >= vs.bottom() - 1 && ms->pt.y >= vs.bottom() - 1 && std::abs(dx) <= 16) {
                wall = Edge::Bottom; push_dy = 1;
            }
            if (wall != Edge::None) {
                DWORD now = GetTickCount();
                if (wall == self->last_bump_edge_ && (now - self->last_bump_tick_) <= 300) {
                    self->bump_count_ += 1;
                } else {
                    self->last_bump_edge_ = wall;
                    self->bump_count_ = 1;
                }
                self->last_bump_tick_ = now;
                if (self->bump_count_ >= 2) {
                    ec = CheckEdgeCrossing(vs, cur.x, cur.y, push_dx, push_dy);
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
            if (self->cb_.on_local_edge_cross(ec.edge, ec.norm_pos)) {
                self->RequestBeginCapture();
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
