#include "ui/layout_canvas.h"
#include "win/dpi.h"
#include "win/utf8_util.h"

#include <algorithm>
#include <windowsx.h>

namespace bkvm {
namespace ui {

namespace {
const wchar_t* kCanvasClass = L"BorderlessKVMLayoutCanvas";
} // namespace

bool LayoutCanvas::Create(HWND parent, HINSTANCE hinst, int x, int y, int w, int h, HFONT font) {
    font_ = font;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hinst;
    wc.hCursor = LoadCursorW(nullptr, IDC_HAND);
    wc.lpszClassName = kCanvasClass;
    wc.style = CS_HREDRAW | CS_VREDRAW;
    RegisterClassExW(&wc);

    hwnd_ = CreateWindowExW(
        0, kCanvasClass, L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP,
        x, y, w, h,
        parent, nullptr, hinst, this);
    return hwnd_ != nullptr;
}

void LayoutCanvas::SetFont(HFONT font) {
    font_ = font;
    if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
}

void LayoutCanvas::SetBounds(int x, int y, int w, int h) {
    if (hwnd_) MoveWindow(hwnd_, x, y, w, h, TRUE);
}

void LayoutCanvas::SetData(LayoutMode mode, uint64_t local_id, const std::vector<MachineInfo>& slots, uint64_t active_id) {
    mode_ = mode;
    local_id_ = local_id;
    slots_ = slots;
    active_id_ = active_id;
    if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
}

RECT LayoutCanvas::GetSlotRect(size_t idx, int cw, int ch) const {
    UINT dpi = win::GetDpiForWindowSafe(hwnd_);
    int pad = win::ScaleByDpi(12, dpi);
    int gap = win::ScaleByDpi(18, dpi);

    if (mode_ == LayoutMode::Row1x4) {
        int card_w = (cw - pad * 2 - gap * 3) / 4;
        int card_h = ch - pad * 2;
        if (card_w < 40) card_w = 40;
        if (card_h < 40) card_h = 40;
        int x = pad + static_cast<int>(idx) * (card_w + gap);
        int y = pad;
        return RECT{x, y, x + card_w, y + card_h};
    } else {
        int col = static_cast<int>(idx) % 2;
        int row = static_cast<int>(idx) / 2;
        int card_w = (cw - pad * 2 - gap) / 2;
        int card_h = (ch - pad * 2 - gap) / 2;
        if (card_w < 40) card_w = 40;
        if (card_h < 32) card_h = 32;
        int x = pad + col * (card_w + gap);
        int y = pad + row * (card_h + gap);
        return RECT{x, y, x + card_w, y + card_h};
    }
}

int LayoutCanvas::HitTestSlot(int mx, int my) const {
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    POINT pt{mx, my};
    for (size_t i = 0; i < kMaxMachines; ++i) {
        RECT sr = GetSlotRect(i, rc.right, rc.bottom);
        if (PtInRect(&sr, pt)) return static_cast<int>(i);
    }
    return -1;
}

void LayoutCanvas::Paint(HDC hdc) {
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    int cw = rc.right;
    int ch = rc.bottom;
    UINT dpi = win::GetDpiForWindowSafe(hwnd_);

    // Double buffer to avoid flicker
    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, std::max(1, cw), std::max(1, ch));
    HBITMAP old_bmp = static_cast<HBITMAP>(SelectObject(mem, bmp));

    // Background
    HBRUSH bg = CreateSolidBrush(RGB(245, 247, 250));
    FillRect(mem, &rc, bg);
    DeleteObject(bg);

    HPEN border_pen = CreatePen(PS_SOLID, 1, RGB(214, 220, 229));
    HGDIOBJ old_pen = SelectObject(mem, border_pen);
    HGDIOBJ old_br = SelectObject(mem, GetStockObject(NULL_BRUSH));
    Rectangle(mem, 0, 0, cw, ch);
    SelectObject(mem, old_br);
    SelectObject(mem, old_pen);
    DeleteObject(border_pen);

    SetBkMode(mem, TRANSPARENT);
    HGDIOBJ old_font = SelectObject(mem, font_ ? font_ : GetStockObject(DEFAULT_GUI_FONT));

    int radius = win::ScaleByDpi(8, dpi);

    for (size_t i = 0; i < kMaxMachines; ++i) {
        RECT sr = GetSlotRect(i, cw, ch);
        bool has_machine = (i < slots_.size() && slots_[i].id != 0);
        bool is_hover = (dragging_idx_ >= 0 && hover_idx_ == static_cast<int>(i) && dragging_idx_ != static_cast<int>(i));
        bool is_drag_src = (dragging_idx_ == static_cast<int>(i));

        COLORREF fill_col = RGB(236, 239, 244);
        COLORREF stroke_col = RGB(203, 213, 225);
        int pen_w = 1;

        if (has_machine) {
            const auto& m = slots_[i];
            bool is_local = (m.id == local_id_);
            bool is_active = (m.id == active_id_);
            if (is_active) {
                fill_col = RGB(232, 244, 255);
                stroke_col = RGB(0, 120, 212);
                pen_w = 2;
            } else if (m.online) {
                fill_col = is_local ? RGB(240, 249, 255) : RGB(255, 255, 255);
                stroke_col = is_local ? RGB(14, 165, 233) : RGB(148, 163, 184);
            } else {
                fill_col = RGB(248, 250, 252);
                stroke_col = RGB(203, 213, 225);
            }
        }
        if (is_hover) {
            stroke_col = RGB(2, 132, 199);
            fill_col = RGB(224, 242, 254);
            pen_w = 2;
        }
        if (is_drag_src) {
            fill_col = RGB(219, 234, 254);
        }

        HBRUSH card_br = CreateSolidBrush(fill_col);
        HPEN card_pen = CreatePen(has_machine ? PS_SOLID : PS_DASH, pen_w, stroke_col);
        HGDIOBJ op = SelectObject(mem, card_pen);
        HGDIOBJ ob = SelectObject(mem, card_br);
        RoundRect(mem, sr.left, sr.top, sr.right, sr.bottom, radius, radius);
        SelectObject(mem, ob);
        SelectObject(mem, op);
        DeleteObject(card_br);
        DeleteObject(card_pen);

        if (has_machine) {
            const auto& m = slots_[i];
            // Online status dot
            int dot_sz = win::ScaleByDpi(9, dpi);
            int dot_x = sr.left + win::ScaleByDpi(10, dpi);
            int dot_y = sr.top + win::ScaleByDpi(10, dpi);
            COLORREF dot_col = m.online ? RGB(34, 197, 94) : RGB(148, 163, 184);
            HBRUSH dot_br = CreateSolidBrush(dot_col);
            HPEN dot_pen = CreatePen(PS_SOLID, 1, dot_col);
            op = SelectObject(mem, dot_pen);
            ob = SelectObject(mem, dot_br);
            Ellipse(mem, dot_x, dot_y, dot_x + dot_sz, dot_y + dot_sz);
            SelectObject(mem, ob);
            SelectObject(mem, op);
            DeleteObject(dot_br);
            DeleteObject(dot_pen);

            // Title text
            std::wstring title = win::Utf8ToWide(m.name);
            if (m.id == local_id_) title += L" (\u672C\u673A)"; // (本机)
            RECT tr{sr.left + win::ScaleByDpi(24, dpi), sr.top + win::ScaleByDpi(6, dpi), sr.right - win::ScaleByDpi(6, dpi), sr.top + win::ScaleByDpi(32, dpi)};
            SetTextColor(mem, RGB(15, 23, 42));
            DrawTextW(mem, title.c_str(), -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

            // IP / status subtitle
            std::wstring sub = m.ip.empty() ? L"" : win::Utf8ToWide(m.ip);
            if (!m.online) {
                if (!sub.empty()) sub += L" - ";
                sub += L"\u79BB\u7EBF"; // 离线
            }
            RECT subr{sr.left + win::ScaleByDpi(10, dpi), sr.top + win::ScaleByDpi(30, dpi), sr.right - win::ScaleByDpi(8, dpi), sr.bottom - win::ScaleByDpi(6, dpi)};
            SetTextColor(mem, RGB(100, 116, 139));
            DrawTextW(mem, sub.c_str(), -1, &subr, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_END_ELLIPSIS);
        } else {
            SetTextColor(mem, RGB(148, 163, 184));
            std::wstring empty_txt = L"\u7A7A\u69FD\u4F4D " + std::to_wstring(i + 1); // 空槽位
            RECT er = sr;
            DrawTextW(mem, empty_txt.c_str(), -1, &er, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
    }

    // Draw directional crossing arrows between adjacent slots
    SetTextColor(mem, RGB(59, 130, 246));
    if (mode_ == LayoutMode::Row1x4) {
        for (size_t i = 0; i + 1 < kMaxMachines; ++i) {
            RECT a = GetSlotRect(i, cw, ch);
            RECT b = GetSlotRect(i + 1, cw, ch);
            RECT ar{a.right, a.top, b.left, a.bottom};
            DrawTextW(mem, L"\u21C4", -1, &ar, DT_CENTER | DT_VCENTER | DT_SINGLELINE); // ⇄
        }
    } else {
        // Horizontal arrows: 0<->1, 2<->3
        RECT r0 = GetSlotRect(0, cw, ch);
        RECT r1 = GetSlotRect(1, cw, ch);
        RECT r2 = GetSlotRect(2, cw, ch);
        RECT r3 = GetSlotRect(3, cw, ch);
        RECT h01{r0.right, r0.top, r1.left, r0.bottom};
        RECT h23{r2.right, r2.top, r3.left, r2.bottom};
        DrawTextW(mem, L"\u21C4", -1, &h01, DT_CENTER | DT_VCENTER | DT_SINGLELINE); // ⇄
        DrawTextW(mem, L"\u21C4", -1, &h23, DT_CENTER | DT_VCENTER | DT_SINGLELINE); // ⇄
        // Vertical arrows: 0<->2, 1<->3
        RECT v02{r0.left, r0.bottom, r0.right, r2.top};
        RECT v13{r1.left, r1.bottom, r1.right, r3.top};
        DrawTextW(mem, L"\u21C5", -1, &v02, DT_CENTER | DT_VCENTER | DT_SINGLELINE); // ⇅
        DrawTextW(mem, L"\u21C5", -1, &v13, DT_CENTER | DT_VCENTER | DT_SINGLELINE); // ⇅
    }

    SelectObject(mem, old_font);
    BitBlt(hdc, 0, 0, cw, ch, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old_bmp);
    DeleteObject(bmp);
    DeleteDC(mem);
}

LRESULT CALLBACK LayoutCanvas::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_CREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return 0;
    }
    auto* self = reinterpret_cast<LayoutCanvas*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            self->Paint(hdc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_LBUTTONDOWN: {
            int mx = GET_X_LPARAM(lParam);
            int my = GET_Y_LPARAM(lParam);
            int idx = self->HitTestSlot(mx, my);
            if (idx >= 0 && static_cast<size_t>(idx) < self->slots_.size() && self->slots_[idx].id != 0) {
                self->dragging_idx_ = idx;
                self->hover_idx_ = idx;
                self->drag_pos_ = POINT{mx, my};
                SetCapture(hwnd);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_MOUSEMOVE: {
            if (self->dragging_idx_ >= 0) {
                int mx = GET_X_LPARAM(lParam);
                int my = GET_Y_LPARAM(lParam);
                self->drag_pos_ = POINT{mx, my};
                int over = self->HitTestSlot(mx, my);
                if (over != self->hover_idx_) {
                    self->hover_idx_ = over;
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            if (self->dragging_idx_ >= 0) {
                ReleaseCapture();
                int from = self->dragging_idx_;
                int to = self->HitTestSlot(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
                self->dragging_idx_ = -1;
                self->hover_idx_ = -1;
                if (to >= 0 && to != from &&
                    static_cast<size_t>(to) < self->slots_.size() &&
                    self->on_reorder_) {
                    self->on_reorder_(static_cast<size_t>(from), static_cast<size_t>(to));
                }
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_RBUTTONUP: {
            if (self->dragging_idx_ >= 0) return 0;
            int mx = GET_X_LPARAM(lParam);
            int my = GET_Y_LPARAM(lParam);
            int idx = self->HitTestSlot(mx, my);
            if (idx >= 0 && static_cast<size_t>(idx) < self->slots_.size()) {
                const MachineInfo m = self->slots_[idx];
                if (m.id != 0 && m.id != self->local_id_) {
                    HMENU menu = CreatePopupMenu();
                    if (menu) {
                        std::string label = m.online
                            ? ("\u8BA9 \"" + m.name + "\" \u9000\u51FA\u5F53\u524D\u7EC4") // 让 "<name>" 退出当前组
                            : ("\u79FB\u9664\u4E0D\u5728\u7EC4\u7684\u79BB\u7EBF\u5361\u7247 \"" + m.name + "\""); // 移除不在组的离线卡片
                        AppendMenuW(menu, MF_STRING, 1, win::Utf8ToWide(label).c_str());
                        POINT pt{mx, my};
                        ClientToScreen(hwnd, &pt);
                        BOOL cmd = TrackPopupMenuEx(
                            menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_LEFTALIGN,
                            pt.x, pt.y, hwnd, nullptr);
                        DestroyMenu(menu);
                        if (cmd == 1 && self->on_remove_peer_) {
                            self->on_remove_peer_(m.id, m.name, m.online);
                        }
                    }
                }
            }
            return 0;
        }
        default:
            return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

} // namespace ui
} // namespace bkvm
