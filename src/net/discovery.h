#pragma once

#include "core/crypto.h"
#include "core/protocol.h"
#include "core/types.h"
#include "net/socket_util.h"

#include <atomic>
#include <chrono>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace bkvm {
namespace net {

struct DiscoveredPeer {
    uint64_t machine_id = 0;
    std::string name;
    std::string ip;
    uint16_t tcp_port = kDefaultTcpPort;
    ScreenRect virtual_screen;
    bool auth_ok = false;
    std::chrono::steady_clock::time_point last_seen;
};

class DiscoveryService {
public:
    using PeerDiscoveredFn = std::function<void(const DiscoveredPeer& peer)>;
    using InviteReceivedFn = std::function<void(const GroupInvitePacket& invite, const std::string& from_ip)>;

    DiscoveryService() = default;
    ~DiscoveryService();

    bool Start(
        uint64_t local_id,
        const std::string& local_name,
        uint16_t udp_port,
        uint16_t tcp_port,
        const ScreenRect& local_screen,
        const crypto::Key32& master_key,
        PeerDiscoveredFn on_peer);

    void Stop();
    void SetInviteCallback(InviteReceivedFn on_invite);
    void UpdateLocalScreen(const ScreenRect& screen);
    void UpdateLocalName(const std::string& name);
    void UpdateMasterKey(const crypto::Key32& master_key);
    void SendBroadcastNow();
    void StartGroupInviteBroadcast(
        uint64_t invite_id,
        const std::string& security_key,
        uint32_t duration_ms = 25000,
        const std::vector<std::string>& extra_targets = {});
    void StopGroupInviteBroadcast();
    void RemovePeer(uint64_t machine_id);
    void ClearPeers();

    std::vector<DiscoveredPeer> GetDiscoveredPeers() const;

private:
    void RunLoop();
    void SendBeacon();
    void SendGroupInvite();

    std::atomic<bool> running_{false};
    std::atomic<bool> trigger_send_{false};
    std::atomic<bool> trigger_invite_{false};
    std::thread thread_;
    SocketHandle sock_ = kInvalidSocket;

    uint64_t local_id_ = 0;
    std::string local_name_;
    uint16_t udp_port_ = kDefaultUdpPort;
    uint16_t tcp_port_ = kDefaultTcpPort;

    mutable std::mutex state_mutex_;
    ScreenRect local_screen_;
    crypto::Key32 master_key_{};
    std::unordered_map<uint64_t, DiscoveredPeer> peers_;
    PeerDiscoveredFn on_peer_;
    InviteReceivedFn on_invite_;

    uint64_t active_invite_id_ = 0;
    std::string active_invite_key_;
    std::vector<std::string> invite_extra_targets_;
    std::chrono::steady_clock::time_point invite_until_{};
};

} // namespace net
} // namespace bkvm
