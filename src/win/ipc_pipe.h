#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <windows.h>

namespace bkvm {
namespace win {

constexpr const wchar_t* kIpcPipeName = L"\\\\.\\pipe\\BorderlessKVM_ServicePipe_v1";
constexpr size_t kMaxIpcPayloadBytes = 36 * 1024 * 1024;

enum class IpcType : uint16_t {
    Snapshot = 1,
    UpdateConfig = 2,
    ReconnectAll = 3,
    ClearLogs = 4,
    LogLine = 5,
    LockAll = 6,

    ClipTextLocal = 20,
    ClipTextRemote = 21,
    ClipImageLocal = 22,
    ClipImageRemote = 23,

    FileClipOfferLocal = 30,
    FileClipOfferRemote = 31,
    FileClipRequestPull = 32,
    FileClipClearLocal = 33,
    FileClipClearRemote = 34,
    PasteKeyPressed = 35,
    SetRemoteOfferActive = 36,

    TransferProgress = 42,
    TransferComplete = 43,
    CancelTransfer = 44,
    RemotePullCanceled = 45,
    SendFilesToPeer = 46,

    FocusGlow = 50,
    SendGroupInvite = 51,
    GroupInviteReceived = 52,
    KickPeerFromGroup = 53,
    KickedFromGroup = 54,
};

struct IpcMessage {
    IpcType type = IpcType::Snapshot;
    std::vector<uint8_t> payload;
};

// Full-duplex FILE_FLAG_OVERLAPPED Named Pipe Server (used by --worker)
class IpcPipeServer {
public:
    using MessageFn = std::function<void(IpcType type, const uint8_t* data, size_t len)>;
    using ConnFn = std::function<void()>;

    IpcPipeServer() = default;
    ~IpcPipeServer();

    bool Start(MessageFn on_msg, ConnFn on_connect = nullptr, ConnFn on_disconnect = nullptr);
    void Stop();

    // Non-blocking enqueue to outgoing writer thread
    bool Send(IpcType type, const uint8_t* data, size_t len);
    bool Send(IpcType type, const std::vector<uint8_t>& payload) {
        return Send(type, payload.data(), payload.size());
    }
    bool IsConnected() const { return connected_.load(); }

private:
    void ServerLoop();
    void RunWriterLoop(HANDLE pipe, std::atomic<bool>* conn_stop, HANDLE stop_ev);
    HANDLE CreateSecurePipeInstance();

    std::atomic<bool> running_{false};
    std::atomic<bool> connected_{false};
    HANDLE stop_event_ = nullptr;
    HANDLE active_pipe_ = INVALID_HANDLE_VALUE;
    std::atomic<bool>* active_conn_stop_ = nullptr;

    std::mutex queue_mutex_;
    std::condition_variable queue_cv_;
    std::deque<IpcMessage> send_queue_;

    std::thread server_thread_;
    MessageFn on_msg_;
    ConnFn on_connect_;
    ConnFn on_disconnect_;
};

// Full-duplex FILE_FLAG_OVERLAPPED Named Pipe Client (used by UI when service is active)
class IpcPipeClient {
public:
    using MessageFn = std::function<void(IpcType type, const uint8_t* data, size_t len)>;
    using DisconnFn = std::function<void()>;

    IpcPipeClient() = default;
    ~IpcPipeClient();

    bool Connect(DWORD timeout_ms, MessageFn on_msg, DisconnFn on_disconnect = nullptr);
    void Disconnect();

    // Non-blocking enqueue to outgoing writer thread
    bool Send(IpcType type, const uint8_t* data, size_t len);
    bool Send(IpcType type, const std::vector<uint8_t>& payload) {
        return Send(type, payload.data(), payload.size());
    }
    bool IsConnected() const { return connected_.load(); }

private:
    void ReadLoop();
    void WriteLoop();

    std::atomic<bool> running_{false};
    std::atomic<bool> connected_{false};
    HANDLE pipe_ = INVALID_HANDLE_VALUE;
    HANDLE stop_event_ = nullptr;

    std::mutex queue_mutex_;
    std::condition_variable queue_cv_;
    std::deque<IpcMessage> send_queue_;

    std::thread read_thread_;
    std::thread write_thread_;
    MessageFn on_msg_;
    DisconnFn on_disconnect_;
};

} // namespace win
} // namespace bkvm
