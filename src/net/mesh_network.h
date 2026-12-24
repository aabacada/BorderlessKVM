#pragma once

#include "core/crypto.h"
#include "core/protocol.h"
#include "core/types.h"
#include "net/socket_util.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace bkvm {
namespace net {

struct MeshCallbacks {
    std::function<void(const MachineInfo& peer)> on_peer_connected;
    std::function<void(uint64_t peer_id)> on_peer_disconnected;
    std::function<void(uint64_t peer_id, ChannelType ch, MsgType type, const uint8_t* body, size_t len)> on_message;
    std::function<void(const std::string& ip, uint16_t port)> on_auth_failed;
};

class MeshNetwork {
public:
    MeshNetwork() = default;
    ~MeshNetwork();

    bool Start(
        uint64_t local_id,
        const std::string& local_name,
        uint16_t tcp_port,
        const ScreenRect& local_screen,
        const crypto::Key32& master_key,
        const std::vector<std::string>& manual_peers,
        MeshCallbacks callbacks,
        uint16_t* out_bound_port = nullptr);

    void Stop();

    void UpdateLocalScreen(const ScreenRect& screen);
    void UpdateLocalName(const std::string& name);
    void UpdateManualPeers(const std::vector<std::string>& manual_peers);

    // Non-blocking enqueue on low-latency Control channel
    bool SendControl(uint64_t peer_id, MsgType type, const uint8_t* body, size_t len);
    bool SendControl(uint64_t peer_id, MsgType type, const std::vector<uint8_t>& body) {
        return SendControl(peer_id, type, body.data(), body.size());
    }
    void BroadcastControl(MsgType type, const uint8_t* body, size_t len);

    // Synchronous encrypted send on separate Data channel (opens on demand if needed)
    bool SendData(uint64_t peer_id, MsgType type, const uint8_t* body, size_t len);
    bool SendData(uint64_t peer_id, MsgType type, const std::vector<uint8_t>& body) {
        return SendData(peer_id, type, body.data(), body.size());
    }

    // Initiates outbound Control connection if not already connected
    void ConnectToPeer(const std::string& host, uint16_t port, uint64_t expected_id = 0);
    void DisconnectPeer(uint64_t peer_id);
    void DisconnectAll();

    std::vector<MachineInfo> GetOnlinePeers() const;
    bool IsPeerConnected(uint64_t peer_id) const;
    uint16_t BoundPort() const { return bound_port_; }

private:
    struct OutgoingFrame {
        MsgType type;
        std::vector<uint8_t> body;
    };

    struct Connection {
        std::atomic<bool> alive{true};
        std::atomic<bool> stopping{false};
        std::atomic<SocketHandle> sock{kInvalidSocket};
        ChannelType channel_type = ChannelType::Control;
        uint64_t peer_id = 0;
        std::string peer_ip;
        uint16_t peer_tcp_port = kDefaultTcpPort;
        std::string peer_name;
        ScreenRect peer_screen;
        bool initiated_by_local = false;

        EncryptedChannel channel;
        std::mutex send_mutex;
        std::mutex queue_mutex;
        std::condition_variable queue_cv;
        std::deque<OutgoingFrame> send_queue;
        std::atomic<std::chrono::steady_clock::time_point::rep> last_recv_ns{0};

        std::thread recv_thread;
        std::thread send_thread;

        ~Connection();
        void Shutdown();
    };

    void AcceptLoop();
    void MaintenanceLoop();
    void HandleAcceptedSocket(SocketHandle sock, const std::string& remote_ip);
    std::shared_ptr<Connection> EstablishOutbound(const std::string& host, uint16_t port, ChannelType ch, std::string* out_err = nullptr);
    bool RunServerHandshake(SocketHandle sock, const std::string& remote_ip, std::shared_ptr<Connection>& out_conn);
    bool RunClientHandshake(SocketHandle sock, const std::string& remote_ip, ChannelType ch, std::shared_ptr<Connection>& out_conn);

    void RegisterConnection(std::shared_ptr<Connection> conn);
    void StartConnectionThreads(std::shared_ptr<Connection> conn);
    void ConnectionRecvLoop(std::shared_ptr<Connection> conn);
    void ConnectionSendLoop(std::shared_ptr<Connection> conn);
    void OnConnectionClosed(std::shared_ptr<Connection> conn);
    std::shared_ptr<Connection> EnsureDataConnection(uint64_t peer_id);

    std::atomic<bool> running_{false};
    std::atomic<bool> stopping_{false};
    SocketHandle listen_sock_ = kInvalidSocket;
    uint16_t bound_port_ = 0;

    uint64_t local_id_ = 0;
    std::string local_name_;
    crypto::Key32 master_key_{};
    MeshCallbacks callbacks_;

    mutable std::mutex state_mutex_;
    ScreenRect local_screen_;
    std::vector<std::string> manual_peers_;
    std::unordered_map<uint64_t, std::shared_ptr<Connection>> control_conns_;
    std::unordered_map<uint64_t, std::shared_ptr<Connection>> data_conns_;
    std::vector<std::shared_ptr<Connection>> retired_conns_;

    std::mutex data_dial_mutex_;
    std::mutex connecting_mutex_;
    std::unordered_map<uint64_t, bool> connecting_ids_;
    std::unordered_map<uint64_t, std::chrono::steady_clock::time_point> asymmetric_seen_at_;

    std::mutex maint_mutex_;
    std::condition_variable maint_cv_;

    std::thread accept_thread_;
    std::thread maint_thread_;
    std::vector<std::thread> handshake_threads_;
    std::mutex hs_mutex_;
};

} // namespace net
} // namespace bkvm
