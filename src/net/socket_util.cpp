#include "net/socket_util.h"

#include <algorithm>
#include <cstring>
#include <set>

#ifdef _WIN32
#include <iphlpapi.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <ifaddrs.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace bkvm {
namespace net {

namespace {

std::string IpToString(const struct in_addr& addr) {
    char buf[64] = {};
#ifdef _WIN32
    // InetNtopA requires Vista+, available on Win7/10/11
    const char* s = inet_ntoa(addr);
    return s ? std::string(s) : std::string();
#else
    const char* s = inet_ntop(AF_INET, &addr, buf, sizeof(buf));
    return s ? std::string(s) : std::string();
#endif
}

bool WouldBlockError() {
#ifdef _WIN32
    int e = WSAGetLastError();
    return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS;
#else
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINPROGRESS;
#endif
}

bool InterruptedError() {
#ifdef _WIN32
    return WSAGetLastError() == WSAEINTR;
#else
    return errno == EINTR;
#endif
}

} // namespace

bool InitSockets() {
#ifdef _WIN32
    WSADATA wsa{};
    return WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
#else
    return true;
#endif
}

void CleanupSockets() {
#ifdef _WIN32
    WSACleanup();
#endif
}

void CloseSocket(SocketHandle s) {
    if (s == kInvalidSocket) return;
#ifdef _WIN32
    closesocket(s);
#else
    close(s);
#endif
}

bool SetNonBlocking(SocketHandle s, bool non_blocking) {
#ifdef _WIN32
    u_long mode = non_blocking ? 1 : 0;
    return ioctlsocket(s, FIONBIO, &mode) == 0;
#else
    int flags = fcntl(s, F_GETFL, 0);
    if (flags < 0) return false;
    if (non_blocking) flags |= O_NONBLOCK;
    else flags &= ~O_NONBLOCK;
    return fcntl(s, F_SETFL, flags) == 0;
#endif
}

bool SetTcpNoDelay(SocketHandle s, bool no_delay) {
    int opt = no_delay ? 1 : 0;
    return setsockopt(s, IPPROTO_TCP, TCP_NODELAY,
                      reinterpret_cast<const char*>(&opt), sizeof(opt)) == 0;
}

bool SetReuseAddr(SocketHandle s, bool reuse) {
    int opt = reuse ? 1 : 0;
    return setsockopt(s, SOL_SOCKET, SO_REUSEADDR,
                      reinterpret_cast<const char*>(&opt), sizeof(opt)) == 0;
}

bool SetSocketTimeouts(SocketHandle s, int timeout_ms) {
#ifdef _WIN32
    DWORD tv = static_cast<DWORD>(timeout_ms);
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
#else
    struct timeval tv{};
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#endif
    return true;
}

SocketHandle CreateTcpListener(uint16_t port, uint16_t* out_bound_port, const char* bind_ip) {
    SocketHandle s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == kInvalidSocket) return kInvalidSocket;

    SetReuseAddr(s, true);

    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (bind_ip && bind_ip[0] != '\0') {
        addr.sin_addr.s_addr = inet_addr(bind_ip);
    } else {
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
    }

    if (bind(s, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != 0) {
        CloseSocket(s);
        return kInvalidSocket;
    }
    if (listen(s, 16) != 0) {
        CloseSocket(s);
        return kInvalidSocket;
    }
    if (out_bound_port) {
        struct sockaddr_in bound{};
#ifdef _WIN32
        int blen = sizeof(bound);
#else
        socklen_t blen = sizeof(bound);
#endif
        if (getsockname(s, reinterpret_cast<struct sockaddr*>(&bound), &blen) == 0) {
            *out_bound_port = ntohs(bound.sin_port);
        }
    }
    return s;
}

SocketHandle ConnectTcpWithTimeout(const std::string& host, uint16_t port, int timeout_ms,
                                   std::string* out_ip,
                                   const std::atomic<bool>* stop_flag) {
    if (stop_flag && stop_flag->load()) return kInvalidSocket;

    struct addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;

    std::string port_str = std::to_string(port);
    struct addrinfo* res = nullptr;
    if (getaddrinfo(host.c_str(), port_str.c_str(), &hints, &res) != 0 || !res) {
        return kInvalidSocket;
    }

    SocketHandle sock = kInvalidSocket;
    for (struct addrinfo* p = res; p != nullptr; p = p->ai_next) {
        if (stop_flag && stop_flag->load()) break;
        SocketHandle s = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (s == kInvalidSocket) continue;
#ifndef _WIN32
        if (s < 0 || s >= FD_SETSIZE) {
            CloseSocket(s);
            continue;
        }
#endif

        SetNonBlocking(s, true);
        int rc = connect(s, p->ai_addr, static_cast<int>(p->ai_addrlen));
        if (rc == 0) {
            SetNonBlocking(s, false);
            sock = s;
            if (out_ip && p->ai_family == AF_INET) {
                *out_ip = IpToString(reinterpret_cast<struct sockaddr_in*>(p->ai_addr)->sin_addr);
            }
            break;
        }
        if (!WouldBlockError()) {
            CloseSocket(s);
            continue;
        }

        int elapsed_ms = 0;
        const int total_ms = std::max(100, timeout_ms);
        bool connected = false;
        while (elapsed_ms < total_ms) {
            if (stop_flag && stop_flag->load()) break;
            int wait_ms = std::min(100, total_ms - elapsed_ms);
            fd_set wfds, efds;
            FD_ZERO(&wfds);
            FD_ZERO(&efds);
            FD_SET(s, &wfds);
            FD_SET(s, &efds);
            struct timeval tv{};
            tv.tv_sec = wait_ms / 1000;
            tv.tv_usec = (wait_ms % 1000) * 1000;

            int sel = select(static_cast<int>(s) + 1, nullptr, &wfds, &efds, &tv);
            if (sel == 0) {
                elapsed_ms += wait_ms;
                continue;
            }
            if (sel > 0 && (FD_ISSET(s, &wfds) || FD_ISSET(s, &efds))) {
                int so_err = 0;
#ifdef _WIN32
                int elen = sizeof(so_err);
#else
                socklen_t elen = sizeof(so_err);
#endif
                if (getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&so_err), &elen) == 0 && so_err == 0) {
                    SetNonBlocking(s, false);
                    sock = s;
                    connected = true;
                    if (out_ip && p->ai_family == AF_INET) {
                        *out_ip = IpToString(reinterpret_cast<struct sockaddr_in*>(p->ai_addr)->sin_addr);
                    }
                }
                break;
            }
            if (sel < 0 && InterruptedError()) continue;
            break;
        }
        if (connected) break;
        CloseSocket(s);
    }

    freeaddrinfo(res);
    return sock;
}

TcpProbeResult ProbeTcpEndpoint(const std::string& host, uint16_t port, int timeout_ms) {
    TcpProbeResult result;
    struct addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;

    std::string port_str = std::to_string(port);
    struct addrinfo* res = nullptr;
    if (getaddrinfo(host.c_str(), port_str.c_str(), &hints, &res) != 0 || !res) {
        result.detail_zh = "域名或地址解析失败，请检查输入的 IP/主机名";
        return result;
    }

    bool saw_refused = false;
    bool saw_timeout = false;
    std::string resolved_ip;
    int last_err = 0;

    for (struct addrinfo* p = res; p != nullptr; p = p->ai_next) {
        if (p->ai_family == AF_INET && resolved_ip.empty()) {
            resolved_ip = IpToString(reinterpret_cast<struct sockaddr_in*>(p->ai_addr)->sin_addr);
        }
        SocketHandle s = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (s == kInvalidSocket) continue;
#ifndef _WIN32
        if (s < 0 || s >= FD_SETSIZE) {
            CloseSocket(s);
            continue;
        }
#endif
        SetNonBlocking(s, true);
        int rc = connect(s, p->ai_addr, static_cast<int>(p->ai_addrlen));
        if (rc == 0) {
            CloseSocket(s);
            freeaddrinfo(res);
            result.ok = true;
            result.detail_zh = "端口可达 (" + resolved_ip + ":" + port_str + ")";
            return result;
        }
        if (!WouldBlockError()) {
#ifdef _WIN32
            last_err = WSAGetLastError();
            if (last_err == WSAECONNREFUSED) saw_refused = true;
#else
            last_err = errno;
            if (last_err == ECONNREFUSED) saw_refused = true;
#endif
            CloseSocket(s);
            continue;
        }

        fd_set wfds, efds;
        FD_ZERO(&wfds);
        FD_ZERO(&efds);
        FD_SET(s, &wfds);
        FD_SET(s, &efds);
        struct timeval tv{};
        int t = std::max(200, timeout_ms);
        tv.tv_sec = t / 1000;
        tv.tv_usec = (t % 1000) * 1000;

        int sel = select(static_cast<int>(s) + 1, nullptr, &wfds, &efds, &tv);
        if (sel == 0) {
            saw_timeout = true;
            CloseSocket(s);
            continue;
        }
        if (sel > 0) {
            int so_err = 0;
#ifdef _WIN32
            int elen = sizeof(so_err);
#else
            socklen_t elen = sizeof(so_err);
#endif
            if (getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&so_err), &elen) == 0 && so_err == 0) {
                CloseSocket(s);
                freeaddrinfo(res);
                result.ok = true;
                result.detail_zh = "端口可达 (" + resolved_ip + ":" + port_str + ")";
                return result;
            }
            last_err = so_err;
#ifdef _WIN32
            if (so_err == WSAECONNREFUSED) saw_refused = true;
            else if (so_err == WSAETIMEDOUT) saw_timeout = true;
#else
            if (so_err == ECONNREFUSED) saw_refused = true;
            else if (so_err == ETIMEDOUT) saw_timeout = true;
#endif
        }
        CloseSocket(s);
    }

    freeaddrinfo(res);
    if (saw_refused) {
        result.detail_zh = "连接被拒绝：对方主机在线，但无界键鼠未运行或端口不一致 (" + resolved_ip + ":" + port_str + ")";
    } else if (saw_timeout) {
        result.detail_zh = "连接超时：可能被防火墙拦截、不在同一网段或目标主机未开机 (" + resolved_ip + ":" + port_str + ")";
    } else {
        result.detail_zh = "无法连接 (" + resolved_ip + ":" + port_str + ")，错误码: " + std::to_string(last_err);
    }
    return result;
}

bool SendAll(SocketHandle s, const uint8_t* data, size_t len, const std::atomic<bool>* stop_flag) {
    size_t sent = 0;
    while (sent < len) {
        if (stop_flag && stop_flag->load()) return false;
#ifdef _WIN32
        int chunk = static_cast<int>(std::min<size_t>(len - sent, 65536));
        int n = send(s, reinterpret_cast<const char*>(data + sent), chunk, 0);
#else
        ssize_t n = send(s, data + sent, len - sent, MSG_NOSIGNAL);
#endif
        if (n > 0) {
            sent += static_cast<size_t>(n);
            continue;
        }
        if (n < 0 && InterruptedError()) continue;
        return false;
    }
    return true;
}

bool RecvAll(SocketHandle s, uint8_t* out, size_t len, int timeout_ms, const std::atomic<bool>* stop_flag) {
    size_t got = 0;
    int elapsed_ms = 0;
    const int step_ms = 200;

    while (got < len) {
        if (stop_flag && stop_flag->load()) return false;

        int wait_ms = step_ms;
        if (timeout_ms > 0) {
            int rem = timeout_ms - elapsed_ms;
            if (rem <= 0) return false;
            wait_ms = std::min(step_ms, rem);
        }

        if (s == kInvalidSocket) return false;
#ifndef _WIN32
        if (s < 0 || s >= FD_SETSIZE) return false;
#endif
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(s, &rfds);
        struct timeval tv{};
        tv.tv_sec = wait_ms / 1000;
        tv.tv_usec = (wait_ms % 1000) * 1000;

        int sel = select(static_cast<int>(s) + 1, &rfds, nullptr, nullptr, &tv);
        if (sel == 0) {
            if (timeout_ms > 0) elapsed_ms += wait_ms;
            continue;
        }
        if (sel < 0) {
            if (InterruptedError()) continue;
            return false;
        }

#ifdef _WIN32
        int chunk = static_cast<int>(std::min<size_t>(len - got, 65536));
        int n = recv(s, reinterpret_cast<char*>(out + got), chunk, 0);
#else
        ssize_t n = recv(s, out + got, len - got, 0);
#endif
        if (n > 0) {
            got += static_cast<size_t>(n);
            elapsed_ms = 0;
            continue;
        }
        if (n == 0) return false;
        if (InterruptedError()) continue;
        return false;
    }
    return true;
}

bool ParseHostPort(const std::string& spec, uint16_t default_port, std::string& out_host, uint16_t& out_port) {
    out_host.clear();
    out_port = default_port;
    std::string s = spec;
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.erase(s.begin());
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.pop_back();
    if (s.empty()) return false;

    size_t colon = s.rfind(':');
    if (colon != std::string::npos) {
        std::string host = s.substr(0, colon);
        std::string pstr = s.substr(colon + 1);
        try {
            int p = std::stoi(pstr);
            if (p <= 0 || p > 65535) return false;
            out_host = host;
            out_port = static_cast<uint16_t>(p);
            return !out_host.empty();
        } catch (...) {
            return false;
        }
    }
    out_host = s;
    return true;
}

std::vector<std::string> GetLocalIPv4Addresses() {
    std::vector<std::string> out;
    std::set<std::string> seen;
#ifdef _WIN32
    ULONG size = 15000;
    std::vector<uint8_t> buf(size);
    auto* addrs = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data());
    ULONG ret = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                     nullptr, addrs, &size);
    if (ret == ERROR_BUFFER_OVERFLOW) {
        buf.resize(size);
        addrs = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data());
        ret = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                   nullptr, addrs, &size);
    }
    if (ret == NO_ERROR) {
        for (auto* a = addrs; a != nullptr; a = a->Next) {
            if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
            for (auto* u = a->FirstUnicastAddress; u != nullptr; u = u->Next) {
                if (u->Address.lpSockaddr && u->Address.lpSockaddr->sa_family == AF_INET) {
                    std::string ip = IpToString(reinterpret_cast<struct sockaddr_in*>(u->Address.lpSockaddr)->sin_addr);
                    if (!ip.empty() && ip != "127.0.0.1" && ip.rfind("169.254.", 0) != 0 && seen.insert(ip).second) {
                        out.push_back(ip);
                    }
                }
            }
        }
    }
#else
    struct ifaddrs* ifaddr = nullptr;
    if (getifaddrs(&ifaddr) == 0) {
        for (auto* ifa = ifaddr; ifa != nullptr; ifa = ifa->ifa_next) {
            if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) continue;
            std::string ip = IpToString(reinterpret_cast<struct sockaddr_in*>(ifa->ifa_addr)->sin_addr);
            if (!ip.empty() && ip != "127.0.0.1" && seen.insert(ip).second) {
                out.push_back(ip);
            }
        }
        freeifaddrs(ifaddr);
    }
#endif
    return out;
}

std::vector<std::string> GetBroadcastAddresses() {
    std::set<std::string> unique;
    unique.insert("255.255.255.255");
#ifdef _WIN32
    ULONG size = 15000;
    std::vector<uint8_t> buf(size);
    auto* addrs = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data());
    ULONG ret = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                     nullptr, addrs, &size);
    if (ret == ERROR_BUFFER_OVERFLOW) {
        buf.resize(size);
        addrs = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data());
        ret = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                   nullptr, addrs, &size);
    }
    if (ret == NO_ERROR) {
        for (auto* a = addrs; a != nullptr; a = a->Next) {
            if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
            for (auto* u = a->FirstUnicastAddress; u != nullptr; u = u->Next) {
                if (u->Address.lpSockaddr && u->Address.lpSockaddr->sa_family == AF_INET) {
                    auto ip_net = reinterpret_cast<struct sockaddr_in*>(u->Address.lpSockaddr)->sin_addr.s_addr;
                    ULONG prefix = u->OnLinkPrefixLength;
                    if (prefix > 0 && prefix < 32) {
                        uint32_t mask_host = (~0u) << (32 - prefix);
                        uint32_t mask_net = htonl(mask_host);
                        struct in_addr bcast{};
                        bcast.s_addr = ip_net | (~mask_net);
                        std::string b = IpToString(bcast);
                        if (!b.empty()) unique.insert(b);
                    }
                }
            }
        }
    }
#else
    struct ifaddrs* ifaddr = nullptr;
    if (getifaddrs(&ifaddr) == 0) {
        for (auto* ifa = ifaddr; ifa != nullptr; ifa = ifa->ifa_next) {
            if (!ifa->ifa_addr || !ifa->ifa_netmask || ifa->ifa_addr->sa_family != AF_INET) continue;
            uint32_t ip_net = reinterpret_cast<struct sockaddr_in*>(ifa->ifa_addr)->sin_addr.s_addr;
            uint32_t mask_net = reinterpret_cast<struct sockaddr_in*>(ifa->ifa_netmask)->sin_addr.s_addr;
            if (ip_net == htonl(INADDR_LOOPBACK)) continue;
            struct in_addr bcast{};
            bcast.s_addr = ip_net | (~mask_net);
            std::string b = IpToString(bcast);
            if (!b.empty()) unique.insert(b);
        }
        freeifaddrs(ifaddr);
    }
#endif
    return std::vector<std::string>(unique.begin(), unique.end());
}

} // namespace net
} // namespace bkvm
