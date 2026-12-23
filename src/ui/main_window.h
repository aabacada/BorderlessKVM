#pragma once

#include "core/crypto.h"
#include "core/file_transfer.h"
#include "core/layout.h"
#include "core/peer_engine.h"
#include "core/types.h"
#include "net/discovery.h"
#include "net/mesh_network.h"
#include "ui/layout_canvas.h"
#include "ui/progress_popup.h"
#include "ui/tray_icon.h"
#include "win/clipboard_win.h"
#include "win/input_hook.h"

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <windows.h>

namespace bkvm {
namespace ui {

class MainWindow {
public:
    MainWindow() = default;
    ~MainWindow();

    bool Initialize(HINSTANCE hinst, bool start_minimized);
    int RunMessageLoop();

    static const wchar_t* WindowClassName() { return L"BorderlessKVMMainWindow"; }

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    void CreateFontScaled();
    void CreateControls();
    void ShowTab(int index);
    void RefreshDevicesUI();
    void RefreshLogFull();
    void AppendLogLine(const std::string& line);
    void UpdateTrayTooltip();
    void SaveAndSyncConfig();

    void StartNetworkServices();
    void StopNetworkServices();
    void ReconnectAll();
    void ApplySecurityKey(const std::string& new_key);

    // Core message & input dispatch
    void HandleNetworkMessage(uint64_t peer_id, ChannelType ch, MsgType type, const uint8_t* body, size_t len);
    bool HandleLocalEdgeCross(Edge edge, double norm_pos, bool is_left_dragging);
    void HandleControlledEdgeExit(Edge exit_edge, double norm_pos);
    void LeaveRemoteControlAndRestore(const Point2D& restore_pos, bool notify_peer);
    void HandleEmergencyEscape();

    // Clipboard & file transfer
    void OnLocalClipboardText(const std::string& text_utf8);
    void OnLocalClipboardImage(const std::vector<uint8_t>& dib);
    void OnLocalClipboardFiles(const std::vector<std::string>& paths_utf8);
    void StartOutgoingFileTransfer(uint64_t peer_id, FileTransferMode mode, const std::vector<std::string>& paths_utf8);
    void OnTransferProgressAsync(const FileTransferProgress& p);
    void OnTransferReceiveCompleteAsync(const FileTransferProgress& p);
    void HandleEdgeDragEvent(uint64_t target_id);
    void ApplyPendingClipboard();

    // UI actions
    void OnCommand(int id, int code, HWND ctrl);
    void BrowseReceiveDir();
    void CopyTextToClipboardSimple(const std::string& text_utf8);

    HINSTANCE hinst_ = nullptr;
    HWND hwnd_ = nullptr;
    HICON app_icon_ = nullptr;
    HFONT font_ = nullptr;
    HWND tab_ctrl_ = nullptr;
    int current_tab_ = 0;

    // Tab 0: Devices & Layout
    std::vector<HWND> tab0_ctrls_;
    HWND lbl_local_info_ = nullptr;
    HWND edit_sec_key_ = nullptr;
    HWND radio_row_ = nullptr;
    HWND radio_grid_ = nullptr;
    LayoutCanvas layout_canvas_;
    HWND list_devices_ = nullptr;

    // Tab 1: Sharing settings
    std::vector<HWND> tab1_ctrls_;
    HWND chk_enable_sharing_ = nullptr;
    HWND chk_avoid_corners_ = nullptr;
    HWND chk_clip_text_ = nullptr;
    HWND chk_clip_image_ = nullptr;
    HWND chk_clip_files_ = nullptr;
    HWND chk_edge_drag_ = nullptr;
    HWND edit_recv_dir_ = nullptr;
    HWND chk_autostart_ = nullptr;
    HWND lbl_admin_state_ = nullptr;
    HWND btn_run_admin_ = nullptr;

    // Tab 2: Network & manual peers
    std::vector<HWND> tab2_ctrls_;
    HWND edit_udp_port_ = nullptr;
    HWND edit_tcp_port_ = nullptr;
    HWND edit_manual_ip_ = nullptr;
    HWND list_manual_ = nullptr;

    // Tab 3: Status & logs
    std::vector<HWND> tab3_ctrls_;
    HWND lbl_status_summary_ = nullptr;
    HWND edit_log_ = nullptr;

    TrayIcon tray_;
    ProgressPopup progress_popup_;

    // App state
    std::string config_path_utf8_;
    AppConfig cfg_;
    crypto::Key32 master_key_{};
    LayoutManager layout_;
    PeerEngine engine_;
    net::DiscoveryService discovery_;
    net::MeshNetwork mesh_;
    FileTransferSender file_sender_;
    FileTransferReceiver file_receiver_;
    win::InputHook hook_;
    win::ClipboardMonitor clipboard_;

    // Track last exit edge/norm to place cursor nicely upon return
    Edge last_exit_edge_ = Edge::Right;
    double last_exit_norm_ = 0.5;
    std::atomic<bool> shutting_down_{false};
    std::atomic<uint64_t> next_transfer_id_{1};
    std::atomic<int64_t> last_edge_drag_ms_{0};

    // Pending clipboard items delivered from network threads to UI thread
    struct PendingClip {
        enum Kind { Text, ImageDib, Files } kind = Text;
        std::string text;
        std::vector<uint8_t> dib;
        std::vector<std::string> files;
    };
    std::mutex pending_clip_mutex_;
    std::vector<PendingClip> pending_clips_;

    // Background file-send threads
    std::mutex send_threads_mutex_;
    std::vector<std::thread> send_threads_;
};

} // namespace ui
} // namespace bkvm
