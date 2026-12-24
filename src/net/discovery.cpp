#include "net/discovery.h"
#include "core/protocol.h"

#include <chrono>
#include <cstring>
#include <ctime>

#ifndef _WIN32
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#endif

namespace bkvm {
namespace net {

DiscoveryService::~DiscoveryService() {
    Stop();
}

bool DiscoveryService::Start(
    uint64_t local_id,
    const std::string& local_name,
    uint16_t udp_port,
    uint16_t tcp_port,
    const ScreenRect& local_screen,
    const crypto::Key32& master_key,
    PeerDiscoveredFn on_peer) {
    Stop();

    local_id_ = local_id;
    local_name_ = local_name;
    udp_port_ = udp_port;
    tcp_port_ = tcp_port;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        local_screen_ = local_screen;
        master_key_ = master_key;
        on_peer_ = std::move(on_peer);
        peers_.clear();
    }

    sock_ = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock_ == kInvalidSocket) return false;

    SetReuseAddr(sock_, true);
    int bcast = 1;
    setsockopt(sock_, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&bcast), sizeof(bcast));

    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(udp_port_);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(sock_, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != 0) {
        CloseSocket(sock_);
        sock_ = kInvalidSocket;
        return false;
    }

    running_ = true;
    trigger_send_ = true;
    thread_ = std::thread(&DiscoveryService::RunLoop, this);
    return true;
}

void DiscoveryService::Stop() {
    running_ = false;
    if (sock_ != kInvalidSocket) {
        CloseSocket(sock_);
        sock_ = kInvalidSocket;
    }
    if (thread_.joinable()) {
        thread_.join();
    }
}

void DiscoveryService::SetInviteCallback(InviteReceivedFn on_invite) {
    std::lock_guard<std::mutex> lock(state_mutex_);
    on_invite_ = std::move(on_invite);
}

void DiscoveryService::UpdateLocalScreen(const ScreenRect& screen) {
    std::lock_guard<std::mutex> lock(state_mutex_);
    local_screen_ = screen;
}

void DiscoveryService::UpdateLocalName(const std::string& name) {
    std::lock_guard<std::mutex> lock(state_mutex_);
    local_name_ = name;
    trigger_send_ = true;
}

void DiscoveryService::UpdateMasterKey(const crypto::Key32& master_key) {
    std::lock_guard<std::mutex> lock(state_mutex_);
    master_key_ = master_key;
    trigger_send_ = true;
}

void DiscoveryService::SendBroadcastNow() {
    trigger_send_ = true;
}

void DiscoveryService::StartGroupInviteBroadcast(
    uint64_t invite_id,
    const std::string& security_key,
    uint32_t duration_ms,
    const std::vector<std::string>& extra_targets) {
    if (invite_id == 0 || security_key.empty()) return;
    std::lock_guard<std::mutex> lock(state_mutex_);
    active_invite_id_ = invite_id;
    active_invite_key_ = security_key;
    invite_extra_targets_ = extra_targets;
    invite_until_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(duration_ms);
    trigger_invite_ = true;
}

void DiscoveryService::StopGroupInviteBroadcast() {
    std::lock_guard<std::mutex> lock(state_mutex_);
    active_invite_id_ = 0;
    active_invite_key_.clear();
    invite_extra_targets_.clear();
    invite_until_ = std::chrono::steady_clock::time_point{};
    trigger_invite_ = false;
}

void DiscoveryService::RemovePeer(uint64_t machine_id) {
    std::lock_guard<std::mutex> lock(state_mutex_);
    peers_.erase(machine_id);
}

void DiscoveryService::ClearPeers() {
    std::lock_guard<std::mutex> lock(state_mutex_);
    peers_.clear();
}

std::vector<DiscoveredPeer> DiscoveryService::GetDiscoveredPeers() const {
    std::lock_guard<std::mutex> lock(state_mutex_);
    std::vector<DiscoveredPeer> out;
    auto now = std::chrono::steady_clock::now();
    for (const auto& kv : peers_) {
        if (std::chrono::duration_cast<std::chrono::seconds>(now - kv.second.last_seen).count() <= 12) {
            out.push_back(kv.second);
        }
    }
    return out;
}

void DiscoveryService::SendBeacon() {
    if (sock_ == kInvalidSocket) return;
    DiscoveryBeacon b;
    b.tcp_port = tcp_port_;
    b.machine_id = local_id_;
    b.timestamp_sec = static_cast<uint64_t>(std::time(nullptr));
    crypto::Key32 key;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        b.name_utf8 = local_name_;
        b.virtual_screen = local_screen_;
        key = master_key_;
    }

    std::vector<uint8_t> pkt = EncodeDiscoveryBeacon(b, key);
    auto bcast_addrs = GetBroadcastAddresses();
    for (const auto& ip : bcast_addrs) {
        struct sockaddr_in dst{};
        dst.sin_family = AF_INET;
        dst.sin_port = htons(udp_port_);
        dst.sin_addr.s_addr = inet_addr(ip.c_str());
        sendto(sock_, reinterpret_cast<const char*>(pkt.data()), static_cast<int>(pkt.size()), 0,
               reinterpret_cast<struct sockaddr*>(&dst), sizeof(dst));
    }
}

void DiscoveryService::SendGroupInvite() {
    if (sock_ == kInvalidSocket) return;
    GroupInvitePacket pkt;
    std::vector<std::string> extras;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        if (active_invite_id_ == 0 || active_invite_key_.empty()) return;
        pkt.tcp_port = tcp_port_;
        pkt.machine_id = local_id_;
        pkt.invite_id = active_invite_id_;
        pkt.timestamp_sec = static_cast<uint64_t>(std::time(nullptr));
        pkt.sender_name_utf8 = local_name_;
        pkt.security_key = active_invite_key_;
        extras = invite_extra_targets_;
    }

    std::vector<uint8_t> bytes = EncodeGroupInvitePacket(pkt);
    if (bytes.empty()) return;

    auto send_to_ip = [&](const std::string& ip) {
        if (ip.empty()) return;
        struct sockaddr_in dst{};
        dst.sin_family = AF_INET;
        dst.sin_port = htons(udp_port_);
        dst.sin_addr.s_addr = inet_addr(ip.c_str());
        if (dst.sin_addr.s_addr == INADDR_NONE && ip != "255.255.255.255") return;
        sendto(sock_, reinterpret_cast<const char*>(bytes.data()), static_cast<int>(bytes.size()), 0,
               reinterpret_cast<struct sockaddr*>(&dst), sizeof(dst));
    };

    for (const auto& ip : GetBroadcastAddresses()) {
        send_to_ip(ip);
    }
    for (const auto& spec : extras) {
        std::string host;
        uint16_t port = tcp_port_;
        if (ParseHostPort(spec, tcp_port_, host, port)) {
            send_to_ip(host);
        }
    }
}

void DiscoveryService::RunLoop() {
    auto last_beacon = std::chrono::steady_clock::now() - std::chrono::seconds(10);
    auto last_invite = std::chrono::steady_clock::now() - std::chrono::seconds(10);
    uint8_t buf[2048];

    while (running_.load()) {
        auto now = std::chrono::steady_clock::now();
        if (trigger_send_.exchange(false) ||
            std::chrono::duration_cast<std::chrono::milliseconds>(now - last_beacon).count() >= 2000) {
            SendBeacon();
            last_beacon = now;
        }

        bool invite_active = false;
        {
            std::lock_guard<std::mutex> lock(state_mutex_);
            if (active_invite_id_ != 0) {
                if (now <= invite_until_) {
                    invite_active = true;
                } else {
                    active_invite_id_ = 0;
                    active_invite_key_.clear();
                    invite_extra_targets_.clear();
                }
            }
        }
        if (invite_active &&
            (trigger_invite_.exchange(false) ||
             std::chrono::duration_cast<std::chrono::milliseconds>(now - last_invite).count() >= 800)) {
            SendGroupInvite();
            last_invite = now;
        }

        SocketHandle s = sock_;
        if (s == kInvalidSocket) break;
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(s, &rfds);
        struct timeval tv{};
        tv.tv_sec = 0;
        tv.tv_usec = 250000;

        int sel = select(static_cast<int>(s) + 1, &rfds, nullptr, nullptr, &tv);
        if (sel > 0 && FD_ISSET(s, &rfds)) {
            struct sockaddr_in src{};
#ifdef _WIN32
            int srclen = sizeof(src);
#else
            socklen_t srclen = sizeof(src);
#endif
            int n = recvfrom(s, reinterpret_cast<char*>(buf), sizeof(buf), 0,
                             reinterpret_cast<struct sockaddr*>(&src), &srclen);
            if (n >= 4) {
                uint32_t magic = uint32_t(buf[0]) | (uint32_t(buf[1]) << 8) |
                                 (uint32_t(buf[2]) << 16) | (uint32_t(buf[3]) << 24);
                const char* ip_cstr = inet_ntoa(src.sin_addr);
                if (!ip_cstr) continue;

                if (magic == kInviteMagic) {
                    InviteReceivedFn icb;
                    {
                        std::lock_guard<std::mutex> lock(state_mutex_);
                        icb = on_invite_;
                    }
                    GroupInvitePacket invite;
                    if (DecodeGroupInvitePacket(buf, static_cast<size_t>(n), invite)) {
                        if (invite.machine_id != local_id_ && icb) {
                            icb(invite, ip_cstr);
                        }
                    }
                    continue;
                }

                crypto::Key32 key;
                PeerDiscoveredFn cb;
                {
                    std::lock_guard<std::mutex> lock(state_mutex_);
                    key = master_key_;
                    cb = on_peer_;
                }
                DiscoveryBeacon beacon;
                bool auth_ok = false;
                if (DecodeDiscoveryBeacon(buf, static_cast<size_t>(n), key, beacon, auth_ok)) {
                    if (beacon.machine_id == local_id_) continue;

                    DiscoveredPeer dp;
                    dp.machine_id = beacon.machine_id;
                    dp.name = beacon.name_utf8;
                    dp.ip = ip_cstr;
                    dp.tcp_port = beacon.tcp_port;
                    dp.virtual_screen = beacon.virtual_screen;
                    dp.auth_ok = auth_ok;
                    dp.last_seen = std::chrono::steady_clock::now();
                    {
                        std::lock_guard<std::mutex> lock(state_mutex_);
                        peers_[dp.machine_id] = dp;
                    }
                    if (cb) cb(dp);
                }
            }
        }

        // Expire stale peers
        std::lock_guard<std::mutex> lock(state_mutex_);
        auto check_now = std::chrono::steady_clock::now();
        for (auto it = peers_.begin(); it != peers_.end(); ) {
            if (std::chrono::duration_cast<std::chrono::seconds>(check_now - it->second.last_seen).count() > 12) {
                it = peers_.erase(it);
            } else {
                ++it;
            }
        }
    }
}

} // namespace net
} // namespace bkvm
