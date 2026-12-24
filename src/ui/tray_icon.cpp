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

bool TrayIcon::Create(HWND owner, HICON logo_icon, UINT callback_msg, const std::string& tooltip_utf8) {
    owner_ = owner;
    logo_icon_ = logo_icon;
    callback_msg_ = callback_msg;

    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = owner;
    nid.uID = 1;
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid.uCallbackMessage = callback_msg;
    nid.hIcon = logo_icon_;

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
}

void TrayIcon::SetState(TrayState state) {
    state_ = state;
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
