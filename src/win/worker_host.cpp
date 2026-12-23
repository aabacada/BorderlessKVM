#include "win/worker_host.h"

#include "core/config.h"
#include "core/crypto.h"
#include "core/file_transfer.h"
#include "core/layout.h"
#include "core/logger.h"
#include "core/peer_engine.h"
#include "core/protocol.h"
#include "core/types.h"
#include "net/discovery.h"
#include "net/mesh_network.h"
#include "net/socket_util.h"
#include "win/dpi.h"
#include "win/input_hook.h"
#include "win/input_inject.h"
#include "win/ipc_pipe.h"
#include "win/system_win.h"
#include "win/utf8_util.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace bkvm {
namespace win {

namespace {

constexpr UINT WM_BKVM_W_QUIT = WM_APP + 100;
constexpr UINT WM_BKVM_W_ENTER_REMOTE = WM_APP + 101;
constexpr UINT WM_BKVM_W_LEAVE_REMOTE = WM_APP + 102;
constexpr UINT_PTR kWorkerTimerId = 1;

std::string GetActiveDesktopName() {
    HDESK desk = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (!desk) return "Default";
    wchar_t name[256] = {};
    DWORD needed = 0;
    std::string out = "Default";
    if (GetUserObjectInformationW(desk, UOI_NAME, name, sizeof(name), &needed)) {
        out = WideToUtf8(name);
    }
    CloseDesktop(desk);
    return out;
}

bool IsSecureDesktopName(const std::string& name) {
    if (name.empty()) return false;
    std::string lower = name;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(::tolower(c)); });
    return lower != "default";
}

void ApplyMouseSensitivity(int32_t& dx, int32_t& dy,
                           const ScreenRect& controller_sr,
                           const ScreenRect& local_sr,
                           bool auto_match,
                           int pct) {
    double scale = static_cast<double>(std::clamp(pct, 50, 200)) / 100.0;
    if (auto_match && controller_sr.valid() && local_sr.valid()) {
        double rx = static_cast<double>(local_sr.width) / static_cast<double>(controller_sr.width);
        double ry = static_cast<double>(local_sr.height) / static_cast<double>(controller_sr.height);
        double auto_s = std::sqrt(rx * ry);
        auto_s = std::clamp(auto_s, 0.4, 2.5);
        scale *= auto_s;
    }
    if (std::abs(scale - 1.0) > 0.01) {
        int32_t ndx = static_cast<int32_t>(std::llround(static_cast<double>(dx) * scale));
        int32_t ndy = static_cast<int32_t>(std::llround(static_cast<double>(dy) * scale));
        if (dx != 0 && ndx == 0) ndx = (dx > 0) ? 1 : -1;
        if (dy != 0 && ndy == 0) ndy = (dy > 0) ? 1 : -1;
        dx = ndx;
        dy = ndy;
    }
}

std::string JoinStrings(const std::vector<std::string>& v, const std::string& sep) {
    std::string s;
    for (size_t i = 0; i < v.size(); ++i) {
        if (i > 0) s += sep;
        s += v[i];
    }
    return s;
}

class WorkerHost {
public:
    explicit WorkerHost(HINSTANCE hinst) : hinst_(hinst) {}
    ~WorkerHost() = default;

    int Run();

private:
    enum class CtrlCmdKind {
        UpdateConfig,
        ReconnectAll,
    };
    struct CtrlCmd {
        CtrlCmdKind kind = CtrlCmdKind::ReconnectAll;
        std::vector<uint8_t> payload;
    };

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    void StartNetwork();
    void StopNetwork();
    void RestartNetwork();
    void EnqueueCtrl(CtrlCmdKind kind, const uint8_t* data = nullptr, size_t len = 0);
    void CtrlThreadLoop();

    void StartDesktopMonitor();
    void StopDesktopMonitor();
    void SwitchHookDesktop(const std::string& desktop_name);
    void HookThreadMain(const std::string& desktop_name, std::atomic<bool>* stop_flag, std::atomic<DWORD>* out_tid);

    void HandleIpcMessage(IpcType type, const uint8_t* data, size_t len);
    void HandleMeshMessage(uint64_t peer_id, ChannelType ch, MsgType type, const uint8_t* body, size_t len);
    void SendLayoutSync(uint64_t target_peer_id = 0);
    void SendSnapshot();
    void CheckNetworkChange();
    void ExecuteHotkey(int cmd);
    void TryEnterRemoteSlot(size_t slot_idx);
    bool SwitchControlTo(uint64_t target_id, Edge exit_edge, double norm_pos);
    void ReturnToLocal(const Point2D* explicit_restore = nullptr);
    void ReleaseRemoteAndLocalKeys();
    std::vector<MachineInfo> GetOnlineIncludingSelf();
    ScreenRect GetPeerScreen(uint64_t peer_id);

    void LoadConfigFromDisk();
    void SaveConfigToDisk();

    HINSTANCE hinst_ = nullptr;
    HWND hwnd_ = nullptr;
    std::atomic<bool> running_{false};

    std::mutex cfg_mutex_;
    AppConfig cfg_;
    std::string config_path_;
    crypto::Key32 master_key_{};
    ScreenRect local_screen_;
    std::string last_ips_key_;

    LayoutManager layout_;
    std::mutex layout_mutex_;
    PeerEngine engine_;
    net::DiscoveryService discovery_;
    net::MeshNetwork mesh_;
    FileTransferSender file_sender_;
    FileTransferReceiver file_receiver_;
    IpcPipeServer ipc_;

    std::mutex peers_mutex_;
    std::unordered_map<uint64_t, MachineInfo> peers_;
    std::atomic<bool> auth_mismatch_seen_{false};

    std::atomic<bool> on_secure_desktop_{false};
    std::string current_desktop_;
    std::thread desk_monitor_thread_;
    std::thread hook_thread_;
    std::atomic<bool>* hook_stop_ = nullptr;
    std::atomic<DWORD> hook_tid_{0};
    std::mutex hook_mutex_;
    InputHook* active_hook_ = nullptr;

    std::mutex ctrl_mutex_;
    std::condition_variable ctrl_cv_;
    std::deque<CtrlCmd> ctrl_queue_;
    std::thread ctrl_thread_;
    std::atomic<bool> ctrl_running_{false};

    std::mutex offer_mutex_;
    uint64_t active_local_offer_id_ = 0;
    std::vector<std::string> active_local_offer_paths_;
    uint64_t active_remote_offer_id_ = 0;
    uint64_t active_remote_offer_peer_ = 0;
    std::atomic<bool> has_remote_file_offer_{false};
    std::atomic<DWORD> enter_focus_tick_{0};
    std::atomic<uint8_t> entry_edge_{0};

    Point2D saved_cursor_pos_{};
    std::atomic<uint64_t> last_snap_tick_{0};
    std::string last_snap_ips_;
    std::atomic<DWORD> last_resume_tick_{0};
};

static WorkerHost* g_worker = nullptr;

LRESULT CALLBACK WorkerHost::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (!g_worker) return DefWindowProcW(hwnd, msg, wParam, lParam);
    switch (msg) {
        case WM_TIMER:
            if (wParam == kWorkerTimerId) {
                g_worker->CheckNetworkChange();
                g_worker->SendSnapshot();
            }
            return 0;
        case WM_DISPLAYCHANGE: {
            ScreenRect vs = GetVirtualScreenRect();
            g_worker->local_screen_ = vs;
            g_worker->discovery_.UpdateLocalScreen(vs);
            g_worker->mesh_.UpdateLocalScreen(vs);
            return 0;
        }
        case WM_POWERBROADCAST:
            if (wParam == PBT_APMRESUMEAUTOMATIC || wParam == PBT_APMRESUMESUSPEND) {
                DWORD now = GetTickCount();
                if (now - g_worker->last_resume_tick_.load() > 2000) {
                    g_worker->last_resume_tick_.store(now);
                    Logger::Instance().Info("检测到系统从休眠恢复，正在重新广播并重连...");
                    g_worker->EnqueueCtrl(CtrlCmdKind::ReconnectAll);
                }
            }
            return TRUE;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void WorkerHost::LoadConfigFromDisk() {
    MigrateLegacyConfigIfNeeded();
    config_path_ = GetMachineConfigPathUtf8();
    AppConfig loaded;
    LoadConfig(config_path_, loaded);
    EnsureConfigDefaults(loaded, GetLocalComputerNameUtf8());
    if (loaded.receive_dir.empty()) {
        loaded.receive_dir = GetDefaultReceiveDirUtf8();
    }
    {
        std::lock_guard<std::mutex> lk(cfg_mutex_);
        cfg_ = loaded;
        master_key_ = crypto::DeriveMasterKey(cfg_.security_key);
    }
    {
        std::lock_guard<std::mutex> lk(layout_mutex_);
        layout_.SetMode(loaded.layout_mode);
        layout_.SetOrder(loaded.layout_order);
        layout_.SetVersion(loaded.layout_version);
        layout_.EnsureMachine(loaded.machine_id);
    }
    SaveConfig(config_path_, loaded);
}

void WorkerHost::SaveConfigToDisk() {
    AppConfig snap;
    {
        std::lock_guard<std::mutex> lk(cfg_mutex_);
        snap = cfg_;
    }
    {
        std::lock_guard<std::mutex> lk(layout_mutex_);
        snap.layout_mode = layout_.Mode();
        snap.layout_order = layout_.Order();
        snap.layout_version = layout_.Version();
    }
    SaveConfig(config_path_, snap);
}

std::vector<MachineInfo> WorkerHost::GetOnlineIncludingSelf() {
    std::vector<MachineInfo> out;
    AppConfig c;
    {
        std::lock_guard<std::mutex> lk(cfg_mutex_);
        c = cfg_;
    }
    MachineInfo self;
    self.id = c.machine_id;
    self.name = c.machine_name;
    auto ips = net::GetLocalIPv4Addresses();
    self.ip = ips.empty() ? "127.0.0.1" : ips.front();
    self.port = c.tcp_port;
    self.online = true;
    self.auth_ok = true;
    self.virtual_screen = local_screen_;
    out.push_back(self);

    std::lock_guard<std::mutex> lk(peers_mutex_);
    for (const auto& kv : peers_) {
        if (kv.second.online && kv.second.auth_ok) {
            out.push_back(kv.second);
        }
    }
    return out;
}

ScreenRect WorkerHost::GetPeerScreen(uint64_t peer_id) {
    std::lock_guard<std::mutex> lk(peers_mutex_);
    auto it = peers_.find(peer_id);
    if (it != peers_.end() && it->second.virtual_screen.valid()) {
        return it->second.virtual_screen;
    }
    return local_screen_;
}

void WorkerHost::StartNetwork() {
    AppConfig c;
    crypto::Key32 key;
    {
        std::lock_guard<std::mutex> lk(cfg_mutex_);
        c = cfg_;
        key = master_key_;
    }
    local_screen_ = GetVirtualScreenRect();
    auth_mismatch_seen_ = false;

    net::MeshCallbacks mcb;
    mcb.on_peer_connected = [this](const MachineInfo& peer) {
        {
            std::lock_guard<std::mutex> lk(peers_mutex_);
            peers_[peer.id] = peer;
        }
        std::vector<uint64_t> known;
        {
            std::lock_guard<std::mutex> lk(cfg_mutex_);
            known.push_back(cfg_.machine_id);
        }
        {
            std::lock_guard<std::mutex> lk(peers_mutex_);
            for (const auto& kv : peers_) {
                if (kv.second.online && kv.second.auth_ok) known.push_back(kv.first);
            }
        }
        {
            std::lock_guard<std::mutex> lk(layout_mutex_);
            if (layout_.Version() == 0) {
                layout_.EnsureDeterministicDefaultOrder(known);
            } else {
                layout_.EnsureMachine(peer.id);
            }
        }
        SendLayoutSync(peer.id);
        Logger::Instance().Info("已连接设备: " + peer.name + " (" + peer.ip + ")");
        SendSnapshot();
    };
    mcb.on_peer_disconnected = [this](uint64_t peer_id) {
        std::string name;
        {
            std::lock_guard<std::mutex> lk(peers_mutex_);
            auto it = peers_.find(peer_id);
            if (it != peers_.end()) {
                name = it->second.name;
                it->second.online = false;
            }
        }
        if (engine_.HandlePeerDisconnected(peer_id)) {
            ReleaseRemoteAndLocalKeys();
            std::lock_guard<std::mutex> lk(hook_mutex_);
            if (active_hook_) active_hook_->RequestEndCapture(saved_cursor_pos_);
        }
        file_receiver_.CleanupPeer(peer_id);
        Logger::Instance().Warn("设备已断开: " + (name.empty() ? std::to_string(peer_id) : name));
        SendSnapshot();
    };
    mcb.on_auth_failed = [this](const std::string& ip, uint16_t) {
        auth_mismatch_seen_ = true;
        Logger::Instance().Warn("认证失败（共享安全码不一致）: " + ip);
        SendSnapshot();
    };
    mcb.on_message = [this](uint64_t peer_id, ChannelType ch, MsgType type, const uint8_t* body, size_t len) {
        HandleMeshMessage(peer_id, ch, type, body, len);
    };

    uint16_t bound = c.tcp_port;
    if (!mesh_.Start(c.machine_id, c.machine_name, c.tcp_port, local_screen_, key, c.manual_peers, mcb, &bound)) {
        Logger::Instance().Error("TCP 监听启动失败，端口可能被占用: " + std::to_string(c.tcp_port));
    } else {
        Logger::Instance().Info("网络监听已启动 (TCP:" + std::to_string(bound) + ")");
    }

    discovery_.Start(c.machine_id, c.machine_name, c.udp_port, bound, local_screen_, key,
                     [this](const net::DiscoveredPeer& dp) {
        if (!dp.auth_ok) {
            auth_mismatch_seen_ = true;
            std::lock_guard<std::mutex> lk(peers_mutex_);
            auto& info = peers_[dp.machine_id];
            info.id = dp.machine_id;
            info.name = dp.name;
            info.ip = dp.ip;
            info.port = dp.tcp_port;
            info.online = false;
            info.auth_ok = false;
            info.virtual_screen = dp.virtual_screen;
            return;
        }
        mesh_.ConnectToPeer(dp.ip, dp.tcp_port, dp.machine_id);
    });
}

void WorkerHost::StopNetwork() {
    discovery_.Stop();
    mesh_.Stop();
}

void WorkerHost::RestartNetwork() {
    StopNetwork();
    StartNetwork();
    SendSnapshot();
}

void WorkerHost::EnqueueCtrl(CtrlCmdKind kind, const uint8_t* data, size_t len) {
    CtrlCmd cmd;
    cmd.kind = kind;
    if (data && len > 0) cmd.payload.assign(data, data + len);
    {
        std::lock_guard<std::mutex> lk(ctrl_mutex_);
        ctrl_queue_.push_back(std::move(cmd));
    }
    ctrl_cv_.notify_one();
}

void WorkerHost::CtrlThreadLoop() {
    while (ctrl_running_.load()) {
        CtrlCmd cmd;
        {
            std::unique_lock<std::mutex> lk(ctrl_mutex_);
            ctrl_cv_.wait(lk, [&]() {
                return !ctrl_queue_.empty() || !ctrl_running_.load();
            });
            if (!ctrl_running_.load()) break;
            cmd = std::move(ctrl_queue_.front());
            ctrl_queue_.pop_front();
        }

        if (cmd.kind == CtrlCmdKind::ReconnectAll) {
            RestartNetwork();
        } else if (cmd.kind == CtrlCmdKind::UpdateConfig) {
            ByteReader r(cmd.payload.data(), cmd.payload.size());
            std::string name, key_str, recv_dir;
            uint16_t udp_port = kDefaultUdpPort, tcp_port = kDefaultTcpPort;
            uint8_t mode_u8 = 0;
            uint64_t layout_ver = 0;
            uint32_t order_cnt = 0;
            std::vector<uint64_t> order;
            uint32_t manual_cnt = 0;
            std::vector<std::string> manuals;
            uint8_t enable_sh = 1, avoid_c = 1, share_txt = 1, share_img = 1, share_files = 1, edge_dd = 1;
            uint8_t enable_hk = 1, show_glow = 1, auto_sens = 1;
            int32_t dz = 48, sens_pct = 100;

            if (!r.ReadString(name, 256) || !r.ReadString(key_str, 256) ||
                !r.ReadU16(udp_port) || !r.ReadU16(tcp_port) ||
                !r.ReadU8(mode_u8) || !r.ReadU64(layout_ver) ||
                !r.ReadU32(order_cnt) || order_cnt > kMaxMachines) {
                continue;
            }
            for (uint32_t i = 0; i < order_cnt; ++i) {
                uint64_t id = 0;
                if (!r.ReadU64(id)) break;
                order.push_back(id);
            }
            if (!r.ReadU32(manual_cnt) || manual_cnt > 64) continue;
            for (uint32_t i = 0; i < manual_cnt; ++i) {
                std::string mp;
                if (!r.ReadString(mp, 256)) break;
                manuals.push_back(mp);
            }
            if (!r.ReadU8(enable_sh) || !r.ReadU8(avoid_c) || !r.ReadI32(dz) ||
                !r.ReadU8(share_txt) || !r.ReadU8(share_img) || !r.ReadU8(share_files) ||
                !r.ReadU8(edge_dd) || !r.ReadString(recv_dir, 1024) ||
                !r.ReadU8(enable_hk) || !r.ReadU8(show_glow) ||
                !r.ReadU8(auto_sens) || !r.ReadI32(sens_pct)) {
                continue;
            }

            bool need_restart = false;
            bool name_changed = false;
            {
                std::lock_guard<std::mutex> lk(cfg_mutex_);
                if (cfg_.security_key != key_str || cfg_.udp_port != udp_port || cfg_.tcp_port != tcp_port) {
                    need_restart = true;
                }
                if (cfg_.machine_name != name) {
                    name_changed = true;
                }
                cfg_.machine_name = name;
                cfg_.security_key = key_str;
                cfg_.udp_port = udp_port;
                cfg_.tcp_port = tcp_port;
                cfg_.layout_mode = (mode_u8 == 1) ? LayoutMode::Grid2x2 : LayoutMode::Row1x4;
                cfg_.layout_version = layout_ver;
                cfg_.layout_order = order;
                cfg_.manual_peers = manuals;
                cfg_.enable_sharing = (enable_sh != 0);
                cfg_.avoid_corners = (avoid_c != 0);
                cfg_.corner_deadzone_px = std::clamp(dz, 0, 200);
                cfg_.share_clipboard_text = (share_txt != 0);
                cfg_.share_clipboard_image = (share_img != 0);
                cfg_.share_files = (share_files != 0);
                cfg_.enable_edge_drag_drop = (edge_dd != 0);
                if (!recv_dir.empty()) cfg_.receive_dir = recv_dir;
                cfg_.enable_hotkeys = (enable_hk != 0);
                cfg_.show_focus_glow = (show_glow != 0);
                cfg_.auto_mouse_sensitivity = (auto_sens != 0);
                cfg_.mouse_sensitivity_pct = std::clamp(sens_pct, 50, 200);
                if (need_restart) {
                    master_key_ = crypto::DeriveMasterKey(cfg_.security_key);
                }
            }

            bool layout_changed = false;
            {
                std::lock_guard<std::mutex> lk(layout_mutex_);
                if (layout_ver > layout_.Version()) {
                    layout_.SetMode((mode_u8 == 1) ? LayoutMode::Grid2x2 : LayoutMode::Row1x4);
                    layout_.SetOrder(order);
                    layout_.SetVersion(layout_ver);
                    layout_changed = true;
                }
            }

            SaveConfigToDisk();
            mesh_.UpdateManualPeers(manuals);
            if (name_changed && !need_restart) {
                discovery_.UpdateLocalName(name);
                mesh_.UpdateLocalName(name);
            }
            if (layout_changed && !need_restart) {
                SendLayoutSync(0);
            }
            if (need_restart) {
                RestartNetwork();
            } else {
                SendSnapshot();
            }
        }
    }
}

void WorkerHost::SendLayoutSync(uint64_t target_peer_id) {
    ByteWriter w;
    uint64_t ver = 0;
    LayoutMode mode = LayoutMode::Row1x4;
    std::vector<uint64_t> order;
    {
        std::lock_guard<std::mutex> lk(layout_mutex_);
        ver = layout_.Version();
        mode = layout_.Mode();
        order = layout_.Order();
    }
    if (ver == 0) return;
    w.WriteU64(ver);
    w.WriteU8(mode == LayoutMode::Grid2x2 ? 1 : 0);
    w.WriteU32(static_cast<uint32_t>(order.size()));
    for (uint64_t id : order) w.WriteU64(id);

    if (target_peer_id != 0) {
        mesh_.SendControl(target_peer_id, MsgType::LayoutSync, w.Data().data(), w.Data().size());
    } else {
        mesh_.BroadcastControl(MsgType::LayoutSync, w.Data().data(), w.Data().size());
    }
}

void WorkerHost::ReleaseRemoteAndLocalKeys() {
    auto keys = engine_.TakePressedRemoteKeys();
    for (uint16_t vk : keys) {
        InjectKeyEvent(vk, 0, true, false);
    }
    ReleaseAllModifierKeys();
}

void WorkerHost::ReturnToLocal(const Point2D* explicit_restore) {
    uint64_t prev_target = engine_.GetTargetId();
    if (prev_target != 0 && engine_.GetFocusMode() == FocusMode::ControllingRemote) {
        mesh_.SendControl(prev_target, MsgType::ReleaseAllKeys, nullptr, 0);
        mesh_.SendControl(prev_target, MsgType::FocusLeave, nullptr, 0);
    }
    engine_.ReturnToLocal();
    ReleaseRemoteAndLocalKeys();
    Point2D restore = explicit_restore ? *explicit_restore : saved_cursor_pos_;
    if (!explicit_restore && restore.x == 0 && restore.y == 0) {
        ScreenRect vs = GetVirtualScreenRect();
        restore = Point2D{vs.left + vs.width / 2, vs.top + vs.height / 2};
    }
    {
        std::lock_guard<std::mutex> lk(hook_mutex_);
        if (active_hook_) active_hook_->RequestEndCapture(restore);
    }
    SendSnapshot();
}

bool WorkerHost::SwitchControlTo(uint64_t target_id, Edge exit_edge, double norm_pos) {
    if (target_id == 0) return false;
    saved_cursor_pos_ = GetCursorPosPoint();
    engine_.EnterControllingRemote(target_id);

    auto body = EncodeFocusMsg(OppositeEdge(exit_edge), norm_pos);
    if (!mesh_.SendControl(target_id, MsgType::FocusEnter, body.data(), body.size())) {
        engine_.ReturnToLocalIfControlling(target_id);
        Logger::Instance().Warn("跨屏切换失败：目标设备控制通道不可用。");
        return false;
    }
    SendSnapshot();
    return true;
}

void WorkerHost::TryEnterRemoteSlot(size_t slot_idx) {
    uint64_t target_id = 0;
    uint64_t self_id = 0;
    {
        std::lock_guard<std::mutex> lk(cfg_mutex_);
        self_id = cfg_.machine_id;
    }
    {
        std::lock_guard<std::mutex> lk(layout_mutex_);
        auto slots = layout_.BuildSlots();
        if (slot_idx >= slots.size()) return;
        target_id = slots[slot_idx];
    }
    if (target_id == 0) return;
    if (target_id == self_id) {
        ReturnToLocal();
        return;
    }
    if (!mesh_.IsPeerConnected(target_id)) return;

    uint64_t prev_target = engine_.GetTargetId();
    if (prev_target != 0 && prev_target != target_id && engine_.GetFocusMode() == FocusMode::ControllingRemote) {
        mesh_.SendControl(prev_target, MsgType::ReleaseAllKeys, nullptr, 0);
        mesh_.SendControl(prev_target, MsgType::FocusLeave, nullptr, 0);
    }
    if (SwitchControlTo(target_id, Edge::Right, 0.5)) {
        std::lock_guard<std::mutex> lk(hook_mutex_);
        if (active_hook_) active_hook_->RequestBeginCapture();
    }
}

void WorkerHost::ExecuteHotkey(int cmd) {
    if (cmd >= 1 && cmd <= 4) {
        TryEnterRemoteSlot(static_cast<size_t>(cmd - 1));
    } else if (cmd == 100) {
        // Lock all PCs
        mesh_.BroadcastControl(MsgType::LockScreen, nullptr, 0);
        LockLocalWorkstation();
    } else if (cmd == 101) {
        bool now_enabled = true;
        {
            std::lock_guard<std::mutex> lk(cfg_mutex_);
            cfg_.enable_sharing = !cfg_.enable_sharing;
            now_enabled = cfg_.enable_sharing;
        }
        if (!now_enabled && engine_.GetFocusMode() == FocusMode::ControllingRemote) {
            ReturnToLocal();
        }
        SaveConfigToDisk();
        SendSnapshot();
    }
}

void WorkerHost::HandleMeshMessage(uint64_t peer_id, ChannelType ch, MsgType type, const uint8_t* body, size_t len) {
    AppConfig c;
    {
        std::lock_guard<std::mutex> lk(cfg_mutex_);
        c = cfg_;
    }

    switch (type) {
        case MsgType::MachineMetaUpdate: {
            ByteReader r(body, len);
            ScreenRect sr;
            std::string name;
            if (r.ReadScreenRect(sr) && r.ReadString(name, 256)) {
                std::lock_guard<std::mutex> lk(peers_mutex_);
                auto& p = peers_[peer_id];
                p.id = peer_id;
                p.virtual_screen = sr;
                p.name = name;
                SendSnapshot();
            }
            break;
        }
        case MsgType::LayoutSync: {
            ByteReader r(body, len);
            uint64_t ver = 0;
            uint8_t mode_u8 = 0;
            uint32_t cnt = 0;
            if (!r.ReadU64(ver) || !r.ReadU8(mode_u8) || !r.ReadU32(cnt) || cnt > kMaxMachines) break;
            std::vector<uint64_t> ids;
            bool truncated = false;
            for (uint32_t i = 0; i < cnt; ++i) {
                uint64_t id = 0;
                if (!r.ReadU64(id)) {
                    truncated = true;
                    break;
                }
                ids.push_back(id);
            }
            if (truncated) break;
            bool applied = false;
            {
                std::lock_guard<std::mutex> lk(layout_mutex_);
                applied = layout_.ApplyRemoteLayout(ver, mode_u8 == 1 ? LayoutMode::Grid2x2 : LayoutMode::Row1x4, ids);
            }
            if (applied) {
                SaveConfigToDisk();
                SendSnapshot();
            }
            break;
        }
        case MsgType::LockScreen: {
            LockLocalWorkstation();
            break;
        }
        case MsgType::FocusEnter: {
            Edge entry_edge = Edge::Left;
            double norm_pos = 0.5;
            if (!DecodeFocusMsg(body, len, entry_edge, norm_pos)) break;
            local_screen_ = GetVirtualScreenRect();
            Point2D pt = MapEntryPosition(local_screen_, entry_edge, norm_pos);
            MoveCursorToPointSafe(pt.x, pt.y);
            enter_focus_tick_.store(GetTickCount());
            entry_edge_.store(static_cast<uint8_t>(entry_edge));
            FocusMode prev = engine_.EnterControlledByRemoteEx(peer_id);
            if (prev == FocusMode::ControllingRemote) {
                std::lock_guard<std::mutex> lk(hook_mutex_);
                if (active_hook_) active_hook_->RequestCancelCapture();
            }
            if (c.show_focus_glow && !on_secure_desktop_.load()) {
                ipc_.Send(IpcType::FocusGlow, nullptr, 0);
            }
            SendSnapshot();
            break;
        }
        case MsgType::FocusLeave: {
            if (engine_.ReturnToLocalIfControlledBy(peer_id)) {
                ReleaseRemoteAndLocalKeys();
                SendSnapshot();
            }
            break;
        }
        case MsgType::FocusSwitch: {
            if (!engine_.IsControlling(peer_id)) break;
            Edge exit_edge = Edge::Left;
            double norm_pos = 0.5;
            if (!DecodeFocusMsg(body, len, exit_edge, norm_pos)) break;
            std::optional<uint64_t> next_id;
            {
                std::lock_guard<std::mutex> lk(layout_mutex_);
                next_id = layout_.FindNeighbor(peer_id, exit_edge, GetOnlineIncludingSelf());
            }
            local_screen_ = GetVirtualScreenRect();
            Point2D restore = MapEntryPosition(local_screen_, OppositeEdge(exit_edge), norm_pos);
            if (next_id && *next_id == c.machine_id) {
                ReturnToLocal(&restore);
            } else if (next_id && *next_id != peer_id) {
                mesh_.SendControl(peer_id, MsgType::ReleaseAllKeys, nullptr, 0);
                mesh_.SendControl(peer_id, MsgType::FocusLeave, nullptr, 0);
                engine_.EnterControllingRemote(*next_id);
                auto fe = EncodeFocusMsg(OppositeEdge(exit_edge), norm_pos);
                if (!mesh_.SendControl(*next_id, MsgType::FocusEnter, fe.data(), fe.size())) {
                    ReturnToLocal(&restore);
                } else {
                    SendSnapshot();
                }
            } else {
                ReturnToLocal(&restore);
            }
            break;
        }
        case MsgType::MouseMoveRel: {
            if (!engine_.IsControlledBy(peer_id)) break;
            ByteReader r(body, len);
            int32_t dx = 0, dy = 0;
            if (!r.ReadI32(dx) || !r.ReadI32(dy)) break;

            ScreenRect local_sr = GetVirtualScreenRect();
            local_screen_ = local_sr;

            // Drop anomalous single-frame warp spikes right after entering ControlledByRemote
            DWORD since_enter = GetTickCount() - enter_focus_tick_.load();
            if (since_enter < 150 &&
                (std::abs(dx) > local_sr.width / 4 || std::abs(dy) > local_sr.height / 4)) {
                break;
            }

            ScreenRect ctrl_sr = GetPeerScreen(peer_id);
            ApplyMouseSensitivity(dx, dy, ctrl_sr, local_sr, c.auto_mouse_sensitivity, c.mouse_sensitivity_pct);

            POINT cur{};
            if (GetCursorPos(&cur)) {
                EdgeCrossing ec = CheckEdgeCrossing(local_sr, cur.x, cur.y, dx, dy, c.avoid_corners, c.corner_deadzone_px);
                if (ec.edge != Edge::None) {
                    Edge ent = static_cast<Edge>(entry_edge_.load());
                    if (since_enter < 120 && ec.edge == ent) {
                        break;
                    }
                    std::optional<uint64_t> neighbor;
                    {
                        std::lock_guard<std::mutex> lk(layout_mutex_);
                        neighbor = layout_.FindNeighbor(c.machine_id, ec.edge, GetOnlineIncludingSelf());
                    }
                    if (neighbor.has_value()) {
                        auto fs = EncodeFocusMsg(ec.edge, ec.norm_pos);
                        if (mesh_.SendControl(peer_id, MsgType::FocusSwitch, fs.data(), fs.size())) {
                            engine_.ReturnToLocalIfControlledBy(peer_id);
                            ReleaseRemoteAndLocalKeys();
                            SendSnapshot();
                            break;
                        }
                    }
                }
            }
            InjectMouseMoveRel(dx, dy);
            break;
        }
        case MsgType::MouseButton: {
            if (!engine_.IsControlledBy(peer_id)) break;
            ByteReader r(body, len);
            uint8_t btn = 0, down = 0;
            if (!r.ReadU8(btn) || !r.ReadU8(down)) break;
            InjectMouseButton(static_cast<MouseButtonKind>(btn), down != 0);
            break;
        }
        case MsgType::MouseWheel: {
            if (!engine_.IsControlledBy(peer_id)) break;
            ByteReader r(body, len);
            int32_t delta = 0;
            uint8_t horiz = 0;
            if (!r.ReadI32(delta) || !r.ReadU8(horiz)) break;
            InjectMouseWheel(delta, horiz != 0);
            break;
        }
        case MsgType::KeyEvent: {
            if (!engine_.IsControlledBy(peer_id)) break;
            ByteReader r(body, len);
            uint16_t vk = 0, scan = 0;
            uint8_t is_up = 0, is_ext = 0;
            if (!r.ReadU16(vk) || !r.ReadU16(scan) || !r.ReadU8(is_up) || !r.ReadU8(is_ext)) break;
            if (is_up) engine_.TrackLocalKeyReleased(vk);
            else engine_.TrackLocalKeyPressed(vk);
            InjectKeyEvent(vk, scan, is_up != 0, is_ext != 0);
            break;
        }
        case MsgType::ReleaseAllKeys: {
            if (engine_.IsControlledBy(peer_id)) {
                ReleaseRemoteAndLocalKeys();
            }
            break;
        }
        case MsgType::ClipText: {
            if (on_secure_desktop_.load() || !c.share_clipboard_text) break;
            ipc_.Send(IpcType::ClipTextRemote, body, len);
            break;
        }
        case MsgType::ClipImage: {
            if (on_secure_desktop_.load() || !c.share_clipboard_image) break;
            ipc_.Send(IpcType::ClipImageRemote, body, len);
            break;
        }
        case MsgType::FileClipOffer: {
            if (on_secure_desktop_.load() || !c.share_files) break;
            ByteReader r(body, len);
            uint64_t oid = 0, total_bytes = 0;
            uint32_t total_files = 0, name_cnt = 0;
            if (!r.ReadU64(oid) || !r.ReadU64(total_bytes) || !r.ReadU32(total_files) || !r.ReadU32(name_cnt)) break;
            {
                std::lock_guard<std::mutex> lk(offer_mutex_);
                active_remote_offer_id_ = oid;
                active_remote_offer_peer_ = peer_id;
            }
            has_remote_file_offer_ = true;
            ByteWriter w;
            w.WriteU64(peer_id);
            w.WriteBytes(body, len);
            ipc_.Send(IpcType::FileClipOfferRemote, w.Data().data(), w.Data().size());
            break;
        }
        case MsgType::FileClipClear: {
            if (on_secure_desktop_.load()) break;
            has_remote_file_offer_ = false;
            ipc_.Send(IpcType::FileClipClearRemote, nullptr, 0);
            break;
        }
        case MsgType::FileClipRequest: {
            if (on_secure_desktop_.load() || !c.share_files) break;
            ByteReader r(body, len);
            uint64_t oid = 0;
            if (!r.ReadU64(oid)) break;
            std::vector<std::string> paths;
            {
                std::lock_guard<std::mutex> lk(offer_mutex_);
                if (active_local_offer_id_ == oid) paths = active_local_offer_paths_;
            }
            if (paths.empty()) break;
            uint64_t htid = crypto::RandomUint64();
            std::thread([this, htid, peer_id, paths]() {
                file_sender_.SendFiles(
                    htid, peer_id, FileTransferMode::ClipPaste, paths,
                    [this, peer_id](MsgType mt, const uint8_t* b, size_t l) {
                        return mesh_.SendData(peer_id, mt, b, l);
                    },
                    [this](const FileTransferProgress& p) {
                        ByteWriter pw;
                        pw.WriteU64(p.transfer_id);
                        pw.WriteU64(p.peer_id);
                        pw.WriteU8(p.is_sending ? 1 : 0);
                        pw.WriteU8(static_cast<uint8_t>(p.mode));
                        pw.WriteString(p.current_name);
                        pw.WriteU64(p.bytes_done);
                        pw.WriteU64(p.total_bytes);
                        pw.WriteU32(p.files_done);
                        pw.WriteU32(p.total_files);
                        pw.WriteF64(p.bytes_per_sec);
                        pw.WriteU8(p.finished ? 1 : 0);
                        pw.WriteU8(p.canceled ? 1 : 0);
                        pw.WriteU8(p.failed ? 1 : 0);
                        pw.WriteString(p.error_message);
                        ipc_.Send(IpcType::TransferProgress, pw.Data().data(), pw.Data().size());
                    });
            }).detach();
            break;
        }
        case MsgType::FileTransferStart: {
            if (on_secure_desktop_.load()) break;
            std::string dir = c.receive_dir;
            ByteReader r(body, len);
            uint64_t htid = 0;
            uint8_t mode_u8 = 0;
            if (r.ReadU64(htid) && r.ReadU8(mode_u8) && mode_u8 == 0) {
                dir = GetClipCacheDirUtf8();
                CleanupDirectoryContents(dir);
            }
            file_receiver_.HandleStart(peer_id, body, len, dir);
            break;
        }
        case MsgType::FileEntryHeader:
            file_receiver_.HandleEntryHeader(peer_id, body, len);
            break;
        case MsgType::FileDataChunk:
            file_receiver_.HandleDataChunk(peer_id, body, len);
            break;
        case MsgType::FileEntryEnd:
            file_receiver_.HandleEntryEnd(peer_id, body, len);
            break;
        case MsgType::FileTransferComplete:
            file_receiver_.HandleComplete(peer_id, body, len);
            break;
        case MsgType::FileTransferCancel:
            file_receiver_.HandleCancel(peer_id, body, len);
            break;
        default:
            break;
    }
    (void)ch;
}

void WorkerHost::HandleIpcMessage(IpcType type, const uint8_t* data, size_t len) {
    switch (type) {
        case IpcType::UpdateConfig:
            EnqueueCtrl(CtrlCmdKind::UpdateConfig, data, len);
            break;
        case IpcType::ReconnectAll:
            EnqueueCtrl(CtrlCmdKind::ReconnectAll);
            break;
        case IpcType::ClearLogs:
            Logger::Instance().Clear();
            break;
        case IpcType::LockAll:
            ExecuteHotkey(100);
            break;
        case IpcType::FocusSlot: {
            ByteReader r(data, len);
            uint8_t slot = 0;
            if (r.ReadU8(slot)) TryEnterRemoteSlot(slot);
            break;
        }
        case IpcType::ClipTextLocal: {
            if (!on_secure_desktop_.load()) {
                mesh_.BroadcastControl(MsgType::ClipText, data, len);
            }
            break;
        }
        case IpcType::ClipImageLocal: {
            if (!on_secure_desktop_.load()) {
                auto peers = mesh_.GetOnlinePeers();
                for (const auto& p : peers) {
                    mesh_.SendData(p.id, MsgType::ClipImage, data, len);
                }
            }
            break;
        }
        case IpcType::FileClipOfferLocal: {
            if (on_secure_desktop_.load()) break;
            ByteReader r(data, len);
            uint64_t oid = 0, total_bytes = 0;
            uint32_t total_files = 0, path_cnt = 0;
            if (!r.ReadU64(oid) || !r.ReadU64(total_bytes) || !r.ReadU32(total_files) || !r.ReadU32(path_cnt)) break;
            std::vector<std::string> paths;
            std::vector<std::string> roots;
            for (uint32_t i = 0; i < path_cnt; ++i) {
                std::string p;
                if (!r.ReadString(p, 4096)) break;
                paths.push_back(p);
                size_t slash = p.find_last_of("/\\");
                roots.push_back(slash == std::string::npos ? p : p.substr(slash + 1));
            }
            {
                std::lock_guard<std::mutex> lk(offer_mutex_);
                active_local_offer_id_ = oid;
                active_local_offer_paths_ = paths;
            }
            ByteWriter w;
            w.WriteU64(oid);
            w.WriteU64(total_bytes);
            w.WriteU32(total_files);
            w.WriteU32(static_cast<uint32_t>(roots.size()));
            for (const auto& rn : roots) w.WriteString(rn);
            mesh_.BroadcastControl(MsgType::FileClipOffer, w.Data().data(), w.Data().size());
            break;
        }
        case IpcType::FileClipClearLocal: {
            mesh_.BroadcastControl(MsgType::FileClipClear, nullptr, 0);
            break;
        }
        case IpcType::SetRemoteOfferActive: {
            ByteReader r(data, len);
            uint8_t active = 0;
            if (r.ReadU8(active)) {
                has_remote_file_offer_ = (active != 0);
            }
            break;
        }
        case IpcType::FileClipRequestPull: {
            has_remote_file_offer_ = false;
            ByteReader r(data, len);
            uint64_t oid = 0, peer_id = 0;
            if (!r.ReadU64(oid) || !r.ReadU64(peer_id)) break;
            ByteWriter w;
            w.WriteU64(oid);
            mesh_.SendControl(peer_id, MsgType::FileClipRequest, w.Data().data(), w.Data().size());
            break;
        }
        case IpcType::EdgeDragSend: {
            ByteReader r(data, len);
            uint64_t peer_id = 0;
            uint32_t cnt = 0;
            if (!r.ReadU64(peer_id) || !r.ReadU32(cnt) || cnt > 4096) break;
            std::vector<std::string> paths;
            for (uint32_t i = 0; i < cnt; ++i) {
                std::string p;
                if (!r.ReadString(p, 4096)) break;
                paths.push_back(p);
            }
            if (paths.empty()) break;
            uint64_t htid = crypto::RandomUint64();
            std::thread([this, htid, peer_id, paths]() {
                file_sender_.SendFiles(
                    htid, peer_id, FileTransferMode::DragDrop, paths,
                    [this, peer_id](MsgType mt, const uint8_t* b, size_t l) {
                        return mesh_.SendData(peer_id, mt, b, l);
                    },
                    [this](const FileTransferProgress& p) {
                        ByteWriter pw;
                        pw.WriteU64(p.transfer_id);
                        pw.WriteU64(p.peer_id);
                        pw.WriteU8(p.is_sending ? 1 : 0);
                        pw.WriteU8(static_cast<uint8_t>(p.mode));
                        pw.WriteString(p.current_name);
                        pw.WriteU64(p.bytes_done);
                        pw.WriteU64(p.total_bytes);
                        pw.WriteU32(p.files_done);
                        pw.WriteU32(p.total_files);
                        pw.WriteF64(p.bytes_per_sec);
                        pw.WriteU8(p.finished ? 1 : 0);
                        pw.WriteU8(p.canceled ? 1 : 0);
                        pw.WriteU8(p.failed ? 1 : 0);
                        pw.WriteString(p.error_message);
                        ipc_.Send(IpcType::TransferProgress, pw.Data().data(), pw.Data().size());
                    });
            }).detach();
            break;
        }
        case IpcType::CancelTransfer: {
            ByteReader r(data, len);
            uint64_t htid = 0;
            if (r.ReadU64(htid)) {
                file_sender_.Cancel(htid);
                file_receiver_.CancelActive(htid);
            }
            break;
        }
        default:
            break;
    }
}

void WorkerHost::SendSnapshot() {
    if (!ipc_.IsConnected()) return;
    AppConfig c;
    {
        std::lock_guard<std::mutex> lk(cfg_mutex_);
        c = cfg_;
    }
    LayoutMode mode;
    uint64_t lver = 0;
    std::vector<uint64_t> order;
    {
        std::lock_guard<std::mutex> lk(layout_mutex_);
        mode = layout_.Mode();
        lver = layout_.Version();
        order = layout_.Order();
    }

    auto ips = net::GetLocalIPv4Addresses();
    std::string ip_str = ips.empty() ? "127.0.0.1" : JoinStrings(ips, ", ");

    std::vector<MachineInfo> plist;
    {
        std::lock_guard<std::mutex> lk(peers_mutex_);
        for (const auto& kv : peers_) plist.push_back(kv.second);
    }

    ByteWriter w;
    w.WriteU64(c.machine_id);
    w.WriteString(c.machine_name);
    w.WriteString(c.security_key);
    w.WriteString(ip_str);
    w.WriteU16(c.udp_port);
    w.WriteU16(c.tcp_port);
    w.WriteU8(mode == LayoutMode::Grid2x2 ? 1 : 0);
    w.WriteU64(lver);
    w.WriteU32(static_cast<uint32_t>(order.size()));
    for (uint64_t id : order) w.WriteU64(id);
    w.WriteU8(static_cast<uint8_t>(engine_.GetFocusMode()));
    w.WriteU64(engine_.GetTargetId());
    w.WriteU64(engine_.GetControllerId());
    w.WriteU8(c.enable_sharing ? 1 : 0);
    w.WriteU8(auth_mismatch_seen_.load() ? 1 : 0);
    w.WriteU8(on_secure_desktop_.load() ? 1 : 0);
    w.WriteU32(static_cast<uint32_t>(plist.size()));
    for (const auto& p : plist) {
        w.WriteU64(p.id);
        w.WriteString(p.name);
        w.WriteString(p.ip);
        w.WriteU16(p.port);
        w.WriteU8(p.online ? 1 : 0);
        w.WriteU8(p.auth_ok ? 1 : 0);
        w.WriteScreenRect(p.virtual_screen);
    }
    ipc_.Send(IpcType::Snapshot, w.Data().data(), w.Data().size());
}

void WorkerHost::CheckNetworkChange() {
    auto ips = net::GetLocalIPv4Addresses();
    std::string key = JoinStrings(ips, ",");
    if (last_snap_ips_.empty()) {
        last_snap_ips_ = key;
        return;
    }
    if (key != last_snap_ips_) {
        last_snap_ips_ = key;
        Logger::Instance().Info("检测到本地网络 IP 变化 (" + key + ")，正在刷新广播...");
        discovery_.SendBroadcastNow();
        SendSnapshot();
    }
}

void WorkerHost::StartDesktopMonitor() {
    current_desktop_ = GetActiveDesktopName();
    on_secure_desktop_ = IsSecureDesktopName(current_desktop_);
    SwitchHookDesktop(current_desktop_);

    desk_monitor_thread_ = std::thread([this]() {
        while (running_.load()) {
            Sleep(400);
            if (!running_.load()) break;
            std::string name = GetActiveDesktopName();
            if (name != current_desktop_) {
                current_desktop_ = name;
                on_secure_desktop_ = IsSecureDesktopName(name);
                Logger::Instance().Info("桌面切换至: " + name + (on_secure_desktop_.load() ? "（安全锁屏模式，已禁用剪贴板/文件）" : ""));
                SwitchHookDesktop(name);
                SendSnapshot();
            }
        }
    });
}

void WorkerHost::StopDesktopMonitor() {
    if (desk_monitor_thread_.joinable()) desk_monitor_thread_.join();
    if (hook_stop_) hook_stop_->store(true);
    DWORD htid = hook_tid_.load();
    if (htid != 0) PostThreadMessageW(htid, WM_QUIT, 0, 0);
    if (hook_thread_.joinable()) hook_thread_.join();
    delete hook_stop_;
    hook_stop_ = nullptr;
}

void WorkerHost::SwitchHookDesktop(const std::string& desktop_name) {
    if (hook_stop_) hook_stop_->store(true);
    DWORD old_tid = hook_tid_.load();
    if (old_tid != 0) PostThreadMessageW(old_tid, WM_QUIT, 0, 0);
    if (hook_thread_.joinable()) hook_thread_.join();
    delete hook_stop_;
    hook_stop_ = new std::atomic<bool>(false);
    hook_tid_.store(0);
    hook_thread_ = std::thread(&WorkerHost::HookThreadMain, this, desktop_name, hook_stop_, &hook_tid_);
}

void WorkerHost::HookThreadMain(const std::string& desktop_name, std::atomic<bool>* stop_flag, std::atomic<DWORD>* out_tid) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    out_tid->store(GetCurrentThreadId());

    HDESK desk = OpenDesktopW(Utf8ToWide(desktop_name).c_str(), 0, FALSE,
                              DESKTOP_READOBJECTS | DESKTOP_CREATEWINDOW | DESKTOP_WRITEOBJECTS |
                              DESKTOP_HOOKCONTROL | DESKTOP_SWITCHDESKTOP | DESKTOP_JOURNALRECORD | DESKTOP_JOURNALPLAYBACK);
    if (!desk) {
        desk = OpenInputDesktop(0, FALSE, MAXIMUM_ALLOWED);
    }
    if (desk) {
        SetThreadDesktop(desk);
    }

    InputHook hook;
    HookCallbacks cb;
    cb.is_sharing_enabled = [this]() {
        std::lock_guard<std::mutex> lk(cfg_mutex_);
        return cfg_.enable_sharing;
    };
    cb.is_hotkeys_enabled = [this]() {
        std::lock_guard<std::mutex> lk(cfg_mutex_);
        return cfg_.enable_hotkeys;
    };
    cb.is_avoid_corners = [this]() {
        std::lock_guard<std::mutex> lk(cfg_mutex_);
        return cfg_.avoid_corners;
    };
    cb.get_corner_deadzone = [this]() {
        std::lock_guard<std::mutex> lk(cfg_mutex_);
        return cfg_.corner_deadzone_px;
    };
    cb.is_controlling_remote = [this]() {
        return engine_.GetFocusMode() == FocusMode::ControllingRemote;
    };
    cb.is_controlled_by_remote = [this]() {
        return engine_.GetFocusMode() == FocusMode::ControlledByRemote;
    };
    cb.on_local_edge_cross = [this](Edge edge, double norm_pos, bool is_left_dragging) -> bool {
        AppConfig c;
        {
            std::lock_guard<std::mutex> lk(cfg_mutex_);
            c = cfg_;
        }
        std::optional<uint64_t> neighbor;
        {
            std::lock_guard<std::mutex> lk(layout_mutex_);
            neighbor = layout_.FindNeighbor(c.machine_id, edge, GetOnlineIncludingSelf());
        }
        if (!neighbor.has_value()) return false;
        if (is_left_dragging && c.enable_edge_drag_drop && c.share_files && !on_secure_desktop_.load()) {
            ByteWriter w;
            w.WriteU64(*neighbor);
            ipc_.Send(IpcType::EdgeDragDetected, w.Data().data(), w.Data().size());
        }
        return SwitchControlTo(*neighbor, edge, norm_pos);
    };
    cb.on_remote_mouse_rel = [this](int32_t dx, int32_t dy) {
        uint64_t target = engine_.GetTargetId();
        if (target == 0) return;
        ByteWriter w;
        w.WriteI32(dx);
        w.WriteI32(dy);
        mesh_.SendControl(target, MsgType::MouseMoveRel, w.Data().data(), w.Data().size());
    };
    cb.on_remote_mouse_button = [this](MouseButtonKind btn, bool is_down) {
        uint64_t target = engine_.GetTargetId();
        if (target == 0) return;
        ByteWriter w;
        w.WriteU8(static_cast<uint8_t>(btn));
        w.WriteU8(is_down ? 1 : 0);
        mesh_.SendControl(target, MsgType::MouseButton, w.Data().data(), w.Data().size());
    };
    cb.on_remote_mouse_wheel = [this](int32_t delta, bool horizontal) {
        uint64_t target = engine_.GetTargetId();
        if (target == 0) return;
        ByteWriter w;
        w.WriteI32(delta);
        w.WriteU8(horizontal ? 1 : 0);
        mesh_.SendControl(target, MsgType::MouseWheel, w.Data().data(), w.Data().size());
    };
    cb.on_remote_key = [this](uint16_t vk, uint16_t scan, bool is_up, bool is_ext) {
        uint64_t target = engine_.GetTargetId();
        if (target == 0) return;
        ByteWriter w;
        w.WriteU16(vk);
        w.WriteU16(scan);
        w.WriteU8(is_up ? 1 : 0);
        w.WriteU8(is_ext ? 1 : 0);
        mesh_.SendControl(target, MsgType::KeyEvent, w.Data().data(), w.Data().size());
    };
    cb.on_emergency_escape = [this]() {
        ReturnToLocal();
    };
    cb.on_hotkey_action = [this](int cmd) {
        ExecuteHotkey(cmd);
    };
    cb.on_local_paste_key = [this]() -> bool {
        if (!has_remote_file_offer_.load() || on_secure_desktop_.load()) return false;
        ipc_.Send(IpcType::PasteKeyPressed, nullptr, 0);
        return true;
    };

    if (!hook.Start(hinst_, cb)) {
        Logger::Instance().Warn("安装全局键鼠钩子失败 (desktop=" + desktop_name +
                                ", mouse_err=" + std::to_string(hook.LastMouseHookError()) +
                                ", kbd_err=" + std::to_string(hook.LastKbdHookError()) + ")");
    } else if (!hook.IsRawInputRegistered()) {
        Logger::Instance().Warn("Raw Input 注册失败 (desktop=" + desktop_name + ")，已启用边缘推挤兜底检测。");
    }
    {
        std::lock_guard<std::mutex> lk(hook_mutex_);
        active_hook_ = &hook;
    }

    MSG msg{};
    while (!stop_flag->load() && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    {
        std::lock_guard<std::mutex> lk(hook_mutex_);
        if (active_hook_ == &hook) active_hook_ = nullptr;
    }
    hook.Stop();
    if (desk) CloseDesktop(desk);
}

int WorkerHost::Run() {
    g_worker = this;
    InitDpiAwareness();
    net::InitSockets();
    CleanupDirectoryContents(GetClipCacheDirUtf8());

    LoadConfigFromDisk();
    Logger::Instance().SetListener([this](const std::string& line) {
        ipc_.Send(IpcType::LogLine, reinterpret_cast<const uint8_t*>(line.data()), line.size());
    });

    file_receiver_.SetCallbacks(
        [this](const FileTransferProgress& p) {
            ByteWriter pw;
            pw.WriteU64(p.transfer_id);
            pw.WriteU64(p.peer_id);
            pw.WriteU8(p.is_sending ? 1 : 0);
            pw.WriteU8(static_cast<uint8_t>(p.mode));
            pw.WriteString(p.current_name);
            pw.WriteU64(p.bytes_done);
            pw.WriteU64(p.total_bytes);
            pw.WriteU32(p.files_done);
            pw.WriteU32(p.total_files);
            pw.WriteF64(p.bytes_per_sec);
            pw.WriteU8(p.finished ? 1 : 0);
            pw.WriteU8(p.canceled ? 1 : 0);
            pw.WriteU8(p.failed ? 1 : 0);
            pw.WriteString(p.error_message);
            ipc_.Send(IpcType::TransferProgress, pw.Data().data(), pw.Data().size());
        },
        [this](const FileTransferProgress& p) {
            ByteWriter pw;
            pw.WriteU64(p.transfer_id);
            pw.WriteU64(p.peer_id);
            pw.WriteU8(p.is_sending ? 1 : 0);
            pw.WriteU8(static_cast<uint8_t>(p.mode));
            pw.WriteU8(p.finished ? 1 : 0);
            pw.WriteU8(p.canceled ? 1 : 0);
            pw.WriteU8(p.failed ? 1 : 0);
            pw.WriteString(p.error_message);
            pw.WriteString(p.target_dir);
            pw.WriteU32(static_cast<uint32_t>(p.output_paths.size()));
            for (const auto& op : p.output_paths) pw.WriteString(op);
            ipc_.Send(IpcType::TransferComplete, pw.Data().data(), pw.Data().size());
        });

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hinst_;
    wc.lpszClassName = L"BorderlessKVMWorkerWnd";
    RegisterClassExW(&wc);
    hwnd_ = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, nullptr, nullptr, hinst_, nullptr);
    SetTimer(hwnd_, kWorkerTimerId, 500, nullptr);

    running_ = true;
    ctrl_running_ = true;
    ctrl_thread_ = std::thread(&WorkerHost::CtrlThreadLoop, this);

    ipc_.Start(
        [this](IpcType t, const uint8_t* d, size_t l) { HandleIpcMessage(t, d, l); },
        [this]() { SendSnapshot(); },
        nullptr);

    StartNetwork();
    StartDesktopMonitor();

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    running_ = false;
    StopDesktopMonitor();
    StopNetwork();
    ipc_.Stop();
    ctrl_running_ = false;
    ctrl_cv_.notify_all();
    if (ctrl_thread_.joinable()) ctrl_thread_.join();
    if (hwnd_) {
        KillTimer(hwnd_, kWorkerTimerId);
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
    net::CleanupSockets();
    g_worker = nullptr;
    return 0;
}

} // namespace

int RunWorkerMain(HINSTANCE hinst) {
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Global\\BorderlessKVM_Worker_Instance");
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(mutex);
        return 0;
    }
    WorkerHost host(hinst);
    int rc = host.Run();
    if (mutex) CloseHandle(mutex);
    return rc;
}

} // namespace win
} // namespace bkvm
