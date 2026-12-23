#include "win/clipboard_win.h"
#include "win/utf8_util.h"

#include <cstring>
#include <shellapi.h>
#include <shlobj.h>

namespace bkvm {
namespace win {

namespace {
const wchar_t* kClipWndClass = L"BorderlessKVMClipboardWnd";
constexpr size_t kMaxImageBytes = 32 * 1024 * 1024;
} // namespace

ClipboardMonitor::~ClipboardMonitor() {
    Stop();
}

bool ClipboardMonitor::Start(HINSTANCE hinst, ClipboardCallbacks callbacks) {
    Stop();
    cb_ = std::move(callbacks);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hinst;
    wc.lpszClassName = kClipWndClass;
    RegisterClassExW(&wc);

    hwnd_ = CreateWindowExW(0, kClipWndClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, hinst, this);
    if (!hwnd_) return false;
    return AddClipboardFormatListener(hwnd_) != FALSE;
}

void ClipboardMonitor::Stop() {
    if (hwnd_) {
        RemoveClipboardFormatListener(hwnd_);
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

LRESULT CALLBACK ClipboardMonitor::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_CREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return 0;
    }
    auto* self = reinterpret_cast<ClipboardMonitor*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_CLIPBOARDUPDATE && self) {
        self->HandleClipboardUpdate();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void ClipboardMonitor::HandleClipboardUpdate() {
    DWORD seq = GetClipboardSequenceNumber();
    if (seq != 0 && seq == ignore_seq_) return;

    if (!OpenClipboard(hwnd_)) return;

    // Priority: Files -> Image -> Text
    if (IsClipboardFormatAvailable(CF_HDROP) && cb_.on_files) {
        HANDLE h = GetClipboardData(CF_HDROP);
        if (h) {
            HDROP hdrop = static_cast<HDROP>(GlobalLock(h));
            if (hdrop) {
                std::vector<std::string> paths;
                UINT count = DragQueryFileW(hdrop, 0xFFFFFFFF, nullptr, 0);
                for (UINT i = 0; i < count; ++i) {
                    UINT len = DragQueryFileW(hdrop, i, nullptr, 0);
                    if (len > 0) {
                        std::wstring p(len, L'\0');
                        DragQueryFileW(hdrop, i, &p[0], len + 1);
                        paths.push_back(WideToUtf8(p));
                    }
                }
                GlobalUnlock(h);
                CloseClipboard();
                if (!paths.empty()) cb_.on_files(paths);
                return;
            }
        }
    }

    if (IsClipboardFormatAvailable(CF_DIB) && cb_.on_image_dib) {
        HANDLE h = GetClipboardData(CF_DIB);
        if (h) {
            SIZE_T sz = GlobalSize(h);
            if (sz > 0 && sz <= kMaxImageBytes) {
                const uint8_t* ptr = static_cast<const uint8_t*>(GlobalLock(h));
                if (ptr) {
                    std::vector<uint8_t> dib(ptr, ptr + sz);
                    GlobalUnlock(h);
                    CloseClipboard();
                    cb_.on_image_dib(dib);
                    return;
                }
            }
        }
    }

    if (IsClipboardFormatAvailable(CF_UNICODETEXT) && cb_.on_text) {
        HANDLE h = GetClipboardData(CF_UNICODETEXT);
        if (h) {
            const wchar_t* ptr = static_cast<const wchar_t*>(GlobalLock(h));
            if (ptr) {
                std::wstring w(ptr);
                GlobalUnlock(h);
                CloseClipboard();
                if (!w.empty()) cb_.on_text(WideToUtf8(w));
                return;
            }
        }
    }

    CloseClipboard();
}

bool ClipboardMonitor::SetTextUtf8(const std::string& text_utf8) {
    if (!hwnd_) return false;
    std::wstring w = Utf8ToWide(text_utf8);
    if (!OpenClipboard(hwnd_)) return false;
    EmptyClipboard();

    SIZE_T bytes = (w.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!mem) {
        CloseClipboard();
        return false;
    }
    void* dst = GlobalLock(mem);
    std::memcpy(dst, w.c_str(), bytes);
    GlobalUnlock(mem);

    SetClipboardData(CF_UNICODETEXT, mem);
    ignore_seq_ = GetClipboardSequenceNumber();
    CloseClipboard();
    return true;
}

bool ClipboardMonitor::SetImageDib(const std::vector<uint8_t>& dib_bytes) {
    if (!hwnd_ || dib_bytes.empty()) return false;
    if (!OpenClipboard(hwnd_)) return false;
    EmptyClipboard();

    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, dib_bytes.size());
    if (!mem) {
        CloseClipboard();
        return false;
    }
    void* dst = GlobalLock(mem);
    std::memcpy(dst, dib_bytes.data(), dib_bytes.size());
    GlobalUnlock(mem);

    SetClipboardData(CF_DIB, mem);
    ignore_seq_ = GetClipboardSequenceNumber();
    CloseClipboard();
    return true;
}

bool ClipboardMonitor::SetFilesUtf8(const std::vector<std::string>& paths_utf8) {
    if (!hwnd_ || paths_utf8.empty()) return false;

    std::wstring multi;
    for (const auto& p : paths_utf8) {
        std::wstring wp = Utf8ToWide(p);
        if (!wp.empty()) {
            multi += wp;
            multi.push_back(L'\0');
        }
    }
    if (multi.empty()) return false;
    multi.push_back(L'\0');

    SIZE_T bytes = sizeof(DROPFILES) + multi.size() * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, bytes);
    if (!mem) return false;

    uint8_t* ptr = static_cast<uint8_t*>(GlobalLock(mem));
    auto* df = reinterpret_cast<DROPFILES*>(ptr);
    df->pFiles = sizeof(DROPFILES);
    df->fWide = TRUE;
    std::memcpy(ptr + sizeof(DROPFILES), multi.data(), multi.size() * sizeof(wchar_t));
    GlobalUnlock(mem);

    if (!OpenClipboard(hwnd_)) {
        GlobalFree(mem);
        return false;
    }
    EmptyClipboard();
    SetClipboardData(CF_HDROP, mem);
    ignore_seq_ = GetClipboardSequenceNumber();
    CloseClipboard();
    return true;
}

} // namespace win
} // namespace bkvm
