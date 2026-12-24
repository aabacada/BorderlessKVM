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
#include "win/focus_overlay.h"
#include "win/input_hook.h"
#include "win/ipc_pipe.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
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
    static constexpr ULONG_PTR kCopyDataSendToPeer = 0x424B564Du;

private:
    enum class NetCmdKind {
        ApplyKey,
        SavePorts,
        Reconnect,
        InviteGroup,
    };
    struct NetCmd {
        NetCmdKind kind = NetCmdKind::Reconnect;
        std::string key;
        uint16_t udp_port = kDefaultUdpPort;
        uint16_t tcp_port = kDefaultTcpPort;
        uint64_t invite_id = 0;
        std::string invite_ip;
        uint16_t invite_port = 0;
        uint64_t invite_peer_id = 0;
    };

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    void CreateFontScaled();
    void CreateControls();
    void ShowTab(int index);
    void RefreshDevicesUI();
    void RefreshServiceStatusUI();
    void RefreshLogFull();
    void AppendLogLine(const std::string& line);
    void UpdateTrayTooltipAndIcon();
    void SaveAndSyncConfig();
    void PushConfigToService();

    // Standalone async network control thread
    void StartNetCtrlThread();
    void StopNetCtrlThread();
    void EnqueueNetCmd(const NetCmd& cmd);
    void NetCtrlThreadLoop();
    void StartNetworkServices();
    void StopNetworkServices();
    void ReconnectAllAsync();
    void ApplySecurityKeyAsync(const std::string& new_key);
    void BroadcastLayoutSync(uint64_t target_peer_id = 0);

    // Standalone dedicated low-level input hook thread (isolates WH_MOUSE_LL from UI stalls)
    void StartHookThread();
    void StopHookThread();
    void HookThreadMain(std::atomic<bool>* stop_flag, std::atomic<DWORD>* out_tid);

    // Core message & input dispatch (standalone)
    void HandleNetworkMessage(uint64_t peer_id, ChannelType ch, MsgType type, const uint8_t* body, size_t len);
    bool HandleLocalEdgeCross(Edge edge, double norm_pos);
    void ReclaimLocalControlFromRemote();
    void LeaveRemoteControlAndRestore(const Point2D& restore_pos, bool notify_peer);
    void HandleEmergencyEscape();
    void LockAllMachines();
    std::vector<MachineInfo> GetOnlineIncludingSelf();

    // Service IPC mode
    bool TryAttachService();
    void HandleIpcMessage(win::IpcType type, const uint8_t* data, size_t len);
    void ApplyServiceSnapshot(const std::vector<uint8_t>& data);

    // Clipboard & on-demand file transfer
    void OnLocalClipboardText(const std::string& text_utf8);
    void OnLocalClipboardImage(const std::vector<uint8_t>& dib);
    void OnLocalClipboardFiles(const std::vector<std::string>& paths_utf8);
    void TriggerOnDemandFilePull();
    void NotifyServiceOfferActive(bool active);
    bool SendFileClipRequest(uint64_t offer_id, uint64_t peer_id);
    void StartOutgoingFileTransfer(uint64_t peer_id, FileTransferMode mode, const std::vector<std::string>& paths_utf8);
    void OnTransferProgressAsync(const FileTransferProgress& p);
    void OnTransferReceiveCompleteAsync(const FileTransferProgress& p);
    void ApplyPendingClipboard();
    void SendCtrlVToForeground();

    // UI actions
    void OnCommand(int id, int code, HWND ctrl);
    void BrowseReceiveDir();
    void CopyTextToClipboardSimple(const std::string& text_utf8);
    void StartProbeAsync(const std::string& spec);
    void CheckNetworkChange();

    HINSTANCE hinst_ = nullptr;
    HWND hwnd_ = nullptr;
    HICON app_icon_ = nullptr;
    HICON tray_icon_ = nullptr;
    HFONT font_ = nullptr;
    HWND tab_ctrl_ = nullptr;
    int current_tab_ = 0;

    // Tab 0: Devices & Layout
    std::vector<HWND> tab0_ctrls_;
    HWND lbl_local_info_ = nullptr;
    HWND edit_alias_ = nullptr;
    HWND edit_sec_key_ = nullptr;
    HWND radio_row_ = nullptr;
    HWND radio_grid_ = nullptr;
    LayoutCanvas layout_canvas_;
    HWND lbl_layout_hint_ = nullptr;
    HWND list_devices_ = nullptr;

    // Tab 1: Sharing settings
    std::vector<HWND> tab1_ctrls_;
    HWND chk_enable_sharing_ = nullptr;
    HWND chk_clip_text_ = nullptr;
    HWND chk_clip_image_ = nullptr;
    HWND chk_clip_files_ = nullptr;
    HWND chk_focus_glow_ = nullptr;
    HWND edit_recv_dir_ = nullptr;
    HWND chk_autostart_ = nullptr;
    HWND lbl_service_state_ = nullptr;
    HWND btn_svc_install_ = nullptr;
    HWND btn_svc_start_ = nullptr;
    HWND btn_svc_stop_ = nullptr;
    HWND btn_svc_uninstall_ = nullptr;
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
    win::FocusOverlay focus_overlay_;

    // App state
    std::string config_path_utf8_;
    std::mutex cfg_mutex_;
    AppConfig cfg_;
    crypto::Key32 master_key_{};
    LayoutManager layout_;
    std::mutex layout_mutex_;
    PeerEngine engine_;
    net::DiscoveryService discovery_;
    net::MeshNetwork mesh_;
    FileTransferSender file_sender_;
    FileTransferReceiver file_receiver_;
    win::InputHook hook_;
    std::thread hook_thread_;
    std::atomic<bool>* hook_stop_ = nullptr;
    std::atomic<DWORD> hook_tid_{0};
    std::mutex hook_init_mutex_;
    std::condition_variable hook_init_cv_;
    bool hook_init_done_ = false;
    bool hook_init_ok_ = false;
    bool hook_raw_ok_ = false;
    DWORD hook_mouse_err_ = 0;
    DWORD hook_kbd_err_ = 0;
    win::ClipboardMonitor clipboard_;

    // Optional service IPC mode
    std::atomic<bool> using_service_{false};
    win::IpcPipeClient ipc_;
    std::mutex svc_state_mutex_;
    std::vector<MachineInfo> svc_peers_;
    FocusMode svc_focus_mode_ = FocusMode::Local;
    uint64_t svc_target_id_ = 0;
    uint64_t svc_controller_id_ = 0;
    std::string svc_local_ips_;
    bool svc_auth_mismatch_ = false;
    bool svc_secure_desktop_ = false;

    // Standalone peer screen tracking
    std::mutex peers_mutex_;
    std::unordered_map<uint64_t, ScreenRect> peer_screens_;

    // Track last exit edge/norm to place cursor nicely upon return
    Edge last_exit_edge_ = Edge::Right;
    double last_exit_norm_ = 0.5;
    std::atomic<bool> shutting_down_{false};
    std::atomic<uint64_t> next_transfer_id_{1};
    std::string last_ips_key_;
    DWORD last_resume_tick_ = 0;

    // Async network control thread
    std::mutex net_ctrl_mutex_;
    std::condition_variable net_ctrl_cv_;
    std::deque<NetCmd> net_ctrl_queue_;
    std::thread net_ctrl_thread_;
    std::atomic<bool> net_ctrl_running_{false};

    // Pending clipboard items delivered from network/IPC threads to UI thread
    struct PendingClip {
        enum Kind { Text, ImageDib, Files } kind = Text;
        std::string text;
        std::vector<uint8_t> dib;
        std::vector<std::string> files;
    };
    std::mutex pending_clip_mutex_;
    std::vector<PendingClip> pending_clips_;

    // On-demand file clipboard offer & pull tracking
    std::mutex offer_mutex_;
    uint64_t active_local_offer_id_ = 0;
    std::vector<std::string> active_local_offer_paths_;
    std::atomic<bool> pull_in_progress_{false};
    std::atomic<DWORD> pull_start_tick_{0};
    HWND pull_target_hwnd_ = nullptr;
    std::atomic<DWORD> enter_focus_tick_{0};
    std::atomic<uint8_t> entry_edge_{0};

    // Background file-send threads
    std::mutex send_threads_mutex_;
    std::vector<std::thread> send_threads_;
    std::unordered_map<uint64_t, std::vector<std::string>> pending_send_batches_;

    // Group invite tracking
    struct PendingInvite {
        uint64_t invite_id = 0;
        uint64_t inviter_id = 0;
        uint16_t tcp_port = kDefaultTcpPort;
        std::string sender_name;
        std::string from_ip;
        std::string security_key;
    };
    void SendGroupInviteAction();
    void HandleIncomingGroupInvite(const PendingInvite& inv);
    void KickPeerFromGroup(uint64_t peer_id, const std::string& name);
    void HandleKickedFromGroup(const std::string& new_key);
    std::mutex invite_mutex_;
    std::vector<uint64_t> seen_invite_ids_;
    std::atomic<bool> invite_dialog_open_{false};
};

} // namespace ui
} // namespace bkvm
