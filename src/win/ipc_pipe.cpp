#include "win/ipc_pipe.h"

#include <sddl.h>
#include <algorithm>
#include <cstring>

namespace bkvm {
namespace win {

namespace {

#pragma pack(push, 1)
struct IpcHeader {
    uint16_t type;
    uint16_t reserved;
    uint32_t length;
};
#pragma pack(pop)

// Always wait for cancellation completion before OVERLAPPED goes out of scope.
void CancelAndDrain(HANDLE h, OVERLAPPED* ov) {
    CancelIoEx(h, ov);
    DWORD tmp = 0;
    GetOverlappedResult(h, ov, &tmp, TRUE);
}

bool OverlappedReadExact(HANDLE pipe, uint8_t* buf, size_t len, HANDLE read_ev,
                         HANDLE stop_ev, std::atomic<bool>* conn_stop) {
    size_t done = 0;
    while (done < len) {
        if (conn_stop && conn_stop->load()) return false;
        ResetEvent(read_ev);
        OVERLAPPED ov{};
        ov.hEvent = read_ev;
        DWORD want = static_cast<DWORD>(std::min<size_t>(len - done, 65536));
        DWORD got = 0;
        BOOL ok = ReadFile(pipe, buf + done, want, &got, &ov);
        if (ok) {
            if (got == 0) return false;
            done += got;
            continue;
        }
        DWORD err = GetLastError();
        if (err != ERROR_IO_PENDING) return false;

        HANDLE waits[2] = {read_ev, stop_ev};
        DWORD w = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
        if (w == WAIT_OBJECT_0) {
            if (!GetOverlappedResult(pipe, &ov, &got, FALSE) || got == 0) {
                return false;
            }
            done += got;
        } else {
            CancelAndDrain(pipe, &ov);
            return false;
        }
    }
    return true;
}

bool OverlappedWriteExact(HANDLE pipe, const uint8_t* buf, size_t len, HANDLE write_ev,
                          HANDLE stop_ev, std::atomic<bool>* conn_stop) {
    size_t done = 0;
    while (done < len) {
        if (conn_stop && conn_stop->load()) return false;
        ResetEvent(write_ev);
        OVERLAPPED ov{};
        ov.hEvent = write_ev;
        DWORD want = static_cast<DWORD>(std::min<size_t>(len - done, 65536));
        DWORD written = 0;
        BOOL ok = WriteFile(pipe, buf + done, want, &written, &ov);
        if (ok) {
            done += written;
            continue;
        }
        DWORD err = GetLastError();
        if (err != ERROR_IO_PENDING) return false;

        HANDLE waits[2] = {write_ev, stop_ev};
        DWORD w = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
        if (w == WAIT_OBJECT_0) {
            if (!GetOverlappedResult(pipe, &ov, &written, FALSE)) {
                return false;
            }
            done += written;
        } else {
            CancelAndDrain(pipe, &ov);
            return false;
        }
    }
    return true;
}

bool ReadIpcFrame(HANDLE pipe, IpcType& out_type, std::vector<uint8_t>& out_payload,
                  HANDLE read_ev, HANDLE stop_ev, std::atomic<bool>* conn_stop) {
    IpcHeader hdr{};
    if (!OverlappedReadExact(pipe, reinterpret_cast<uint8_t*>(&hdr), sizeof(hdr), read_ev, stop_ev, conn_stop)) {
        return false;
    }
    if (hdr.length > kMaxIpcPayloadBytes) return false;
    out_type = static_cast<IpcType>(hdr.type);
    out_payload.resize(hdr.length);
    if (hdr.length > 0) {
        if (!OverlappedReadExact(pipe, out_payload.data(), hdr.length, read_ev, stop_ev, conn_stop)) {
            return false;
        }
    }
    return true;
}

bool WriteIpcFrame(HANDLE pipe, IpcType type, const std::vector<uint8_t>& payload,
                   HANDLE write_ev, HANDLE stop_ev, std::atomic<bool>* conn_stop) {
    if (payload.size() > kMaxIpcPayloadBytes) return false;
    IpcHeader hdr{};
    hdr.type = static_cast<uint16_t>(type);
    hdr.reserved = 0;
    hdr.length = static_cast<uint32_t>(payload.size());
    if (!OverlappedWriteExact(pipe, reinterpret_cast<const uint8_t*>(&hdr), sizeof(hdr), write_ev, stop_ev, conn_stop)) {
        return false;
    }
    if (!payload.empty()) {
        if (!OverlappedWriteExact(pipe, payload.data(), payload.size(), write_ev, stop_ev, conn_stop)) {
            return false;
        }
    }
    return true;
}

} // namespace

// ---------------------- IpcPipeServer ----------------------

IpcPipeServer::~IpcPipeServer() {
    Stop();
}

HANDLE IpcPipeServer::CreateSecurePipeInstance() {
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = FALSE;
    // Allow SYSTEM, Administrators, and Authenticated Users (interactive session UI)
    PSECURITY_DESCRIPTOR sd = nullptr;
    ConvertStringSecurityDescriptorToSecurityDescriptorW(
        L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;GRGW;;;AU)",
        SDDL_REVISION_1, &sd, nullptr);
    sa.lpSecurityDescriptor = sd;

    HANDLE h = CreateNamedPipeW(
        kIpcPipeName,
        PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
        1,
        65536,
        65536,
        0,
        sd ? &sa : nullptr);

    if (sd) LocalFree(sd);
    return h;
}

bool IpcPipeServer::Start(MessageFn on_msg, ConnFn on_connect, ConnFn on_disconnect) {
    Stop();
    on_msg_ = std::move(on_msg);
    on_connect_ = std::move(on_connect);
    on_disconnect_ = std::move(on_disconnect);

    stop_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!stop_event_) return false;

    running_ = true;
    server_thread_ = std::thread(&IpcPipeServer::ServerLoop, this);
    return true;
}

void IpcPipeServer::Stop() {
    running_ = false;
    if (stop_event_) SetEvent(stop_event_);
    if (active_conn_stop_) active_conn_stop_->store(true);
    queue_cv_.notify_all();

    if (server_thread_.joinable()) {
        server_thread_.join();
    }
    if (stop_event_) {
        CloseHandle(stop_event_);
        stop_event_ = nullptr;
    }
    active_pipe_ = INVALID_HANDLE_VALUE;
    active_conn_stop_ = nullptr;
    connected_ = false;
}

bool IpcPipeServer::Send(IpcType type, const uint8_t* data, size_t len) {
    if (!connected_.load() || len > kMaxIpcPayloadBytes) return false;
    IpcMessage msg;
    msg.type = type;
    if (data && len > 0) msg.payload.assign(data, data + len);
    {
        std::lock_guard<std::mutex> lock(queue_mutex_);
        if (send_queue_.size() > 512) {
            if (type == IpcType::Snapshot || type == IpcType::LogLine) {
                return false;
            }
        }
        send_queue_.push_back(std::move(msg));
    }
    queue_cv_.notify_one();
    return true;
}

void IpcPipeServer::RunWriterLoop(HANDLE pipe, std::atomic<bool>* conn_stop, HANDLE stop_ev) {
    HANDLE write_ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!write_ev) {
        conn_stop->store(true);
        return;
    }

    while (running_.load() && !conn_stop->load()) {
        IpcMessage msg;
        {
            std::unique_lock<std::mutex> lk(queue_mutex_);
            queue_cv_.wait_for(lk, std::chrono::milliseconds(200), [&]() {
                return !send_queue_.empty() || !running_.load() || conn_stop->load();
            });
            if (!running_.load() || conn_stop->load()) break;
            if (send_queue_.empty()) continue;
            msg = std::move(send_queue_.front());
            send_queue_.pop_front();
        }
        if (!WriteIpcFrame(pipe, msg.type, msg.payload, write_ev, stop_ev, conn_stop)) {
            conn_stop->store(true);
            SetEvent(stop_ev);
            break;
        }
    }

    CloseHandle(write_ev);
}

void IpcPipeServer::ServerLoop() {
    while (running_.load()) {
        HANDLE pipe = CreateSecurePipeInstance();
        if (pipe == INVALID_HANDLE_VALUE) {
            WaitForSingleObject(stop_event_, 300);
            continue;
        }

        HANDLE conn_ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!conn_ev) {
            CloseHandle(pipe);
            break;
        }
        OVERLAPPED ov{};
        ov.hEvent = conn_ev;
        BOOL ok = ConnectNamedPipe(pipe, &ov);
        bool client_connected = false;
        if (!ok) {
            DWORD err = GetLastError();
            if (err == ERROR_PIPE_CONNECTED) {
                client_connected = true;
            } else if (err == ERROR_IO_PENDING) {
                HANDLE waits[2] = {conn_ev, stop_event_};
                DWORD w = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
                if (w == WAIT_OBJECT_0) {
                    DWORD tmp = 0;
                    client_connected = GetOverlappedResult(pipe, &ov, &tmp, FALSE) != FALSE;
                } else {
                    CancelAndDrain(pipe, &ov);
                }
            }
        } else {
            client_connected = true;
        }
        CloseHandle(conn_ev);

        if (!client_connected || !running_.load()) {
            CloseHandle(pipe);
            if (!running_.load()) break;
            continue;
        }

        HANDLE conn_stop_ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        HANDLE read_ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!conn_stop_ev || !read_ev) {
            if (conn_stop_ev) CloseHandle(conn_stop_ev);
            if (read_ev) CloseHandle(read_ev);
            CloseHandle(pipe);
            continue;
        }

        std::atomic<bool> conn_stop{false};
        {
            std::lock_guard<std::mutex> lk(queue_mutex_);
            send_queue_.clear();
        }
        active_pipe_ = pipe;
        active_conn_stop_ = &conn_stop;
        connected_ = true;

        std::thread writer(&IpcPipeServer::RunWriterLoop, this, pipe, &conn_stop, conn_stop_ev);

        if (on_connect_) on_connect_();

        // Read loop on server thread
        while (running_.load() && !conn_stop.load()) {
            IpcType type = IpcType::Snapshot;
            std::vector<uint8_t> payload;
            HANDLE waits_stop = (WaitForSingleObject(stop_event_, 0) == WAIT_OBJECT_0) ? stop_event_ : conn_stop_ev;
            if (!ReadIpcFrame(pipe, type, payload, read_ev, waits_stop, &conn_stop)) {
                break;
            }
            if (on_msg_) on_msg_(type, payload.data(), payload.size());
        }

        connected_ = false;
        conn_stop.store(true);
        SetEvent(conn_stop_ev);
        queue_cv_.notify_all();
        if (writer.joinable()) writer.join();

        active_pipe_ = INVALID_HANDLE_VALUE;
        active_conn_stop_ = nullptr;
        CloseHandle(read_ev);
        CloseHandle(conn_stop_ev);
        DisconnectNamedPipe(pipe);
        CloseHandle(pipe);

        if (on_disconnect_) on_disconnect_();
    }
}

// ---------------------- IpcPipeClient ----------------------

IpcPipeClient::~IpcPipeClient() {
    Disconnect();
}

bool IpcPipeClient::Connect(DWORD timeout_ms, MessageFn on_msg, DisconnFn on_disconnect) {
    Disconnect();
    on_msg_ = std::move(on_msg);
    on_disconnect_ = std::move(on_disconnect);

    DWORD start = GetTickCount();
    HANDLE h = INVALID_HANDLE_VALUE;
    while (true) {
        h = CreateFileW(
            kIpcPipeName,
            GENERIC_READ | GENERIC_WRITE,
            0,
            nullptr,
            OPEN_EXISTING,
            FILE_FLAG_OVERLAPPED,
            nullptr);
        if (h != INVALID_HANDLE_VALUE) break;
        DWORD err = GetLastError();
        if (err == ERROR_PIPE_BUSY) {
            WaitNamedPipeW(kIpcPipeName, 200);
        } else {
            if (GetTickCount() - start >= timeout_ms) return false;
            Sleep(100);
        }
        if (GetTickCount() - start >= timeout_ms) return false;
    }

    stop_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!stop_event_) {
        CloseHandle(h);
        return false;
    }

    pipe_ = h;
    running_ = true;
    connected_ = true;
    {
        std::lock_guard<std::mutex> lk(queue_mutex_);
        send_queue_.clear();
    }

    read_thread_ = std::thread(&IpcPipeClient::ReadLoop, this);
    write_thread_ = std::thread(&IpcPipeClient::WriteLoop, this);
    return true;
}

void IpcPipeClient::Disconnect() {
    running_ = false;
    connected_ = false;
    if (stop_event_) SetEvent(stop_event_);
    queue_cv_.notify_all();

    if (read_thread_.joinable()) {
        if (read_thread_.get_id() == std::this_thread::get_id()) read_thread_.detach();
        else read_thread_.join();
    }
    if (write_thread_.joinable()) {
        if (write_thread_.get_id() == std::this_thread::get_id()) write_thread_.detach();
        else write_thread_.join();
    }
    if (pipe_ != INVALID_HANDLE_VALUE) {
        CloseHandle(pipe_);
        pipe_ = INVALID_HANDLE_VALUE;
    }
    if (stop_event_) {
        CloseHandle(stop_event_);
        stop_event_ = nullptr;
    }
}

bool IpcPipeClient::Send(IpcType type, const uint8_t* data, size_t len) {
    if (!connected_.load() || len > kMaxIpcPayloadBytes) return false;
    IpcMessage msg;
    msg.type = type;
    if (data && len > 0) msg.payload.assign(data, data + len);
    {
        std::lock_guard<std::mutex> lk(queue_mutex_);
        send_queue_.push_back(std::move(msg));
    }
    queue_cv_.notify_one();
    return true;
}

void IpcPipeClient::ReadLoop() {
    HANDLE read_ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!read_ev) {
        connected_ = false;
        running_ = false;
        if (stop_event_) SetEvent(stop_event_);
        if (on_disconnect_) on_disconnect_();
        return;
    }

    while (running_.load() && connected_.load()) {
        IpcType type = IpcType::Snapshot;
        std::vector<uint8_t> payload;
        if (!ReadIpcFrame(pipe_, type, payload, read_ev, stop_event_, nullptr)) {
            break;
        }
        if (on_msg_) on_msg_(type, payload.data(), payload.size());
    }

    CloseHandle(read_ev);
    bool was_running = running_.exchange(false);
    connected_ = false;
    if (stop_event_) SetEvent(stop_event_);
    queue_cv_.notify_all();
    if (was_running && on_disconnect_) on_disconnect_();
}

void IpcPipeClient::WriteLoop() {
    HANDLE write_ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!write_ev) {
        connected_ = false;
        if (stop_event_) SetEvent(stop_event_);
        return;
    }

    while (running_.load() && connected_.load()) {
        IpcMessage msg;
        {
            std::unique_lock<std::mutex> lk(queue_mutex_);
            queue_cv_.wait_for(lk, std::chrono::milliseconds(200), [&]() {
                return !send_queue_.empty() || !running_.load() || !connected_.load();
            });
            if (!running_.load() || !connected_.load()) break;
            if (send_queue_.empty()) continue;
            msg = std::move(send_queue_.front());
            send_queue_.pop_front();
        }
        if (!WriteIpcFrame(pipe_, msg.type, msg.payload, write_ev, stop_event_, nullptr)) {
            connected_ = false;
            if (stop_event_) SetEvent(stop_event_);
            break;
        }
    }

    CloseHandle(write_ev);
}

} // namespace win
} // namespace bkvm
