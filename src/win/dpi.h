#pragma once

#include <windows.h>

namespace bkvm {
namespace win {

void InitDpiAwareness();
UINT GetDpiForWindowSafe(HWND hwnd);
int ScaleByDpi(int px_at_96, UINT dpi);

} // namespace win
} // namespace bkvm
