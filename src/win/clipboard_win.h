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

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    void HandleClipboardUpdate();

    HWND hwnd_ = nullptr;
    ClipboardCallbacks cb_;
    DWORD ignore_seq_ = 0;
};

} // namespace win
} // namespace bkvm
