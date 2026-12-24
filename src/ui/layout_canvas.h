#pragma once

#include "core/types.h"

#include <functional>
#include <string>
#include <vector>
#include <windows.h>

namespace bkvm {
namespace ui {

class LayoutCanvas {
public:
    using ReorderFn = std::function<void(size_t from_idx, size_t to_idx)>;
    using ContextActionFn = std::function<void(uint64_t machine_id, const std::string& name, bool online)>;

    bool Create(HWND parent, HINSTANCE hinst, int x, int y, int w, int h, HFONT font);
    HWND Handle() const { return hwnd_; }
    void SetFont(HFONT font);
    void SetBounds(int x, int y, int w, int h);
    void SetData(LayoutMode mode, uint64_t local_id, const std::vector<MachineInfo>& slots, uint64_t active_id);
    void SetReorderCallback(ReorderFn fn) { on_reorder_ = std::move(fn); }
    void SetRemovePeerCallback(ContextActionFn fn) { on_remove_peer_ = std::move(fn); }

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    void Paint(HDC hdc);
    RECT GetSlotRect(size_t idx, int cw, int ch) const;
    int HitTestSlot(int mx, int my) const;

    HWND hwnd_ = nullptr;
    HFONT font_ = nullptr;
    LayoutMode mode_ = LayoutMode::Row1x4;
    uint64_t local_id_ = 0;
    uint64_t active_id_ = 0;
    std::vector<MachineInfo> slots_;

    int dragging_idx_ = -1;
    int hover_idx_ = -1;
    POINT drag_pos_{};
    ReorderFn on_reorder_;
    ContextActionFn on_remove_peer_;
};

} // namespace ui
} // namespace bkvm
