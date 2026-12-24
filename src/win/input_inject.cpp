#include "win/input_inject.h"

#include <algorithm>
#include <cstdlib>

namespace bkvm {
namespace win {

ScreenRect GetVirtualScreenRect() {
    ScreenRect r;
    r.left = GetSystemMetrics(SM_XVIRTUALSCREEN);
    r.top = GetSystemMetrics(SM_YVIRTUALSCREEN);
    r.width = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    r.height = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (r.width <= 0 || r.height <= 0) {
        r.left = 0;
        r.top = 0;
        r.width = GetSystemMetrics(SM_CXSCREEN);
        r.height = GetSystemMetrics(SM_CYSCREEN);
    }
    return r;
}

Point2D GetCursorPosPoint() {
    POINT pt{};
    GetCursorPos(&pt);
    return Point2D{pt.x, pt.y};
}

bool InjectMouseMoveRel(int32_t dx, int32_t dy) {
    if (dx == 0 && dy == 0) return true;
    INPUT in{};
    in.type = INPUT_MOUSE;
    in.mi.dx = dx;
    in.mi.dy = dy;
    in.mi.dwFlags = MOUSEEVENTF_MOVE;
    in.mi.dwExtraInfo = kBkvmExtraInfo;
    return SendInput(1, &in, sizeof(in)) == 1;
}

bool InjectMouseMoveAbs(int32_t x, int32_t y) {
    ScreenRect vs = GetVirtualScreenRect();
    int32_t nx = 0;
    int32_t ny = 0;
    if (vs.width > 1) {
        nx = static_cast<int32_t>(
            (static_cast<int64_t>(x - vs.left) * 65535 + (vs.width - 1) / 2) / (vs.width - 1));
    }
    if (vs.height > 1) {
        ny = static_cast<int32_t>(
            (static_cast<int64_t>(y - vs.top) * 65535 + (vs.height - 1) / 2) / (vs.height - 1));
    }
    nx = std::clamp(nx, 0, 65535);
    ny = std::clamp(ny, 0, 65535);

    INPUT in{};
    in.type = INPUT_MOUSE;
    in.mi.dx = nx;
    in.mi.dy = ny;
    in.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
    in.mi.dwExtraInfo = kBkvmExtraInfo;
    return SendInput(1, &in, sizeof(in)) == 1;
}

bool MoveCursorToPointSafe(int32_t x, int32_t y) {
    ScreenRect vs = GetVirtualScreenRect();
    if (vs.valid()) {
        x = std::clamp(x, vs.left, vs.right() - 1);
        y = std::clamp(y, vs.top, vs.bottom() - 1);
    }
    BOOL ok = SetCursorPos(x, y);
    POINT actual{};
    if (ok && GetCursorPos(&actual) &&
        std::abs(actual.x - x) <= 2 && std::abs(actual.y - y) <= 2) {
        return true;
    }
    InjectMouseMoveAbs(x, y);
    if (GetCursorPos(&actual) &&
        std::abs(actual.x - x) <= 4 && std::abs(actual.y - y) <= 4) {
        return true;
    }
    return ok != FALSE;
}

bool InjectMouseButton(MouseButtonKind button, bool is_down) {
    INPUT in{};
    in.type = INPUT_MOUSE;
    in.mi.dwExtraInfo = kBkvmExtraInfo;
    switch (button) {
        case MouseButtonKind::Left:
            in.mi.dwFlags = is_down ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP;
            break;
        case MouseButtonKind::Right:
            in.mi.dwFlags = is_down ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP;
            break;
        case MouseButtonKind::Middle:
            in.mi.dwFlags = is_down ? MOUSEEVENTF_MIDDLEDOWN : MOUSEEVENTF_MIDDLEUP;
            break;
        case MouseButtonKind::X1:
            in.mi.dwFlags = is_down ? MOUSEEVENTF_XDOWN : MOUSEEVENTF_XUP;
            in.mi.mouseData = XBUTTON1;
            break;
        case MouseButtonKind::X2:
            in.mi.dwFlags = is_down ? MOUSEEVENTF_XDOWN : MOUSEEVENTF_XUP;
            in.mi.mouseData = XBUTTON2;
            break;
        default:
            return false;
    }
    return SendInput(1, &in, sizeof(in)) == 1;
}

bool InjectMouseWheel(int32_t delta, bool horizontal) {
    INPUT in{};
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = horizontal ? MOUSEEVENTF_HWHEEL : MOUSEEVENTF_WHEEL;
    in.mi.mouseData = static_cast<DWORD>(delta);
    in.mi.dwExtraInfo = kBkvmExtraInfo;
    return SendInput(1, &in, sizeof(in)) == 1;
}

bool InjectKeyEvent(uint16_t vk, uint16_t scan, bool is_up, bool is_extended) {
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = vk;
    in.ki.wScan = scan ? scan : static_cast<WORD>(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC));
    in.ki.dwFlags = 0;
    if (is_extended) in.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
    if (is_up) in.ki.dwFlags |= KEYEVENTF_KEYUP;
    in.ki.dwExtraInfo = kBkvmExtraInfo;
    return SendInput(1, &in, sizeof(in)) == 1;
}

void ReleaseAllModifierKeys() {
    static const WORD kMods[] = {
        VK_LCONTROL, VK_RCONTROL,
        VK_LSHIFT, VK_RSHIFT,
        VK_LMENU, VK_RMENU,
        VK_LWIN, VK_RWIN
    };
    for (WORD vk : kMods) {
        if (GetAsyncKeyState(vk) & 0x8000) {
            bool ext = (vk == VK_RCONTROL || vk == VK_RMENU || vk == VK_LWIN || vk == VK_RWIN);
            InjectKeyEvent(vk, 0, true, ext);
        }
    }
}

void SendEscapeKey() {
    InjectKeyEvent(VK_ESCAPE, 1, false, false);
    InjectKeyEvent(VK_ESCAPE, 1, true, false);
}

} // namespace win
} // namespace bkvm
