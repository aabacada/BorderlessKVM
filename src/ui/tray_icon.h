#pragma once

#include <string>
#include <windows.h>

namespace bkvm {
namespace ui {

enum class TrayState {
    Normal = 0,             // Local active (Blue)
    ControllingRemote = 1,  // Controlling remote PC (Cyan)
    ControlledByRemote = 2, // Controlled by remote PC (Green)
    Paused = 3,             // Sharing paused (Gray)
};

class TrayIcon {
public:
    TrayIcon() = default;
    ~TrayIcon();

    bool Create(HWND owner, HICON fallback_icon, UINT callback_msg, const std::string& tooltip_utf8);
    void Destroy();
    void SetState(TrayState state);
    void UpdateTooltip(const std::string& tooltip_utf8);
    void ShowBalloon(const std::string& title_utf8, const std::string& text_utf8);
    void ShowContextMenu(bool sharing_enabled, bool is_admin);

private:
    HICON CreateStatusIcon(COLORREF fill_color);
    void DestroyStatusIcons();

    HWND owner_ = nullptr;
    bool added_ = false;
    UINT callback_msg_ = 0;
    TrayState state_ = TrayState::Normal;
    HICON fallback_icon_ = nullptr;
    HICON state_icons_[4] = {};
};

} // namespace ui
} // namespace bkvm
