#pragma once

#include "core/crypto.h"
#include "core/types.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace bkvm {

enum class MsgType : uint8_t {
    Heartbeat = 1,
    HeartbeatAck = 2,
    MachineMetaUpdate = 3,
    LayoutSync = 4,
    GroupKick = 5,

    MouseMoveRel = 10,
    MouseMoveAbs = 11,
    MouseButton = 12,
    MouseWheel = 13,
    KeyEvent = 14,
    ReleaseAllKeys = 15,

    FocusEnter = 20,
    FocusLeave = 21,
    FocusSwitch = 22,
    LockScreen = 23,

    ClipText = 30,
    ClipImage = 31,
    FileClipOffer = 32,
    FileClipRequest = 33,
    FileClipClear = 34,

    FileTransferStart = 40,
    FileEntryHeader = 41,
    FileDataChunk = 42,
    FileEntryEnd = 43,
    FileTransferComplete = 44,
    FileTransferCancel = 45,
};

struct HelloPacket {
    uint32_t magic = kProtocolMagic;
    uint16_t version = kProtocolVersion;
    ChannelType channel_type = ChannelType::Control;
    uint64_t machine_id = 0;
    uint16_t tcp_port = kDefaultTcpPort;
    ScreenRect virtual_screen;
    crypto::Nonce16 nonce{};
    std::string name_utf8;
    crypto::Digest32 auth_hmac{};
};

struct DiscoveryBeacon {
    uint32_t magic = kDiscoveryMagic;
    uint16_t version = kProtocolVersion;
    uint16_t tcp_port = kDefaultTcpPort;
    uint64_t machine_id = 0;
    uint64_t timestamp_sec = 0;
    ScreenRect virtual_screen;
    std::string name_utf8;
    std::array<uint8_t, 16> auth_tag{};
};

class ByteWriter {
public:
    void WriteU8(uint8_t v);
    void WriteU16(uint16_t v);
    void WriteU32(uint32_t v);
    void WriteU64(uint64_t v);
    void WriteI32(int32_t v);
    void WriteF64(double v);
    void WriteBytes(const void* data, size_t len);
    void WriteString(const std::string& s);
    void WriteScreenRect(const ScreenRect& r);

    const std::vector<uint8_t>& Data() const { return buf_; }
    std::vector<uint8_t> Take() { return std::move(buf_); }

private:
    std::vector<uint8_t> buf_;
};

class ByteReader {
public:
    ByteReader(const uint8_t* data, size_t len);

    bool ReadU8(uint8_t& out);
    bool ReadU16(uint16_t& out);
    bool ReadU32(uint32_t& out);
    bool ReadU64(uint64_t& out);
    bool ReadI32(int32_t& out);
    bool ReadF64(double& out);
    bool ReadBytes(void* out, size_t len);
    bool ReadString(std::string& out, size_t max_len = 65536);
    bool ReadScreenRect(ScreenRect& out);
    size_t Remaining() const { return len_ - pos_; }

private:
    const uint8_t* data_;
    size_t len_;
    size_t pos_ = 0;
};

struct GroupInvitePacket {
    uint32_t magic = kInviteMagic;
    uint16_t version = kProtocolVersion;
    uint16_t tcp_port = kDefaultTcpPort;
    uint64_t machine_id = 0;
    uint64_t invite_id = 0;
    uint64_t timestamp_sec = 0;
    std::string sender_name_utf8;
    std::string security_key;
};

// Discovery beacon serialization & authentication
std::vector<uint8_t> EncodeDiscoveryBeacon(const DiscoveryBeacon& b, const crypto::Key32& master_key);
bool DecodeDiscoveryBeacon(const uint8_t* data, size_t len, const crypto::Key32& master_key,
                           DiscoveryBeacon& out_beacon, bool& out_auth_ok);

// One-click LAN group invite serialization (AES-256-GCM authenticated)
std::vector<uint8_t> EncodeGroupInvitePacket(const GroupInvitePacket& pkt);
bool DecodeGroupInvitePacket(const uint8_t* data, size_t len, GroupInvitePacket& out_pkt);

// Handshake HelloPacket serialization & authentication
std::vector<uint8_t> EncodeHelloPacket(const HelloPacket& pkt, const crypto::Key32& master_key);
bool DecodeHelloPacket(const uint8_t* data, size_t len, const crypto::Key32& master_key,
                       HelloPacket& out_pkt, bool& out_auth_ok);

// Encrypted framed channel: [uint32_le payload_len][uint64_le seq][ciphertext][tag16]
class EncryptedChannel {
public:
    void Init(
        const crypto::Key32& send_key,
        const std::array<uint8_t, 4>& send_nonce_prefix,
        const crypto::Key32& recv_key,
        const std::array<uint8_t, 4>& recv_nonce_prefix);

    bool Seal(MsgType type, const uint8_t* body, size_t body_len, std::vector<uint8_t>& out_frame,
              size_t max_payload = kMaxDataFrameBytes);
    bool Open(const uint8_t* frame_after_len, size_t frame_after_len_size,
              MsgType& out_type, std::vector<uint8_t>& out_body,
              size_t max_payload = kMaxDataFrameBytes);

    uint64_t SendSeq() const { return send_seq_; }
    uint64_t RecvSeq() const { return recv_seq_; }

private:
    crypto::Key32 send_key_{};
    crypto::Key32 recv_key_{};
    std::array<uint8_t, 4> send_prefix_{};
    std::array<uint8_t, 4> recv_prefix_{};
    uint64_t send_seq_ = 0;
    uint64_t recv_seq_ = 0;
    bool initialized_ = false;
};

// Canonical wire format for FocusEnter / FocusSwitch: [u8 edge][f64 norm_pos] (9 bytes).
// DecodeFocusMsg also accepts legacy 17-byte [u64][u8 edge][f64 norm_pos] frames from v1.2.0 service mode.
std::vector<uint8_t> EncodeFocusMsg(Edge edge, double norm_pos);
bool DecodeFocusMsg(const uint8_t* data, size_t len, Edge& out_edge, double& out_norm_pos);

} // namespace bkvm
