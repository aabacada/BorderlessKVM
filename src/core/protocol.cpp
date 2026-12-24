#include "core/protocol.h"

#include <cmath>
#include <cstring>

namespace bkvm {

void ByteWriter::WriteU8(uint8_t v) { buf_.push_back(v); }

void ByteWriter::WriteU16(uint16_t v) {
    buf_.push_back(uint8_t(v & 0xFFu));
    buf_.push_back(uint8_t((v >> 8) & 0xFFu));
}

void ByteWriter::WriteU32(uint32_t v) {
    for (int i = 0; i < 4; ++i) buf_.push_back(uint8_t((v >> (i * 8)) & 0xFFu));
}

void ByteWriter::WriteU64(uint64_t v) {
    for (int i = 0; i < 8; ++i) buf_.push_back(uint8_t((v >> (i * 8)) & 0xFFu));
}

void ByteWriter::WriteI32(int32_t v) {
    WriteU32(static_cast<uint32_t>(v));
}

void ByteWriter::WriteF64(double v) {
    uint64_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    WriteU64(bits);
}

void ByteWriter::WriteBytes(const void* data, size_t len) {
    if (len == 0) return;
    const auto* p = static_cast<const uint8_t*>(data);
    buf_.insert(buf_.end(), p, p + len);
}

void ByteWriter::WriteString(const std::string& s) {
    WriteU32(static_cast<uint32_t>(s.size()));
    WriteBytes(s.data(), s.size());
}

void ByteWriter::WriteScreenRect(const ScreenRect& r) {
    WriteI32(r.left);
    WriteI32(r.top);
    WriteI32(r.width);
    WriteI32(r.height);
}

ByteReader::ByteReader(const uint8_t* data, size_t len) : data_(data), len_(len) {}

bool ByteReader::ReadU8(uint8_t& out) {
    if (Remaining() < 1) return false;
    out = data_[pos_++];
    return true;
}

bool ByteReader::ReadU16(uint16_t& out) {
    if (Remaining() < 2) return false;
    out = uint16_t(data_[pos_]) | (uint16_t(data_[pos_ + 1]) << 8);
    pos_ += 2;
    return true;
}

bool ByteReader::ReadU32(uint32_t& out) {
    if (Remaining() < 4) return false;
    out = uint32_t(data_[pos_]) |
          (uint32_t(data_[pos_ + 1]) << 8) |
          (uint32_t(data_[pos_ + 2]) << 16) |
          (uint32_t(data_[pos_ + 3]) << 24);
    pos_ += 4;
    return true;
}

bool ByteReader::ReadU64(uint64_t& out) {
    if (Remaining() < 8) return false;
    out = 0;
    for (int i = 0; i < 8; ++i) {
        out |= uint64_t(data_[pos_ + i]) << (i * 8);
    }
    pos_ += 8;
    return true;
}

bool ByteReader::ReadI32(int32_t& out) {
    uint32_t v = 0;
    if (!ReadU32(v)) return false;
    out = static_cast<int32_t>(v);
    return true;
}

bool ByteReader::ReadF64(double& out) {
    uint64_t bits = 0;
    if (!ReadU64(bits)) return false;
    std::memcpy(&out, &bits, sizeof(out));
    return true;
}

bool ByteReader::ReadBytes(void* out, size_t len) {
    if (Remaining() < len) return false;
    if (len > 0) std::memcpy(out, data_ + pos_, len);
    pos_ += len;
    return true;
}

bool ByteReader::ReadString(std::string& out, size_t max_len) {
    uint32_t len = 0;
    if (!ReadU32(len)) return false;
    if (len > max_len || Remaining() < len) return false;
    out.assign(reinterpret_cast<const char*>(data_ + pos_), len);
    pos_ += len;
    return true;
}

bool ByteReader::ReadScreenRect(ScreenRect& out) {
    return ReadI32(out.left) && ReadI32(out.top) && ReadI32(out.width) && ReadI32(out.height);
}

std::vector<uint8_t> EncodeDiscoveryBeacon(const DiscoveryBeacon& b, const crypto::Key32& master_key) {
    ByteWriter w;
    w.WriteU32(kDiscoveryMagic);
    w.WriteU16(kProtocolVersion);
    w.WriteU16(b.tcp_port);
    w.WriteU64(b.machine_id);
    w.WriteU64(b.timestamp_sec);
    w.WriteScreenRect(b.virtual_screen);
    std::string truncated_name = b.name_utf8.substr(0, 128);
    w.WriteString(truncated_name);

    const auto& body = w.Data();
    crypto::Digest32 mac = crypto::HmacSha256(master_key.data(), master_key.size(), body.data(), body.size());
    w.WriteBytes(mac.data(), 16);
    return w.Take();
}

bool DecodeDiscoveryBeacon(const uint8_t* data, size_t len, const crypto::Key32& master_key,
                           DiscoveryBeacon& out_beacon, bool& out_auth_ok) {
    out_auth_ok = false;
    if (!data || len < 4 + 2 + 2 + 8 + 8 + 16 + 4 + 16) return false;
    const size_t body_len = len - 16;
    ByteReader r(data, body_len);
    if (!r.ReadU32(out_beacon.magic) || out_beacon.magic != kDiscoveryMagic) return false;
    if (!r.ReadU16(out_beacon.version) || out_beacon.version != kProtocolVersion) return false;
    if (!r.ReadU16(out_beacon.tcp_port)) return false;
    if (!r.ReadU64(out_beacon.machine_id) || out_beacon.machine_id == 0) return false;
    if (!r.ReadU64(out_beacon.timestamp_sec)) return false;
    if (!r.ReadScreenRect(out_beacon.virtual_screen)) return false;
    if (!r.ReadString(out_beacon.name_utf8, 256)) return false;
    if (r.Remaining() != 0) return false;

    std::memcpy(out_beacon.auth_tag.data(), data + body_len, 16);
    crypto::Digest32 mac = crypto::HmacSha256(master_key.data(), master_key.size(), data, body_len);
    out_auth_ok = crypto::ConstantTimeEqual(mac.data(), out_beacon.auth_tag.data(), 16);
    return true;
}

std::vector<uint8_t> EncodeGroupInvitePacket(const GroupInvitePacket& pkt) {
    ByteWriter hdr;
    hdr.WriteU32(kInviteMagic);
    hdr.WriteU16(kProtocolVersion);
    hdr.WriteU16(pkt.tcp_port);
    hdr.WriteU64(pkt.machine_id);
    hdr.WriteU64(pkt.invite_id);
    hdr.WriteU64(pkt.timestamp_sec);
    const std::vector<uint8_t>& aad = hdr.Data(); // 32 bytes

    ByteWriter plain;
    plain.WriteString(pkt.sender_name_utf8.substr(0, 128));
    plain.WriteString(pkt.security_key.substr(0, 128));
    const std::vector<uint8_t>& pt = plain.Data();

    crypto::Nonce12 nonce{};
    crypto::RandomBytes(nonce.data(), nonce.size());
    crypto::Key32 key = crypto::Sha256("BorderlessKVM-LAN-GroupInvite-v1");
    std::vector<uint8_t> ct(pt.size());
    crypto::Tag16 tag{};
    if (!crypto::Aes256GcmEncrypt(key, nonce, aad.data(), aad.size(), pt.data(), pt.size(), ct.data(), tag)) {
        return {};
    }

    ByteWriter out;
    out.WriteBytes(aad.data(), aad.size());
    out.WriteBytes(nonce.data(), nonce.size());
    out.WriteU32(static_cast<uint32_t>(ct.size()));
    out.WriteBytes(ct.data(), ct.size());
    out.WriteBytes(tag.data(), tag.size());
    return out.Take();
}

bool DecodeGroupInvitePacket(const uint8_t* data, size_t len, GroupInvitePacket& out_pkt) {
    constexpr size_t kAadLen = 4 + 2 + 2 + 8 + 8 + 8; // 32
    if (!data || len < kAadLen + 12 + 4 + 16) return false;

    ByteReader r(data, len);
    if (!r.ReadU32(out_pkt.magic) || out_pkt.magic != kInviteMagic) return false;
    if (!r.ReadU16(out_pkt.version) || out_pkt.version != kProtocolVersion) return false;
    if (!r.ReadU16(out_pkt.tcp_port)) return false;
    if (!r.ReadU64(out_pkt.machine_id) || out_pkt.machine_id == 0) return false;
    if (!r.ReadU64(out_pkt.invite_id) || out_pkt.invite_id == 0) return false;
    if (!r.ReadU64(out_pkt.timestamp_sec)) return false;

    crypto::Nonce12 nonce{};
    uint32_t ct_len = 0;
    if (!r.ReadBytes(nonce.data(), nonce.size())) return false;
    if (!r.ReadU32(ct_len) || ct_len == 0 || ct_len > 1024 || r.Remaining() != ct_len + 16) return false;

    std::vector<uint8_t> ct(ct_len);
    crypto::Tag16 tag{};
    if (!r.ReadBytes(ct.data(), ct_len)) return false;
    if (!r.ReadBytes(tag.data(), tag.size())) return false;

    crypto::Key32 key = crypto::Sha256("BorderlessKVM-LAN-GroupInvite-v1");
    std::vector<uint8_t> pt(ct_len);
    if (!crypto::Aes256GcmDecrypt(key, nonce, data, kAadLen, ct.data(), ct_len, tag, pt.data())) {
        return false;
    }

    ByteReader pr(pt.data(), pt.size());
    if (!pr.ReadString(out_pkt.sender_name_utf8, 128)) return false;
    if (!pr.ReadString(out_pkt.security_key, 128)) return false;
    if (pr.Remaining() != 0 || out_pkt.security_key.empty()) return false;
    return true;
}

std::vector<uint8_t> EncodeHelloPacket(const HelloPacket& pkt, const crypto::Key32& master_key) {
    ByteWriter w;
    w.WriteU32(kProtocolMagic);
    w.WriteU16(kProtocolVersion);
    w.WriteU8(static_cast<uint8_t>(pkt.channel_type));
    w.WriteU64(pkt.machine_id);
    w.WriteU16(pkt.tcp_port);
    w.WriteScreenRect(pkt.virtual_screen);
    w.WriteBytes(pkt.nonce.data(), pkt.nonce.size());
    w.WriteString(pkt.name_utf8.substr(0, 128));

    const auto& body = w.Data();
    crypto::Digest32 mac = crypto::HmacSha256(master_key.data(), master_key.size(), body.data(), body.size());
    w.WriteBytes(mac.data(), mac.size());
    return w.Take();
}

bool DecodeHelloPacket(const uint8_t* data, size_t len, const crypto::Key32& master_key,
                       HelloPacket& out_pkt, bool& out_auth_ok) {
    out_auth_ok = false;
    if (!data || len < 32 + 4 + 2 + 1 + 8 + 2 + 16 + 16 + 4) return false;
    const size_t body_len = len - 32;
    ByteReader r(data, body_len);
    uint8_t ch = 0;
    if (!r.ReadU32(out_pkt.magic) || out_pkt.magic != kProtocolMagic) return false;
    if (!r.ReadU16(out_pkt.version) || out_pkt.version != kProtocolVersion) return false;
    if (!r.ReadU8(ch)) return false;
    if (ch != uint8_t(ChannelType::Control) && ch != uint8_t(ChannelType::Data)) return false;
    out_pkt.channel_type = static_cast<ChannelType>(ch);
    if (!r.ReadU64(out_pkt.machine_id) || out_pkt.machine_id == 0) return false;
    if (!r.ReadU16(out_pkt.tcp_port)) return false;
    if (!r.ReadScreenRect(out_pkt.virtual_screen)) return false;
    if (!r.ReadBytes(out_pkt.nonce.data(), out_pkt.nonce.size())) return false;
    if (!r.ReadString(out_pkt.name_utf8, 256)) return false;
    if (r.Remaining() != 0) return false;

    std::memcpy(out_pkt.auth_hmac.data(), data + body_len, 32);
    crypto::Digest32 mac = crypto::HmacSha256(master_key.data(), master_key.size(), data, body_len);
    out_auth_ok = crypto::ConstantTimeEqual(mac.data(), out_pkt.auth_hmac.data(), 32);
    return true;
}

void EncryptedChannel::Init(
    const crypto::Key32& send_key,
    const std::array<uint8_t, 4>& send_nonce_prefix,
    const crypto::Key32& recv_key,
    const std::array<uint8_t, 4>& recv_nonce_prefix) {
    send_key_ = send_key;
    send_prefix_ = send_nonce_prefix;
    recv_key_ = recv_key;
    recv_prefix_ = recv_nonce_prefix;
    send_seq_ = 0;
    recv_seq_ = 0;
    initialized_ = true;
}

static crypto::Nonce12 MakeNonce(const std::array<uint8_t, 4>& prefix, uint64_t seq) {
    crypto::Nonce12 n{};
    std::memcpy(n.data(), prefix.data(), 4);
    for (int i = 0; i < 8; ++i) {
        n[4 + i] = uint8_t((seq >> (i * 8)) & 0xFFu);
    }
    return n;
}

bool EncryptedChannel::Seal(MsgType type, const uint8_t* body, size_t body_len,
                            std::vector<uint8_t>& out_frame, size_t max_payload) {
    if (!initialized_) return false;
    const size_t payload_len = 1 + body_len;
    if (payload_len > max_payload) return false;

    uint64_t seq = ++send_seq_;
    std::vector<uint8_t> plaintext(payload_len);
    plaintext[0] = static_cast<uint8_t>(type);
    if (body && body_len > 0) {
        std::memcpy(plaintext.data() + 1, body, body_len);
    }

    const size_t wire_len = 8 + payload_len + 16;
    uint8_t aad[12];
    for (int i = 0; i < 4; ++i) aad[i] = uint8_t((payload_len >> (i * 8)) & 0xFFu);
    for (int i = 0; i < 8; ++i) aad[4 + i] = uint8_t((seq >> (i * 8)) & 0xFFu);

    crypto::Nonce12 nonce = MakeNonce(send_prefix_, seq);
    out_frame.resize(4 + wire_len);
    for (int i = 0; i < 4; ++i) out_frame[i] = uint8_t((wire_len >> (i * 8)) & 0xFFu);
    std::memcpy(out_frame.data() + 4, aad + 4, 8);

    crypto::Tag16 tag{};
    if (!crypto::Aes256GcmEncrypt(
            send_key_, nonce, aad, sizeof(aad),
            plaintext.data(), plaintext.size(),
            out_frame.data() + 12, tag)) {
        return false;
    }
    std::memcpy(out_frame.data() + 12 + payload_len, tag.data(), 16);
    return true;
}

bool EncryptedChannel::Open(const uint8_t* frame_after_len, size_t frame_after_len_size,
                            MsgType& out_type, std::vector<uint8_t>& out_body,
                            size_t max_payload) {
    if (!initialized_) return false;
    if (!frame_after_len || frame_after_len_size < 8 + 1 + 16) return false;

    const size_t payload_len = frame_after_len_size - 8 - 16;
    if (payload_len > max_payload) return false;

    uint64_t seq = 0;
    for (int i = 0; i < 8; ++i) {
        seq |= uint64_t(frame_after_len[i]) << (i * 8);
    }
    if (seq <= recv_seq_) {
        return false; // Replay or out-of-order rejection
    }

    uint8_t aad[12];
    for (int i = 0; i < 4; ++i) aad[i] = uint8_t((payload_len >> (i * 8)) & 0xFFu);
    std::memcpy(aad + 4, frame_after_len, 8);

    crypto::Nonce12 nonce = MakeNonce(recv_prefix_, seq);
    crypto::Tag16 tag{};
    std::memcpy(tag.data(), frame_after_len + 8 + payload_len, 16);

    std::vector<uint8_t> plaintext(payload_len);
    if (!crypto::Aes256GcmDecrypt(
            recv_key_, nonce, aad, sizeof(aad),
            frame_after_len + 8, payload_len,
            tag, plaintext.data())) {
        return false;
    }

    recv_seq_ = seq;
    out_type = static_cast<MsgType>(plaintext[0]);
    out_body.assign(plaintext.begin() + 1, plaintext.end());
    return true;
}

std::vector<uint8_t> EncodeFocusMsg(Edge edge, double norm_pos) {
    if (!std::isfinite(norm_pos)) norm_pos = 0.5;
    if (norm_pos < 0.0) norm_pos = 0.0;
    if (norm_pos > 1.0) norm_pos = 1.0;
    ByteWriter w;
    w.WriteU8(static_cast<uint8_t>(edge));
    w.WriteF64(norm_pos);
    return w.Take();
}

bool DecodeFocusMsg(const uint8_t* data, size_t len, Edge& out_edge, double& out_norm_pos) {
    if (!data) return false;
    ByteReader r(data, len);
    if (len == 17) {
        uint64_t ignored_id = 0;
        if (!r.ReadU64(ignored_id)) return false;
    } else if (len != 9) {
        return false;
    }
    uint8_t edge_u8 = 0;
    double np = 0.5;
    if (!r.ReadU8(edge_u8) || !r.ReadF64(np)) return false;
    if (edge_u8 < uint8_t(Edge::Left) || edge_u8 > uint8_t(Edge::Bottom)) return false;
    if (!std::isfinite(np)) np = 0.5;
    if (np < 0.0) np = 0.0;
    if (np > 1.0) np = 1.0;
    out_edge = static_cast<Edge>(edge_u8);
    out_norm_pos = np;
    return true;
}

} // namespace bkvm
