#pragma once

#include "core/types.h"

#include <atomic>
#include <functional>
#include <mutex>
#include <windows.h>

namespace bkvm {
namespace win {

struct HookCallbacks {
    // Called when local cursor attempts to cross a screen edge (in Local mode)
    // Return true if the event was consumed (switching to ControllingRemote).
    std::function<bool(Edge edge, double norm_pos, bool is_left_dragging)> on_local_edge_cross;

    // Called in ControllingRemote mode for raw relative mouse motion
    std::function<void(int32_t dx, int32_t dy)> on_remote_mouse_rel;
    std::function<void(MouseButtonKind btn, bool is_down)> on_remote_mouse_button;
    std::function<void(int32_t delta, bool horizontal)> on_remote_mouse_wheel;
    std::function<void(uint16_t vk, uint16_t scan, bool is_up, bool is_extended)> on_remote_key;

    // Emergency Ctrl+Alt+Home escape pressed while controlling remote
    std::function<void()> on_emergency_escape;

    // Global hotkeys (active when is_hotkeys_enabled returns true):
    // cmd: 1..4 = focus slot 0..3, 100 = lock all PCs (Ctrl+Alt+L), 101 = toggle pause (Ctrl+Alt+P)
    std::function<void(int cmd)> on_hotkey_action;

    // Called when local user presses Ctrl+V (or Shift+Insert) while NOT controlling remote.
    // Return true to swallow the paste key (e.g. when starting an on-demand remote file pull).
    std::function<bool()> on_local_paste_key;

    // Query current state
    std::function<bool()> is_sharing_enabled;
    std::function<bool()> is_hotkeys_enabled;
    std::function<bool()> is_avoid_corners;
    std::function<int()> get_corner_deadzone;
    std::function<bool()> is_controlling_remote;
    std::function<bool()> is_controlled_by_remote;
};

class InputHook {
public:
    InputHook() = default;
    ~InputHook();

    bool Start(HINSTANCE hinst, HookCallbacks callbacks);
    void Stop();

    // Thread-safe capture control: always executes on the hook owner thread via PostMessageW.
    void RequestBeginCapture();
    void RequestEndCapture(const Point2D& restore_pos);
    void RequestCancelCapture();

    // Direct owner-thread versions (prefer Request* when called cross-thread or from WH_MOUSE_LL).
    void BeginCaptureCursor();
    void EndCaptureCursor(const Point2D& restore_pos);
    void CancelCaptureCursor();
    void MarkLocalCooldown(DWORD ms = 200);

    bool IsRawInputRegistered() const { return raw_input_ok_.load(); }
    DWORD LastMouseHookError() const { return last_mouse_hook_error_.load(); }
    DWORD LastKbdHookError() const { return last_kbd_hook_error_.load(); }

private:
    static LRESULT CALLBACK MouseProc(int code, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK KeyboardProc(int code, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK CatcherWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK RawInputWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    void CreateCatcherWindow(HINSTANCE hinst);
    void DestroyCatcherWindow();
    void CreateRawInputWindow(HINSTANCE hinst);
    void DestroyRawInputWindow();
    void BeginCaptureImpl(uint64_t expected_gen, bool check_gen);
    void EndCaptureImpl(const Point2D& restore_pos, uint64_t expected_gen, bool check_gen);
    void CancelCaptureImpl(uint64_t expected_gen, bool check_gen);
    void HandleRawMouse(int32_t dx, int32_t dy);
    bool IsLeftButtonReallyDown();
    bool InCooldown() const;

    static InputHook* s_instance_;

    HHOOK mouse_hook_ = nullptr;
    HHOOK kbd_hook_ = nullptr;
    HWND catcher_hwnd_ = nullptr;
    std::atomic<HWND> raw_hwnd_{nullptr};
    HCURSOR blank_cursor_ = nullptr;
    HookCallbacks cb_;

    std::atomic<bool> capturing_{false};
    std::atomic<bool> capture_pending_{false};
    std::atomic<bool> anchor_set_ok_{false};
    std::atomic<uint64_t> capture_gen_{0};
    std::atomic<bool> raw_input_ok_{false};
    std::atomic<DWORD> cooldown_until_tick_{0};
    std::atomic<DWORD> capture_start_tick_{0};
    std::atomic<DWORD> last_mouse_hook_error_{0};
    std::atomic<DWORD> last_kbd_hook_error_{0};
    std::mutex pending_mutex_;
    Point2D pending_restore_pos_{};
    int32_t anchor_x_ = 0;
    int32_t anchor_y_ = 0;
    bool left_btn_down_ = false;
    bool suppress_next_warp_ = false;

    // Fallback consecutive edge-bump tracking for drivers that clamp ms->pt and drop WM_INPUT
    Edge last_bump_edge_ = Edge::None;
    DWORD last_bump_tick_ = 0;
    int bump_count_ = 0;
};

} // namespace win
} // namespace bkvm
