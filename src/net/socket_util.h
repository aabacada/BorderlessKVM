#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
using SocketHandle = SOCKET;
constexpr SocketHandle kInvalidSocket = INVALID_SOCKET;
#else
using SocketHandle = int;
constexpr SocketHandle kInvalidSocket = -1;
#endif

namespace bkvm {
namespace net {

bool InitSockets();
void CleanupSockets();
void CloseSocket(SocketHandle s);
bool SetNonBlocking(SocketHandle s, bool non_blocking);
bool SetTcpNoDelay(SocketHandle s, bool no_delay);
bool SetReuseAddr(SocketHandle s, bool reuse);
bool SetSocketTimeouts(SocketHandle s, int timeout_ms);

struct TcpProbeResult {
    bool ok = false;
    std::string detail_zh;
};

SocketHandle CreateTcpListener(uint16_t port, uint16_t* out_bound_port = nullptr, const char* bind_ip = nullptr);
// Uses select() rather than WSAPoll to remain 100% compatible with Windows 7.
SocketHandle ConnectTcpWithTimeout(const std::string& host, uint16_t port, int timeout_ms,
                                   std::string* out_ip = nullptr,
                                   const std::atomic<bool>* stop_flag = nullptr);
TcpProbeResult ProbeTcpEndpoint(const std::string& host, uint16_t port, int timeout_ms = 2000);

bool SendAll(SocketHandle s, const uint8_t* data, size_t len, const std::atomic<bool>* stop_flag = nullptr);
bool RecvAll(SocketHandle s, uint8_t* out, size_t len, int timeout_ms = 5000, const std::atomic<bool>* stop_flag = nullptr);

bool ParseHostPort(const std::string& spec, uint16_t default_port, std::string& out_host, uint16_t& out_port);
std::vector<std::string> GetLocalIPv4Addresses();
std::vector<std::string> GetBroadcastAddresses();

} // namespace net
} // namespace bkvm
