#pragma once

#include <string>
#include <windows.h>

namespace bkvm {
namespace ui {

class TrayIcon {
public:
    TrayIcon() = default;
    ~TrayIcon();

    bool Create(HWND owner, HICON icon, UINT callback_msg, const std::string& tooltip_utf8);
    void Destroy();
    void UpdateTooltip(const std::string& tooltip_utf8);
    void ShowBalloon(const std::string& title_utf8, const std::string& text_utf8);
    void ShowContextMenu(bool sharing_enabled, bool is_admin);

private:
    HWND owner_ = nullptr;
    bool added_ = false;
    UINT callback_msg_ = 0;
};

} // namespace ui
} // namespace bkvm
