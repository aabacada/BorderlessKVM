#include "win/clipboard_win.h"
#include "win/utf8_util.h"

#include <cstring>
#include <shellapi.h>
#include <shlobj.h>

namespace bkvm {
namespace win {

namespace {
const wchar_t* kClipWndClass = L"BorderlessKVMClipboardWnd";
const wchar_t* kPrivateOfferFormatName = L"BorderlessKVM_FileOffer_v1";
constexpr size_t kMaxImageBytes = 32 * 1024 * 1024;
} // namespace

ClipboardMonitor::~ClipboardMonitor() {
    Stop();
}

bool ClipboardMonitor::Start(HINSTANCE hinst, ClipboardCallbacks callbacks) {
    Stop();
    cb_ = std::move(callbacks);
    offer_fmt_ = RegisterClipboardFormatW(kPrivateOfferFormatName);
    drop_effect_fmt_ = RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);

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
    ClearPendingOffer();
    if (hwnd_) {
        RemoveClipboardFormatListener(hwnd_);
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

bool ClipboardMonitor::OpenClipboardWithRetry(HWND hwnd, int max_attempts, int delay_ms) {
    if (!hwnd) return false;
    for (int i = 0; i < max_attempts; ++i) {
        if (OpenClipboard(hwnd)) return true;
        if (i + 1 < max_attempts) Sleep(delay_ms);
    }
    return false;
}

LRESULT CALLBACK ClipboardMonitor::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_CREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return 0;
    }
    auto* self = reinterpret_cast<ClipboardMonitor*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);

    if (msg == WM_CLIPBOARDUPDATE) {
        self->HandleClipboardUpdate();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void ClipboardMonitor::HandleClipboardUpdate() {
    if (ignoring_self_) return;
    DWORD seq = GetClipboardSequenceNumber();
    if (seq != 0 && seq == ignore_seq_) return;

    // Never touch or broadcast our own private file offer placeholder!
    if (offer_fmt_ != 0 && IsClipboardFormatAvailable(offer_fmt_)) {
        return;
    }

    // If a remote file offer was pending, a new local clipboard write replaced it — invalidate!
    if (has_offer_.exchange(false)) {
        offer_id_ = 0;
        offer_peer_id_ = 0;
        offer_total_bytes_ = 0;
        if (cb_.on_offer_invalidated) cb_.on_offer_invalidated();
    }

    if (!OpenClipboardWithRetry(hwnd_)) return;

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

HGLOBAL ClipboardMonitor::BuildHDropGlobal(const std::vector<std::string>& paths_utf8) {
    std::wstring multi;
    for (const auto& p : paths_utf8) {
        std::wstring wp = Utf8ToWide(p);
        if (!wp.empty()) {
            multi += wp;
            multi.push_back(L'\0');
        }
    }
    if (multi.empty()) return nullptr;
    multi.push_back(L'\0');

    SIZE_T bytes = sizeof(DROPFILES) + multi.size() * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, bytes);
    if (!mem) return nullptr;

    uint8_t* ptr = static_cast<uint8_t*>(GlobalLock(mem));
    auto* df = reinterpret_cast<DROPFILES*>(ptr);
    df->pFiles = sizeof(DROPFILES);
    df->fWide = TRUE;
    std::memcpy(ptr + sizeof(DROPFILES), multi.data(), multi.size() * sizeof(wchar_t));
    GlobalUnlock(mem);
    return mem;
}

bool ClipboardMonitor::SetTextUtf8(const std::string& text_utf8) {
    if (!hwnd_) return false;
    ClearPendingOffer();
    std::wstring w = Utf8ToWide(text_utf8);
    ignoring_self_ = true;
    if (!OpenClipboardWithRetry(hwnd_)) {
        ignoring_self_ = false;
        return false;
    }
    EmptyClipboard();

    SIZE_T bytes = (w.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!mem) {
        CloseClipboard();
        ignoring_self_ = false;
        return false;
    }
    void* dst = GlobalLock(mem);
    std::memcpy(dst, w.c_str(), bytes);
    GlobalUnlock(mem);

    SetClipboardData(CF_UNICODETEXT, mem);
    ignore_seq_ = GetClipboardSequenceNumber();
    CloseClipboard();
    ignoring_self_ = false;
    return true;
}

bool ClipboardMonitor::SetImageDib(const std::vector<uint8_t>& dib_bytes) {
    if (!hwnd_ || dib_bytes.empty()) return false;
    ClearPendingOffer();
    ignoring_self_ = true;
    if (!OpenClipboardWithRetry(hwnd_)) {
        ignoring_self_ = false;
        return false;
    }
    EmptyClipboard();

    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, dib_bytes.size());
    if (!mem) {
        CloseClipboard();
        ignoring_self_ = false;
        return false;
    }
    void* dst = GlobalLock(mem);
    std::memcpy(dst, dib_bytes.data(), dib_bytes.size());
    GlobalUnlock(mem);

    SetClipboardData(CF_DIB, mem);
    ignore_seq_ = GetClipboardSequenceNumber();
    CloseClipboard();
    ignoring_self_ = false;
    return true;
}

bool ClipboardMonitor::SetFilesUtf8(const std::vector<std::string>& paths_utf8, bool prefer_move) {
    if (!hwnd_ || paths_utf8.empty()) return false;
    HGLOBAL mem = BuildHDropGlobal(paths_utf8);
    if (!mem) return false;

    ignoring_self_ = true;
    if (!OpenClipboardWithRetry(hwnd_)) {
        GlobalFree(mem);
        ignoring_self_ = false;
        return false;
    }
    EmptyClipboard();
    if (!SetClipboardData(CF_HDROP, mem)) {
        GlobalFree(mem);
        CloseClipboard();
        ignoring_self_ = false;
        return false;
    }
    if (drop_effect_fmt_ != 0) {
        HGLOBAL eff = GlobalAlloc(GMEM_MOVEABLE, sizeof(DWORD));
        if (eff) {
            auto* dst = static_cast<DWORD*>(GlobalLock(eff));
            if (dst) {
                *dst = prefer_move ? DROPEFFECT_MOVE : DROPEFFECT_COPY;
                GlobalUnlock(eff);
                if (!SetClipboardData(drop_effect_fmt_, eff)) {
                    GlobalFree(eff);
                }
            } else {
                GlobalFree(eff);
            }
        }
    }
    ClearPendingOffer();
    ignore_seq_ = GetClipboardSequenceNumber();
    CloseClipboard();
    ignoring_self_ = false;
    return true;
}

bool ClipboardMonitor::SetPrivateFileOffer(uint64_t offer_id, uint64_t peer_id, uint64_t total_bytes) {
    if (!hwnd_ || offer_fmt_ == 0) return false;
    ignoring_self_ = true;
    if (!OpenClipboardWithRetry(hwnd_)) {
        ignoring_self_ = false;
        return false;
    }
    EmptyClipboard();

    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, sizeof(uint64_t));
    if (mem) {
        auto* dst = static_cast<uint64_t*>(GlobalLock(mem));
        if (dst) {
            *dst = offer_id;
            GlobalUnlock(mem);
            if (!SetClipboardData(offer_fmt_, mem)) {
                GlobalFree(mem);
            }
        } else {
            GlobalFree(mem);
        }
    }
    offer_id_ = offer_id;
    offer_peer_id_ = peer_id;
    offer_total_bytes_ = total_bytes;
    has_offer_ = true;
    ignore_seq_ = GetClipboardSequenceNumber();
    CloseClipboard();
    ignoring_self_ = false;
    return true;
}

void ClipboardMonitor::ClearPendingOffer() {
    has_offer_ = false;
    offer_id_ = 0;
    offer_peer_id_ = 0;
    offer_total_bytes_ = 0;
}

bool ClipboardMonitor::IsOfferStillOnClipboard() const {
    return has_offer_.load() && offer_fmt_ != 0 && IsClipboardFormatAvailable(offer_fmt_) != FALSE;
}

bool ClipboardMonitor::GetPendingOffer(uint64_t& out_offer_id, uint64_t& out_peer_id, uint64_t& out_total_bytes) const {
    if (!has_offer_.load()) return false;
    out_offer_id = offer_id_;
    out_peer_id = offer_peer_id_;
    out_total_bytes = offer_total_bytes_;
    return true;
}

} // namespace win
} // namespace bkvm
