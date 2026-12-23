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

    return true;
}
