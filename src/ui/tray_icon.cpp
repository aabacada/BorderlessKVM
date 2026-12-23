#include "ui/tray_icon.h"
#include "ui/resource.h"
#include "ui/strings_zh_cn.h"
#include "win/utf8_util.h"

#include <shellapi.h>

namespace bkvm {
namespace ui {

TrayIcon::~TrayIcon() {
    Destroy();
}

HICON TrayIcon::CreateStatusIcon(COLORREF fill_color) {
    const int sz = 16;
    BITMAPV5HEADER bi{};
    bi.bV5Size = sizeof(bi);
    bi.bV5Width = sz;
    bi.bV5Height = -sz; // top-down
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask   = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask  = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;

    void* bits = nullptr;
    HDC hdc = GetDC(nullptr);
    HBITMAP color_bmp = CreateDIBSection(hdc, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, hdc);
    if (!color_bmp || !bits) {
        if (color_bmp) DeleteObject(color_bmp);
        return nullptr;
    }

    auto* px = static_cast<DWORD*>(bits);
    DWORD r = GetRValue(fill_color);
    DWORD g = GetGValue(fill_color);
    DWORD b = GetBValue(fill_color);
    DWORD main_argb = 0xFF000000u | (r << 16) | (g << 8) | b;
    DWORD border_argb = 0xFFFFFFFFu;

    for (int y = 0; y < sz; ++y) {
        for (int x = 0; x < sz; ++x) {
            double dx = (x + 0.5) - sz * 0.5;
            double dy = (y + 0.5) - sz * 0.5;
            double dist2 = dx * dx + dy * dy;
            if (dist2 <= 5.8 * 5.8) {
                px[y * sz + x] = main_argb;
            } else if (dist2 <= 7.2 * 7.2) {
                px[y * sz + x] = border_argb;
            } else {
                px[y * sz + x] = 0x00000000u;
            }
        }
    }

    HBITMAP mask_bmp = CreateBitmap(sz, sz, 1, 1, nullptr);
    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.hbmColor = color_bmp;
    ii.hbmMask = mask_bmp;
    HICON icon = CreateIconIndirect(&ii);

    DeleteObject(color_bmp);
    DeleteObject(mask_bmp);
    return icon;
}

void TrayIcon::DestroyStatusIcons() {
    for (int i = 0; i < 4; ++i) {
        if (state_icons_[i]) {
            DestroyIcon(state_icons_[i]);
            state_icons_[i] = nullptr;
        }
    }
}

bool TrayIcon::Create(HWND owner, HICON fallback_icon, UINT callback_msg, const std::string& tooltip_utf8) {
    owner_ = owner;
    fallback_icon_ = fallback_icon;
    callback_msg_ = callback_msg;
    DestroyStatusIcons();

    state_icons_[0] = CreateStatusIcon(RGB(0, 120, 212));   // Normal / Local: Blue
    state_icons_[1] = CreateStatusIcon(RGB(6, 182, 212));   // ControllingRemote: Cyan
    state_icons_[2] = CreateStatusIcon(RGB(34, 197, 94));   // ControlledByRemote: Green
    state_icons_[3] = CreateStatusIcon(RGB(148, 163, 184)); // Paused: Gray

    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = owner;
    nid.uID = 1;
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid.uCallbackMessage = callback_msg;
    nid.hIcon = state_icons_[0] ? state_icons_[0] : fallback_icon_;

    std::wstring tip = win::Utf8ToWide(tooltip_utf8);
    wcsncpy(nid.szTip, tip.c_str(), ARRAYSIZE(nid.szTip) - 1);

    added_ = Shell_NotifyIconW(NIM_ADD, &nid) != FALSE;
    state_ = TrayState::Normal;
    return added_;
}

void TrayIcon::Destroy() {
    if (added_) {
        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = owner_;
        nid.uID = 1;
        Shell_NotifyIconW(NIM_DELETE, &nid);
        added_ = false;
    }
    DestroyStatusIcons();
}

void TrayIcon::SetState(TrayState state) {
    if (!added_ || state_ == state) return;
    state_ = state;
    int idx = static_cast<int>(state);
    HICON h = (idx >= 0 && idx < 4 && state_icons_[idx]) ? state_icons_[idx] : fallback_icon_;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = owner_;
    nid.uID = 1;
    nid.uFlags = NIF_ICON;
    nid.hIcon = h;
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void TrayIcon::UpdateTooltip(const std::string& tooltip_utf8) {
    if (!added_) return;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = owner_;
    nid.uID = 1;
    nid.uFlags = NIF_TIP;
    std::wstring tip = win::Utf8ToWide(tooltip_utf8);
    wcsncpy(nid.szTip, tip.c_str(), ARRAYSIZE(nid.szTip) - 1);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void TrayIcon::ShowBalloon(const std::string& title_utf8, const std::string& text_utf8) {
    if (!added_) return;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = owner_;
    nid.uID = 1;
    nid.uFlags = NIF_INFO;
    nid.dwInfoFlags = NIIF_INFO;
    std::wstring t = win::Utf8ToWide(title_utf8);
    std::wstring b = win::Utf8ToWide(text_utf8);
    wcsncpy(nid.szInfoTitle, t.c_str(), ARRAYSIZE(nid.szInfoTitle) - 1);
    wcsncpy(nid.szInfo, b.c_str(), ARRAYSIZE(nid.szInfo) - 1);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void TrayIcon::ShowContextMenu(bool sharing_enabled, bool is_admin) {
    if (!owner_) return;
    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    AppendMenuW(menu, MF_STRING, IDM_TRAY_OPEN, win::Utf8ToWide(str::kTrayOpen).c_str());
    SetMenuDefaultItem(menu, IDM_TRAY_OPEN, FALSE);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, IDM_TRAY_TOGGLE,
                win::Utf8ToWide(sharing_enabled ? str::kTrayPause : str::kTrayResume).c_str());
    AppendMenuW(menu, MF_STRING, IDM_TRAY_LOCK_ALL, win::Utf8ToWide(str::kTrayLockAll).c_str());
    AppendMenuW(menu, MF_STRING, IDM_TRAY_PASTE_REMOTE, win::Utf8ToWide(str::kTrayPasteRemote).c_str());
    AppendMenuW(menu, MF_STRING, IDM_TRAY_RECONNECT, win::Utf8ToWide(str::kTrayReconnect).c_str());
    AppendMenuW(menu, MF_STRING, IDM_TRAY_OPEN_RECV, win::Utf8ToWide(str::kTrayOpenRecv).c_str());
    AppendMenuW(menu, MF_STRING | (is_admin ? MF_GRAYED | MF_CHECKED : 0),
                IDM_TRAY_RUN_ADMIN, win::Utf8ToWide(str::kTrayRunAdmin).c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, IDM_TRAY_EXIT, win::Utf8ToWide(str::kTrayExit).c_str());

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(owner_);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN | TPM_LEFTALIGN, pt.x, pt.y, 0, owner_, nullptr);
    PostMessageW(owner_, WM_NULL, 0, 0);
    DestroyMenu(menu);
}

} // namespace ui
} // namespace bkvm
