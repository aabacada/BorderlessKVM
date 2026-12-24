#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>
#include <windows.h>

namespace bkvm {
namespace win {

struct ClipboardCallbacks {
    std::function<void(const std::string& text_utf8)> on_text;
    std::function<void(const std::vector<uint8_t>& dib_bytes)> on_image_dib;
    std::function<void(const std::vector<std::string>& paths_utf8)> on_files;
    // Called when a remote file offer on the clipboard is invalidated by a new local copy.
    std::function<void()> on_offer_invalidated;
};

class ClipboardMonitor {
public:
    ClipboardMonitor() = default;
    ~ClipboardMonitor();

    bool Start(HINSTANCE hinst, ClipboardCallbacks callbacks);
    void Stop();

    bool SetTextUtf8(const std::string& text_utf8);
    bool SetImageDib(const std::vector<uint8_t>& dib_bytes);
    bool SetFilesUtf8(const std::vector<std::string>& paths_utf8, bool prefer_move = false);

    // Places ONLY a private clipboard format (BorderlessKVM_FileOffer) instead of CF_HDROP=NULL.
    // This completely prevents Win11 Clipboard History (cbdhsvc), Explorer, AV, and IMEs from
    // prematurely triggering file transfers on Ctrl+C before the user actually presses Ctrl+V.
    bool SetPrivateFileOffer(uint64_t offer_id, uint64_t peer_id, uint64_t total_bytes);
    void ClearPendingOffer();
    bool HasPendingOffer() const { return has_offer_.load(); }
    bool IsOfferStillOnClipboard() const;
    bool GetPendingOffer(uint64_t& out_offer_id, uint64_t& out_peer_id, uint64_t& out_total_bytes) const;

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static HGLOBAL BuildHDropGlobal(const std::vector<std::string>& paths_utf8);
    static bool OpenClipboardWithRetry(HWND hwnd, int max_attempts = 12, int delay_ms = 12);
    void HandleClipboardUpdate();

    HWND hwnd_ = nullptr;
    UINT offer_fmt_ = 0;
    UINT drop_effect_fmt_ = 0;
    ClipboardCallbacks cb_;
    DWORD ignore_seq_ = 0;
    bool ignoring_self_ = false;
    std::atomic<bool> has_offer_{false};
    uint64_t offer_id_ = 0;
    uint64_t offer_peer_id_ = 0;
    uint64_t offer_total_bytes_ = 0;
};

} // namespace win
} // namespace bkvm
