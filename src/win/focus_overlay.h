#pragma once

#include "core/types.h"

#include <windows.h>

namespace bkvm {
namespace win {

// Win7/Win10/Win11 DWM-reliable topmost click-through edge highlight using
// 4 solid border bar windows (no LWA_COLORKEY glitches on Win11!).
class FocusOverlay {
public:
    FocusOverlay() = default;
    ~FocusOverlay();

    bool Create(HINSTANCE hinst);
    void Destroy();

    void Flash(const ScreenRect& screen, DWORD duration_ms = 1000);

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    void OnTimer();

    HWND bars_[4] = {}; // top, bottom, left, right
    UINT_PTR timer_id_ = 0;
    int fade_step_ = 0;
    static constexpr int kMaxFadeSteps = 20;
    static constexpr int kThickness = 8;
    static constexpr BYTE kInitialAlpha = 230;
};

} // namespace win
} // namespace bkvm
