#pragma once

#include "core/types.h"
#include <windows.h>

namespace bkvm {
namespace win {

constexpr ULONG_PTR kBkvmExtraInfo = 0x424B564Du;

ScreenRect GetVirtualScreenRect();
Point2D GetCursorPosPoint();

bool InjectMouseMoveRel(int32_t dx, int32_t dy);
bool InjectMouseMoveAbs(int32_t x, int32_t y);
bool MoveCursorToPointSafe(int32_t x, int32_t y);
bool InjectMouseButton(MouseButtonKind button, bool is_down);
bool InjectMouseWheel(int32_t delta, bool horizontal);
bool InjectKeyEvent(uint16_t vk, uint16_t scan, bool is_up, bool is_extended);
void ReleaseAllModifierKeys();
void SendEscapeKey();

} // namespace win
} // namespace bkvm
