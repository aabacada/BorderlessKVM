#pragma once

#include "core/types.h"

#include <windows.h>

namespace bkvm {
namespace win {

// Brief topmost click-through border glow when focus enters this PC.
class FocusOverlay {
public:
    FocusOverlay() = default;
    ~FocusOverlay();

    bool Create(HINSTANCE hinst);
    void Destroy();

    void Flash(const ScreenRect& screen, DWORD duration_ms = 320);

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    void OnTimer();
    void OnPaint();

    HWND hwnd_ = nullptr;
    UINT_PTR timer_id_ = 0;
    int fade_step_ = 0;
    static constexpr int kMaxFadeSteps = 8;
};

} // namespace win
} // namespace bkvm
