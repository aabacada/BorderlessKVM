#pragma once

#include "core/types.h"

#include <functional>
#include <string>
#include <windows.h>

namespace bkvm {
namespace ui {

class ProgressPopup {
public:
    using CancelFn = std::function<void(uint64_t transfer_id, bool is_sending)>;

    bool Create(HINSTANCE hinst, HFONT font);
    void Destroy();
    void SetCancelCallback(CancelFn fn) { on_cancel_ = std::move(fn); }
    void UpdateProgress(const FileTransferProgress& p);
    void Hide();

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    void PositionBottomRight();

    HWND hwnd_ = nullptr;
    HWND lbl_title_ = nullptr;
    HWND lbl_file_ = nullptr;
    HWND lbl_stat_ = nullptr;
    HWND prog_bar_ = nullptr;
    HWND btn_cancel_ = nullptr;
    HWND btn_open_ = nullptr;
    HWND btn_close_ = nullptr;
    HFONT font_ = nullptr;

    uint64_t current_tid_ = 0;
    bool current_sending_ = false;
    std::string target_dir_;
    CancelFn on_cancel_;
};

} // namespace ui
} // namespace bkvm
