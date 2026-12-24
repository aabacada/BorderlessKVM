#include "net/mesh_network.h"

#include <algorithm>
#include <cstring>

#ifndef _WIN32
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#endif

namespace bkvm {
namespace net {

namespace {

std::chrono::steady_clock::time_point::rep NowNs() {
    return std::chrono::steady_clock::now().time_since_epoch().count();
}

bool SendRawPacket(SocketHandle s, const std::vector<uint8_t>& payload, const std::atomic<bool>* stop_flag) {
    uint32_t len = static_cast<uint32_t>(payload.size());
    uint8_t hdr[4] = {
        uint8_t(len & 0xFFu),
        uint8_t((len >> 8) & 0xFFu),
        uint8_t((len >> 16) & 0xFFu),
        uint8_t((len >> 24) & 0xFFu),
    };
    return SendAll(s, hdr, 4, stop_flag) && SendAll(s, payload.data(), payload.size(), stop_flag);
}

bool RecvRawPacket(SocketHandle s, std::vector<uint8_t>& out, size_t max_bytes, int timeout_ms, const std::atomic<bool>* stop_flag) {
    uint8_t hdr[4];
    if (!RecvAll(s, hdr, 4, timeout_ms, stop_flag)) return false;
    uint32_t len = uint32_t(hdr[0]) | (uint32_t(hdr[1]) << 8) | (uint32_t(hdr[2]) << 16) | (uint32_t(hdr[3]) << 24);
    if (len == 0 || len > max_bytes) return false;
    out.resize(len);
    return RecvAll(s, out.data(), len, timeout_ms, stop_flag);
}

} // namespace

MeshNetwork::Connection::~Connection() {
    Shutdown();
    if (send_thread.joinable()) {
        if (send_thread.get_id() == std::this_thread::get_id()) send_thread.detach();
        else send_thread.join();
    }
    if (recv_thread.joinable()) {
        if (recv_thread.get_id() == std::this_thread::get_id()) recv_thread.detach();
        else recv_thread.join();
    }
}

void MeshNetwork::Connection::Shutdown() {
    stopping.store(true);
    alive.store(false);
    SocketHandle s = sock.exchange(kInvalidSocket);
    if (s != kInvalidSocket) {
        CloseSocket(s);
    }
    queue_cv.notify_all();
}

MeshNetwork::~MeshNetwork() {
    Stop();
}

bool MeshNetwork::Start(
    uint64_t local_id,
    const std::string& local_name,
    uint16_t tcp_port,
    const ScreenRect& local_screen,
    const crypto::Key32& master_key,
    const std::vector<std::string>& manual_peers,
    MeshCallbacks callbacks,
    uint16_t* out_bound_port) {
    Stop();

    local_id_ = local_id;
    local_name_ = local_name;
    master_key_ = master_key;
    callbacks_ = std::move(callbacks);
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        local_screen_ = local_screen;
        manual_peers_ = manual_peers;
    }

    listen_sock_ = CreateTcpListener(tcp_port, &bound_port_);
    if (listen_sock_ == kInvalidSocket) return false;
    if (out_bound_port) *out_bound_port = bound_port_;

    stopping_ = false;
    running_ = true;
    accept_thread_ = std::thread(&MeshNetwork::AcceptLoop, this);
    maint_thread_ = std::thread(&MeshNetwork::MaintenanceLoop, this);
    return true;
}

void MeshNetwork::Stop() {
    stopping_ = true;
    running_ = false;
    maint_cv_.notify_all();
    if (listen_sock_ != kInvalidSocket) {
        CloseSocket(listen_sock_);
        listen_sock_ = kInvalidSocket;
    }
    if (accept_thread_.joinable()) accept_thread_.join();
    if (maint_thread_.joinable()) maint_thread_.join();

    {
        std::lock_guard<std::mutex> lock(hs_mutex_);
        for (auto& t : handshake_threads_) {
            if (t.joinable()) t.join();
        }
        handshake_threads_.clear();
    }

    std::vector<std::shared_ptr<Connection>> all;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        for (auto& kv : control_conns_) all.push_back(kv.second);
        for (auto& kv : data_conns_) all.push_back(kv.second);
        for (auto& c : retired_conns_) all.push_back(c);
        control_conns_.clear();
        data_conns_.clear();
        retired_conns_.clear();
    }
    for (auto& c : all) c->Shutdown();
    all.clear();
    {
        std::lock_guard<std::mutex> lock(connecting_mutex_);
        connecting_ids_.clear();
        asymmetric_seen_at_.clear();
    }
}

void MeshNetwork::UpdateLocalScreen(const ScreenRect& screen) {
    std::string name_copy;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        local_screen_ = screen;
        name_copy = local_name_;
    }
    ByteWriter w;
    w.WriteScreenRect(screen);
    w.WriteString(name_copy);
    BroadcastControl(MsgType::MachineMetaUpdate, w.Data().data(), w.Data().size());
}

void MeshNetwork::UpdateLocalName(const std::string& name) {
    ScreenRect sr;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        local_name_ = name;
        sr = local_screen_;
    }
    ByteWriter w;
    w.WriteScreenRect(sr);
    w.WriteString(name);
    BroadcastControl(MsgType::MachineMetaUpdate, w.Data().data(), w.Data().size());
}

void MeshNetwork::UpdateManualPeers(const std::vector<std::string>& manual_peers) {
    std::lock_guard<std::mutex> lock(state_mutex_);
    manual_peers_ = manual_peers;
}

void MeshNetwork::DisconnectPeer(uint64_t peer_id) {
    if (peer_id == 0) return;
    std::vector<std::shared_ptr<Connection>> conns;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        auto cit = control_conns_.find(peer_id);
        if (cit != control_conns_.end()) {
            conns.push_back(cit->second);
            retired_conns_.push_back(cit->second);
            control_conns_.erase(cit);
        }
        auto dit = data_conns_.find(peer_id);
        if (dit != data_conns_.end()) {
            conns.push_back(dit->second);
            retired_conns_.push_back(dit->second);
            data_conns_.erase(dit);
        }
    }
    for (auto& c : conns) c->Shutdown();
}

void MeshNetwork::DisconnectAll() {
    std::vector<std::shared_ptr<Connection>> all;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        for (auto& kv : control_conns_) {
            all.push_back(kv.second);
            retired_conns_.push_back(kv.second);
        }
        for (auto& kv : data_conns_) {
            all.push_back(kv.second);
            retired_conns_.push_back(kv.second);
        }
        control_conns_.clear();
        data_conns_.clear();
    }
    for (auto& c : all) c->Shutdown();
}

bool MeshNetwork::IsPeerConnected(uint64_t peer_id) const {
    std::lock_guard<std::mutex> lock(state_mutex_);
    auto it = control_conns_.find(peer_id);
    return it != control_conns_.end() && it->second->alive.load();
}

std::vector<MachineInfo> MeshNetwork::GetOnlinePeers() const {
    std::lock_guard<std::mutex> lock(state_mutex_);
    std::vector<MachineInfo> out;
    for (const auto& kv : control_conns_) {
        if (!kv.second->alive.load()) continue;
        MachineInfo info;
        info.id = kv.second->peer_id;
        info.name = kv.second->peer_name;
        info.ip = kv.second->peer_ip;
        info.port = kv.second->peer_tcp_port;
        info.online = true;
        info.auth_ok = true;
        info.virtual_screen = kv.second->peer_screen;
        out.push_back(info);
    }
    return out;
}

void MeshNetwork::AcceptLoop() {
    while (running_.load() && !stopping_.load()) {
        SocketHandle ls = listen_sock_;
        if (ls == kInvalidSocket) break;
#ifndef _WIN32
        if (ls < 0 || ls >= FD_SETSIZE) break;
#endif
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(ls, &rfds);
        struct timeval tv{};
        tv.tv_sec = 0;
        tv.tv_usec = 250000;

        int sel = select(static_cast<int>(ls) + 1, &rfds, nullptr, nullptr, &tv);
        if (sel <= 0 || !FD_ISSET(ls, &rfds)) continue;

        struct sockaddr_in remote{};
#ifdef _WIN32
        int rlen = sizeof(remote);
#else
        socklen_t rlen = sizeof(remote);
#endif
        SocketHandle client = accept(ls, reinterpret_cast<struct sockaddr*>(&remote), &rlen);
        if (client == kInvalidSocket) continue;
        const char* ip_str = inet_ntoa(remote.sin_addr);
        std::string rip = ip_str ? std::string(ip_str) : std::string();

        SetTcpNoDelay(client, true);
        SetSocketTimeouts(client, 5000);

        std::lock_guard<std::mutex> lock(hs_mutex_);
        handshake_threads_.emplace_back([this, client, rip]() {
            HandleAcceptedSocket(client, rip);
        });
    }
}

void MeshNetwork::HandleAcceptedSocket(SocketHandle sock, const std::string& remote_ip) {
    std::shared_ptr<Connection> conn;
    if (!RunServerHandshake(sock, remote_ip, conn)) {
        CloseSocket(sock);
        return;
    }
    RegisterConnection(conn);
}

bool MeshNetwork::RunServerHandshake(SocketHandle sock, const std::string& remote_ip, std::shared_ptr<Connection>& out_conn) {
    std::vector<uint8_t> raw;
    if (!RecvRawPacket(sock, raw, 4096, 4000, &stopping_)) return false;

    HelloPacket client_hello;
    bool auth_ok = false;
    if (!DecodeHelloPacket(raw.data(), raw.size(), master_key_, client_hello, auth_ok)) return false;
    if (!auth_ok) {
        if (callbacks_.on_auth_failed) callbacks_.on_auth_failed(remote_ip, client_hello.tcp_port);
        return false;
    }
    if (client_hello.machine_id == local_id_) return false;

    HelloPacket server_hello;
    server_hello.channel_type = client_hello.channel_type;
    server_hello.machine_id = local_id_;
    server_hello.tcp_port = bound_port_;
    server_hello.name_utf8 = local_name_;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        server_hello.virtual_screen = local_screen_;
    }
    crypto::RandomBytes(server_hello.nonce.data(), server_hello.nonce.size());

    std::vector<uint8_t> resp = EncodeHelloPacket(server_hello, master_key_);
    if (!SendRawPacket(sock, resp, nullptr)) return false;

    crypto::Key32 c2s_key, s2c_key;
    std::array<uint8_t, 4> c2s_np, s2c_np;
    crypto::DeriveSessionKeys(master_key_, client_hello.nonce, server_hello.nonce, c2s_key, s2c_key, c2s_np, s2c_np);

    auto conn = std::make_shared<Connection>();
    conn->sock = sock;
    conn->channel_type = client_hello.channel_type;
    conn->peer_id = client_hello.machine_id;
    conn->peer_ip = remote_ip;
    conn->peer_tcp_port = client_hello.tcp_port;
    conn->peer_name = client_hello.name_utf8;
    conn->peer_screen = client_hello.virtual_screen;
    conn->initiated_by_local = false;
    conn->channel.Init(s2c_key, s2c_np, c2s_key, c2s_np);
    conn->last_recv_ns = NowNs();
    out_conn = conn;
    return true;
}

bool MeshNetwork::RunClientHandshake(SocketHandle sock, const std::string& remote_ip, ChannelType ch, std::shared_ptr<Connection>& out_conn) {
    HelloPacket client_hello;
    client_hello.channel_type = ch;
    client_hello.machine_id = local_id_;
    client_hello.tcp_port = bound_port_;
    client_hello.name_utf8 = local_name_;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        client_hello.virtual_screen = local_screen_;
    }
    crypto::RandomBytes(client_hello.nonce.data(), client_hello.nonce.size());

    std::vector<uint8_t> req = EncodeHelloPacket(client_hello, master_key_);
    if (!SendRawPacket(sock, req, &stopping_)) return false;

    std::vector<uint8_t> raw;
    if (!RecvRawPacket(sock, raw, 4096, 4000, &stopping_)) return false;

    HelloPacket server_hello;
    bool auth_ok = false;
    if (!DecodeHelloPacket(raw.data(), raw.size(), master_key_, server_hello, auth_ok)) return false;
    if (!auth_ok) {
        if (callbacks_.on_auth_failed) callbacks_.on_auth_failed(remote_ip, server_hello.tcp_port);
        return false;
    }
    if (server_hello.machine_id == local_id_) return false;

    crypto::Key32 c2s_key, s2c_key;
    std::array<uint8_t, 4> c2s_np, s2c_np;
    crypto::DeriveSessionKeys(master_key_, client_hello.nonce, server_hello.nonce, c2s_key, s2c_key, c2s_np, s2c_np);

    auto conn = std::make_shared<Connection>();
    conn->sock = sock;
    conn->channel_type = ch;
    conn->peer_id = server_hello.machine_id;
    conn->peer_ip = remote_ip;
    conn->peer_tcp_port = server_hello.tcp_port;
    conn->peer_name = server_hello.name_utf8;
    conn->peer_screen = server_hello.virtual_screen;
    conn->initiated_by_local = true;
    conn->channel.Init(c2s_key, c2s_np, s2c_key, s2c_np);
    conn->last_recv_ns = NowNs();
    out_conn = conn;
    return true;
}

std::shared_ptr<MeshNetwork::Connection> MeshNetwork::EstablishOutbound(
    const std::string& host, uint16_t port, ChannelType ch, std::string*) {
    std::string resolved_ip;
    SocketHandle sock = ConnectTcpWithTimeout(host, port, 2000, &resolved_ip, &stopping_);
    if (sock == kInvalidSocket) return nullptr;

    SetTcpNoDelay(sock, ch == ChannelType::Control);
    SetSocketTimeouts(sock, 5000);

    std::shared_ptr<Connection> conn;
    if (!RunClientHandshake(sock, resolved_ip.empty() ? host : resolved_ip, ch, conn)) {
        CloseSocket(sock);
        return nullptr;
    }
    return conn;
}

void MeshNetwork::ConnectToPeer(const std::string& host, uint16_t port, uint64_t expected_id) {
    if (!running_.load()) return;
    if (expected_id != 0) {
        if (expected_id == local_id_) return;
        if (IsPeerConnected(expected_id)) {
            std::lock_guard<std::mutex> lock(connecting_mutex_);
            asymmetric_seen_at_.erase(expected_id);
            return;
        }
        std::lock_guard<std::mutex> lock(connecting_mutex_);
        // Tie-break: prefer smaller ID dialing first, but allow larger ID fallback after 3s
        // in case UDP broadcast only succeeded in one direction.
        if (local_id_ > expected_id) {
            auto now = std::chrono::steady_clock::now();
            auto it = asymmetric_seen_at_.find(expected_id);
            if (it == asymmetric_seen_at_.end()) {
                asymmetric_seen_at_[expected_id] = now;
                return;
            }
            if (std::chrono::duration_cast<std::chrono::seconds>(now - it->second).count() < 3) {
                return;
            }
        }
        if (connecting_ids_[expected_id]) return;
        connecting_ids_[expected_id] = true;
    }

    std::lock_guard<std::mutex> lock(hs_mutex_);
    handshake_threads_.emplace_back([this, host, port, expected_id]() {
        auto conn = EstablishOutbound(host, port, ChannelType::Control);
        if (conn) {
            RegisterConnection(conn);
        }
        if (expected_id != 0) {
            std::lock_guard<std::mutex> cl(connecting_mutex_);
            connecting_ids_.erase(expected_id);
        }
    });
}

void MeshNetwork::RegisterConnection(std::shared_ptr<Connection> conn) {
    std::shared_ptr<Connection> drop_old;
    bool accepted = true;

    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        auto& map = (conn->channel_type == ChannelType::Control) ? control_conns_ : data_conns_;
        auto it = map.find(conn->peer_id);
        if (it != map.end() && it->second->alive.load()) {
            if (conn->channel_type == ChannelType::Data) {
                // Data channels have no heartbeat and may linger half-open across peer restarts/reconnects;
                // always let a freshly authenticated Data connection replace the previous one.
                drop_old = it->second;
                retired_conns_.push_back(drop_old);
                map[conn->peer_id] = conn;
            } else {
                // Deterministic duplicate-connection tie-breaker for Control channel:
                // Keep the connection initiated by the smaller machine_id.
                bool new_preferred = (local_id_ < conn->peer_id) ? conn->initiated_by_local : !conn->initiated_by_local;
                if (!new_preferred) {
                    accepted = false;
                } else {
                    drop_old = it->second;
                    retired_conns_.push_back(drop_old);
                    map[conn->peer_id] = conn;
                }
            }
        } else {
            map[conn->peer_id] = conn;
        }
    }

    if (drop_old) {
        drop_old->Shutdown();
    }
    if (!accepted) {
        conn->Shutdown();
        return;
    }

    StartConnectionThreads(conn);

    if (conn->channel_type == ChannelType::Control && callbacks_.on_peer_connected) {
        MachineInfo info;
        info.id = conn->peer_id;
        info.name = conn->peer_name;
        info.ip = conn->peer_ip;
        info.port = conn->peer_tcp_port;
        info.online = true;
        info.auth_ok = true;
        info.virtual_screen = conn->peer_screen;
        callbacks_.on_peer_connected(info);
    }
}

void MeshNetwork::StartConnectionThreads(std::shared_ptr<Connection> conn) {
    conn->recv_thread = std::thread(&MeshNetwork::ConnectionRecvLoop, this, conn);
    if (conn->channel_type == ChannelType::Control) {
        conn->send_thread = std::thread(&MeshNetwork::ConnectionSendLoop, this, conn);
    }
}

void MeshNetwork::ConnectionSendLoop(std::shared_ptr<Connection> conn) {
    while (running_.load() && conn->alive.load()) {
        OutgoingFrame frame;
        {
            std::unique_lock<std::mutex> lock(conn->queue_mutex);
            conn->queue_cv.wait_for(lock, std::chrono::milliseconds(500), [&]() {
                return !conn->send_queue.empty() || !conn->alive.load() || !running_.load();
            });
            if (!conn->alive.load() || !running_.load()) break;
            if (conn->send_queue.empty()) continue;
            frame = std::move(conn->send_queue.front());
            conn->send_queue.pop_front();
        }

        std::vector<uint8_t> sealed;
        bool ok = false;
        {
            std::lock_guard<std::mutex> slock(conn->send_mutex);
            SocketHandle s = conn->sock.load();
            if (!conn->alive.load() || s == kInvalidSocket) break;
            if (conn->channel.Seal(frame.type, frame.body.data(), frame.body.size(), sealed, kMaxControlFrameBytes)) {
                ok = SendAll(s, sealed.data(), sealed.size(), &conn->stopping);
            }
        }
        if (!ok) {
            conn->Shutdown();
            break;
        }
    }
}

void MeshNetwork::ConnectionRecvLoop(std::shared_ptr<Connection> conn) {
    const size_t max_bytes = (conn->channel_type == ChannelType::Control)
        ? kMaxControlFrameBytes
        : kMaxDataFrameBytes;

    std::vector<uint8_t> raw;
    std::vector<uint8_t> body;

    const int recv_timeout_ms = (conn->channel_type == ChannelType::Control) ? 5000 : 0;

    while (running_.load() && conn->alive.load()) {
        SocketHandle s = conn->sock.load();
        if (s == kInvalidSocket || !RecvRawPacket(s, raw, max_bytes + 32, recv_timeout_ms, &conn->stopping)) {
            break;
        }

        MsgType type = MsgType::Heartbeat;
        if (!conn->channel.Open(raw.data(), raw.size(), type, body, max_bytes)) {
            break;
        }
        conn->last_recv_ns = NowNs();

        if (type == MsgType::Heartbeat) {
            if (conn->channel_type == ChannelType::Control) {
                SendControl(conn->peer_id, MsgType::HeartbeatAck, nullptr, 0);
            }
            continue;
        }
        if (type == MsgType::HeartbeatAck) {
            continue;
        }
        if (type == MsgType::MachineMetaUpdate) {
            ByteReader r(body.data(), body.size());
            ScreenRect sr;
            std::string name;
            if (r.ReadScreenRect(sr) && r.ReadString(name, 256)) {
                std::lock_guard<std::mutex> lock(state_mutex_);
                conn->peer_screen = sr;
                conn->peer_name = name;
            }
        }

        if (callbacks_.on_message) {
            callbacks_.on_message(conn->peer_id, conn->channel_type, type, body.data(), body.size());
        }
    }

    conn->Shutdown();
    OnConnectionClosed(conn);
}

void MeshNetwork::OnConnectionClosed(std::shared_ptr<Connection> conn) {
    bool was_registered = false;
    std::shared_ptr<Connection> stale_data;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        auto& map = (conn->channel_type == ChannelType::Control) ? control_conns_ : data_conns_;
        auto it = map.find(conn->peer_id);
        if (it != map.end() && it->second.get() == conn.get()) {
            map.erase(it);
            retired_conns_.push_back(conn);
            was_registered = true;
        }
        if (was_registered && conn->channel_type == ChannelType::Control) {
            auto dit = data_conns_.find(conn->peer_id);
            if (dit != data_conns_.end()) {
                stale_data = dit->second;
                retired_conns_.push_back(stale_data);
                data_conns_.erase(dit);
            }
        }
    }
    if (stale_data) {
        stale_data->Shutdown();
    }
    if (was_registered && conn->channel_type == ChannelType::Control && callbacks_.on_peer_disconnected) {
        callbacks_.on_peer_disconnected(conn->peer_id);
    }
}

bool MeshNetwork::SendControl(uint64_t peer_id, MsgType type, const uint8_t* body, size_t len) {
    std::shared_ptr<Connection> conn;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        auto it = control_conns_.find(peer_id);
        if (it == control_conns_.end()) return false;
        conn = it->second;
    }
    if (!conn || !conn->alive.load()) return false;

    OutgoingFrame frame;
    frame.type = type;
    if (body && len > 0) frame.body.assign(body, body + len);

    {
        std::lock_guard<std::mutex> qlock(conn->queue_mutex);
        // Cap queue to prevent unbounded memory growth if a peer stalls
        if (conn->send_queue.size() > 2048) {
            if (type == MsgType::MouseMoveRel || type == MsgType::MouseMoveAbs) {
                return false;
            }
        }
        conn->send_queue.push_back(std::move(frame));
    }
    conn->queue_cv.notify_one();
    return true;
}

void MeshNetwork::BroadcastControl(MsgType type, const uint8_t* body, size_t len) {
    std::vector<uint64_t> ids;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        for (const auto& kv : control_conns_) {
            if (kv.second->alive.load()) ids.push_back(kv.first);
        }
    }
    for (uint64_t id : ids) {
        SendControl(id, type, body, len);
    }
}

std::shared_ptr<MeshNetwork::Connection> MeshNetwork::EnsureDataConnection(uint64_t peer_id) {
    std::string ip;
    uint16_t port = kDefaultTcpPort;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        auto dit = data_conns_.find(peer_id);
        if (dit != data_conns_.end() && dit->second->alive.load()) {
            return dit->second;
        }
        auto cit = control_conns_.find(peer_id);
        if (cit == control_conns_.end() || !cit->second->alive.load()) return nullptr;
        ip = cit->second->peer_ip;
        port = cit->second->peer_tcp_port;
    }

    std::lock_guard<std::mutex> dial_lock(data_dial_mutex_);
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        auto dit = data_conns_.find(peer_id);
        if (dit != data_conns_.end() && dit->second->alive.load()) {
            return dit->second;
        }
    }

    auto conn = EstablishOutbound(ip, port, ChannelType::Data);
    if (!conn) return nullptr;
    RegisterConnection(conn);
    return conn;
}

bool MeshNetwork::SendData(uint64_t peer_id, MsgType type, const uint8_t* body, size_t len) {
    for (int attempt = 0; attempt < 2; ++attempt) {
        auto conn = EnsureDataConnection(peer_id);
        if (!conn || !conn->alive.load()) return false;

        std::vector<uint8_t> sealed;
        bool need_retry = false;
        {
            std::lock_guard<std::mutex> slock(conn->send_mutex);
            SocketHandle s = conn->sock.load();
            if (!conn->alive.load() || s == kInvalidSocket) {
                need_retry = true;
            } else if (!conn->channel.Seal(type, body, len, sealed, kMaxDataFrameBytes)) {
                return false;
            } else if (!SendAll(s, sealed.data(), sealed.size(), &conn->stopping)) {
                need_retry = true;
            } else {
                return true;
            }
        }
        if (need_retry) {
            {
                std::lock_guard<std::mutex> lock(state_mutex_);
                auto dit = data_conns_.find(peer_id);
                if (dit != data_conns_.end() && dit->second.get() == conn.get()) {
                    retired_conns_.push_back(conn);
                    data_conns_.erase(dit);
                }
            }
            conn->Shutdown();
            continue;
        }
        break;
    }
    return false;
}

void MeshNetwork::MaintenanceLoop() {
    auto last_hb = std::chrono::steady_clock::now();
    auto last_manual = std::chrono::steady_clock::now() - std::chrono::seconds(10);

    while (running_.load() && !stopping_.load()) {
        {
            std::unique_lock<std::mutex> lk(maint_mutex_);
            maint_cv_.wait_for(lk, std::chrono::milliseconds(250), [&]() {
                return !running_.load() || stopping_.load();
            });
        }
        if (!running_.load() || stopping_.load()) break;

        auto now = std::chrono::steady_clock::now();
        if (std::chrono::duration_cast<std::chrono::milliseconds>(now - last_hb).count() >= 2000) {
            last_hb = now;
            BroadcastControl(MsgType::Heartbeat, nullptr, 0);
        }

        if (std::chrono::duration_cast<std::chrono::milliseconds>(now - last_manual).count() >= 3000) {
            last_manual = now;
            std::vector<std::string> manuals;
            {
                std::lock_guard<std::mutex> lock(state_mutex_);
                manuals = manual_peers_;
            }
            for (const auto& spec : manuals) {
                if (!running_.load() || stopping_.load()) break;
                std::string host;
                uint16_t port = kDefaultTcpPort;
                if (!ParseHostPort(spec, kDefaultTcpPort, host, port)) continue;
                bool already = false;
                {
                    std::lock_guard<std::mutex> lock(state_mutex_);
                    for (const auto& kv : control_conns_) {
                        if (kv.second->alive.load() && kv.second->peer_ip == host && kv.second->peer_tcp_port == port) {
                            already = true;
                            break;
                        }
                    }
                }
                if (!already) {
                    auto conn = EstablishOutbound(host, port, ChannelType::Control);
                    if (conn) RegisterConnection(conn);
                }
            }

            // Periodically reap dead retired connections (skipping any self-joining)
            std::vector<std::shared_ptr<Connection>> to_drop;
            {
                std::lock_guard<std::mutex> lock(state_mutex_);
                for (auto it = retired_conns_.begin(); it != retired_conns_.end(); ) {
                    if (!(*it)->alive.load()) {
                        to_drop.push_back(*it);
                        it = retired_conns_.erase(it);
                    } else {
                        ++it;
                    }
                }
            }
            to_drop.clear();
        }
    }
}

} // namespace net
} // namespace bkvm
