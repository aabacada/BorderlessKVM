#pragma once

#include "core/types.h"

#include <atomic>
#include <functional>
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

    // Called when currently ControlledByRemote and injected cursor pushes past screen edge
    std::function<void(Edge exit_edge, double norm_pos)> on_controlled_edge_exit;

    // Query current state
    std::function<bool()> is_sharing_enabled;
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

    // Show/hide transparent catcher window that hides the local cursor while controlling remote
    void BeginCaptureCursor();
    void EndCaptureCursor(const Point2D& restore_pos);

private:
    static LRESULT CALLBACK MouseProc(int code, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK KeyboardProc(int code, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK CatcherWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    void CreateCatcherWindow(HINSTANCE hinst);
    void DestroyCatcherWindow();

    static InputHook* s_instance_;

    HHOOK mouse_hook_ = nullptr;
    HHOOK kbd_hook_ = nullptr;
    HWND catcher_hwnd_ = nullptr;
    HCURSOR blank_cursor_ = nullptr;
    HookCallbacks cb_;

    std::atomic<bool> capturing_{false};
    int32_t anchor_x_ = 0;
    int32_t anchor_y_ = 0;
    bool left_btn_down_ = false;
    bool suppress_next_warp_ = false;
};

} // namespace win
} // namespace bkvm
