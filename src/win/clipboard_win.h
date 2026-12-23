#pragma once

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
    // Called inside WM_RENDERFORMAT(CF_HDROP) to pull remote files on demand.
    // Must return local file paths (or empty if async pull started / failed).
    std::function<std::vector<std::string>(uint64_t offer_id, uint64_t peer_id, uint64_t total_bytes)> on_render_files;
    // Called when the delayed offer is invalidated (new clipboard owner or WM_RENDERALLFORMATS).
    std::function<void()> on_delayed_cleared;
};

class ClipboardMonitor {
public:
    ClipboardMonitor() = default;
    ~ClipboardMonitor();

    bool Start(HINSTANCE hinst, ClipboardCallbacks callbacks);
    void Stop();

    bool SetTextUtf8(const std::string& text_utf8);
    bool SetImageDib(const std::vector<uint8_t>& dib_bytes);
    bool SetFilesUtf8(const std::vector<std::string>& paths_utf8);

    // Hybrid delayed rendering: registers CF_HDROP as NULL without transferring bytes yet.
    bool SetDelayedFilesOffer(uint64_t offer_id, uint64_t peer_id, uint64_t total_bytes);
    void ClearDelayedOffer();
    bool HasDelayedOffer() const { return has_delayed_offer_; }
    uint64_t DelayedOfferId() const { return delayed_offer_id_; }
    bool IsIgnoringClipboard() const { return ignoring_self_; }

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static HGLOBAL BuildHDropGlobal(const std::vector<std::string>& paths_utf8);
    void HandleClipboardUpdate();
    void HandleRenderFormat(UINT fmt);

    HWND hwnd_ = nullptr;
    ClipboardCallbacks cb_;
    DWORD ignore_seq_ = 0;
    bool ignoring_self_ = false;
    bool has_delayed_offer_ = false;
    bool setting_delayed_ = false;
    uint64_t delayed_offer_id_ = 0;
    uint64_t delayed_peer_id_ = 0;
    uint64_t delayed_total_bytes_ = 0;
};

} // namespace win
} // namespace bkvm
