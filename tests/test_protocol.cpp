#include "core/protocol.h"
#include "test_harness.h"

#include <cstring>

using namespace bkvm;

bool TestProtocol() {
    crypto::Key32 master = crypto::DeriveMasterKey("TESTKEY123456789");
    crypto::Key32 wrong = crypto::DeriveMasterKey("WRONGKEY00000000");

    // 1. Discovery beacon HMAC auth
    DiscoveryBeacon b;
    b.machine_id = 42;
    b.tcp_port = 24801;
    b.timestamp_sec = 1700000000;
    b.name_utf8 = "测试电脑-A";
    b.virtual_screen = ScreenRect{-1920, 0, 3840, 1080};

    auto b_raw = EncodeDiscoveryBeacon(b, master);
    DiscoveryBeacon b_out;
    bool auth_ok = false;
    CHECK(DecodeDiscoveryBeacon(b_raw.data(), b_raw.size(), master, b_out, auth_ok));
    CHECK(auth_ok);
    CHECK_EQ(b_out.machine_id, 42u);
    CHECK_EQ(b_out.name_utf8, "测试电脑-A");
    CHECK_EQ(b_out.virtual_screen.left, -1920);
    CHECK_EQ(b_out.virtual_screen.width, 3840);

    CHECK(DecodeDiscoveryBeacon(b_raw.data(), b_raw.size(), wrong, b_out, auth_ok));
    CHECK(!auth_ok);

    // 2. HelloPacket auth
    HelloPacket hp;
    hp.channel_type = ChannelType::Control;
    hp.machine_id = 1001;
    hp.tcp_port = 24801;
    hp.name_utf8 = "OfficePC";
    crypto::RandomBytes(hp.nonce.data(), hp.nonce.size());

    auto hp_raw = EncodeHelloPacket(hp, master);
    HelloPacket hp_out;
    CHECK(DecodeHelloPacket(hp_raw.data(), hp_raw.size(), master, hp_out, auth_ok));
    CHECK(auth_ok);
    CHECK_EQ(hp_out.machine_id, 1001u);
    CHECK(DecodeHelloPacket(hp_raw.data(), hp_raw.size(), wrong, hp_out, auth_ok));
    CHECK(!auth_ok);

    // 3. EncryptedChannel roundtrip + replay rejection + tamper rejection
    crypto::Nonce16 c_nonce{}, s_nonce{};
    crypto::RandomBytes(c_nonce.data(), c_nonce.size());
    crypto::RandomBytes(s_nonce.data(), s_nonce.size());

    crypto::Key32 c2s, s2c;
    std::array<uint8_t, 4> c2s_np, s2c_np;
    crypto::DeriveSessionKeys(master, c_nonce, s_nonce, c2s, s2c, c2s_np, s2c_np);

    EncryptedChannel client, server;
    client.Init(c2s, c2s_np, s2c, s2c_np);
    server.Init(s2c, s2c_np, c2s, c2s_np);

    std::string msg = "Hello, 无界键鼠!";
    std::vector<uint8_t> frame1, frame2;
    CHECK(client.Seal(MsgType::ClipText, reinterpret_cast<const uint8_t*>(msg.data()), msg.size(), frame1));
    CHECK(client.Seal(MsgType::Heartbeat, nullptr, 0, frame2));

    MsgType out_type = MsgType::Heartbeat;
    std::vector<uint8_t> out_body;
    CHECK(server.Open(frame1.data() + 4, frame1.size() - 4, out_type, out_body));
    CHECK_EQ(static_cast<int>(out_type), static_cast<int>(MsgType::ClipText));
    CHECK_EQ(std::string(out_body.begin(), out_body.end()), msg);

    // Replay must fail!
    CHECK(!server.Open(frame1.data() + 4, frame1.size() - 4, out_type, out_body));

    // Tampered frame must fail!
    std::vector<uint8_t> bad = frame2;
    bad.back() ^= 0xFF;
    CHECK(!server.Open(bad.data() + 4, bad.size() - 4, out_type, out_body));

    // Valid next frame succeeds!
    CHECK(server.Open(frame2.data() + 4, frame2.size() - 4, out_type, out_body));
    CHECK_EQ(static_cast<int>(out_type), static_cast<int>(MsgType::Heartbeat));

    // 4. LayoutSync, LockScreen, FileClipOffer roundtrips
    {
        ByteWriter w;
        w.WriteU64(7);
        w.WriteU8(1);
        w.WriteU32(2);
        w.WriteU64(101);
        w.WriteU64(202);
        std::vector<uint8_t> f;
        CHECK(client.Seal(MsgType::LayoutSync, w.Data().data(), w.Data().size(), f));
        CHECK(server.Open(f.data() + 4, f.size() - 4, out_type, out_body));
        CHECK_EQ(static_cast<int>(out_type), static_cast<int>(MsgType::LayoutSync));
        ByteReader r(out_body.data(), out_body.size());
        uint64_t ver = 0, id1 = 0, id2 = 0;
        uint8_t m = 0;
        uint32_t cnt = 0;
        CHECK(r.ReadU64(ver) && r.ReadU8(m) && r.ReadU32(cnt) && r.ReadU64(id1) && r.ReadU64(id2));
        CHECK_EQ(ver, 7u);
        CHECK_EQ(cnt, 2u);
        CHECK_EQ(id1, 101u);
        CHECK_EQ(id2, 202u);
    }
    {
        std::vector<uint8_t> f;
        CHECK(client.Seal(MsgType::LockScreen, nullptr, 0, f));
        CHECK(server.Open(f.data() + 4, f.size() - 4, out_type, out_body));
        CHECK_EQ(static_cast<int>(out_type), static_cast<int>(MsgType::LockScreen));
    }
    {
        ByteWriter w;
        w.WriteU64(999);
        w.WriteU64(123456);
        w.WriteU32(2);
        w.WriteU32(1);
        w.WriteString("report.pdf");
        std::vector<uint8_t> f;
        CHECK(client.Seal(MsgType::FileClipOffer, w.Data().data(), w.Data().size(), f));
        CHECK(server.Open(f.data() + 4, f.size() - 4, out_type, out_body));
        CHECK_EQ(static_cast<int>(out_type), static_cast<int>(MsgType::FileClipOffer));
        ByteReader r(out_body.data(), out_body.size());
        uint64_t oid = 0, bytes = 0;
        uint32_t fc = 0, rc = 0;
        std::string rn;
        CHECK(r.ReadU64(oid) && r.ReadU64(bytes) && r.ReadU32(fc) && r.ReadU32(rc) && r.ReadString(rn));
        CHECK_EQ(oid, 999u);
        CHECK_EQ(bytes, 123456u);
        CHECK_EQ(rn, "report.pdf");
    }

    // 5. Canonical FocusEnter/FocusSwitch (9-byte) + legacy 17-byte compatibility + NaN clamp
    {
        auto fe = EncodeFocusMsg(Edge::Left, 0.25);
        CHECK_EQ(fe.size(), 9u);
        Edge out_e = Edge::None;
        double out_np = 0.0;
        CHECK(DecodeFocusMsg(fe.data(), fe.size(), out_e, out_np));
        CHECK_EQ(static_cast<int>(out_e), static_cast<int>(Edge::Left));
        CHECK(out_np > 0.24 && out_np < 0.26);

        // Legacy 17-byte v1.2.0 service format
        ByteWriter legacy;
        legacy.WriteU64(0x123456789ABCDEF0ULL);
        legacy.WriteU8(static_cast<uint8_t>(Edge::Right));
        legacy.WriteF64(0.75);
        CHECK(DecodeFocusMsg(legacy.Data().data(), legacy.Data().size(), out_e, out_np));
        CHECK_EQ(static_cast<int>(out_e), static_cast<int>(Edge::Right));
        CHECK(out_np > 0.74 && out_np < 0.76);

        // Invalid edge rejected
        ByteWriter bad;
        bad.WriteU8(99);
        bad.WriteF64(0.5);
        CHECK(!DecodeFocusMsg(bad.Data().data(), bad.Data().size(), out_e, out_np));
    }

    // 6. GroupInvitePacket AES-GCM roundtrip + tamper + empty key rejection
    {
        GroupInvitePacket inv;
        inv.machine_id = 0xCAFEBABE12345678ULL;
        inv.invite_id = 0x9988776655443322ULL;
        inv.tcp_port = 24805;
        inv.timestamp_sec = 1760000000;
        inv.sender_name_utf8 = "Win7-Workstation";
        inv.security_key = "SHARED_SECRET_KEY_2026";

        auto raw = EncodeGroupInvitePacket(inv);
        CHECK(!raw.empty());

        GroupInvitePacket inv_out;
        CHECK(DecodeGroupInvitePacket(raw.data(), raw.size(), inv_out));
        CHECK_EQ(inv_out.machine_id, inv.machine_id);
        CHECK_EQ(inv_out.invite_id, inv.invite_id);
        CHECK_EQ(inv_out.tcp_port, inv.tcp_port);
        CHECK_EQ(inv_out.sender_name_utf8, inv.sender_name_utf8);
        CHECK_EQ(inv_out.security_key, inv.security_key);

        // Tampered header or tag must fail GCM authentication
        auto bad_hdr = raw;
        bad_hdr[8] ^= 0x01;
        CHECK(!DecodeGroupInvitePacket(bad_hdr.data(), bad_hdr.size(), inv_out));

        auto bad_tag = raw;
        bad_tag.back() ^= 0xFF;
        CHECK(!DecodeGroupInvitePacket(bad_tag.data(), bad_tag.size(), inv_out));

        // Empty security key rejected on decode
        inv.security_key.clear();
        auto empty_raw = EncodeGroupInvitePacket(inv);
        CHECK(!DecodeGroupInvitePacket(empty_raw.data(), empty_raw.size(), inv_out));
    }

    return true;
}
