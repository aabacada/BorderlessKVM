#include "core/file_transfer.h"
#include "core/peer_engine.h"
#include "core/protocol.h"
#include "net/mesh_network.h"
#include "test_harness.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>

namespace fs = std::filesystem;
using namespace bkvm;

bool TestMeshLoopback() {
    net::InitSockets();
    crypto::Key32 key = crypto::DeriveMasterKey("LOOPBACKTESTKEY1");

    std::atomic<bool> a_connected{false}, b_connected{false};
    std::atomic<int> b_mouse_dx{0}, b_mouse_dy{0};
    std::atomic<int> b_keys_received{0};
    std::atomic<bool> b_clip_received{false};
    std::string b_clip_text;
    std::atomic<bool> b_file_done{false};

    fs::path tmp = fs::temp_directory_path() / "bkvm_loopback_test";
    fs::remove_all(tmp);
    fs::path src_file = tmp / "sample.txt";
    fs::path dst_dir = tmp / "recv";
    fs::create_directories(dst_dir);
    const std::string payload_text = "BorderlessKVM 加密回环文件传输测试!";
    {
        std::ofstream f(src_file, std::ios::binary);
        f << payload_text;
    }

    FileTransferReceiver recv_b;
    recv_b.SetCallbacks(nullptr, [&](const FileTransferProgress& p) {
        if (p.finished) b_file_done = true;
    });

    net::MeshNetwork node_a, node_b;
    PeerEngine engine_a, engine_b;

    net::MeshCallbacks cba;
    cba.on_peer_connected = [&](const MachineInfo&) { a_connected = true; };

    net::MeshCallbacks cbb;
    cbb.on_peer_connected = [&](const MachineInfo&) { b_connected = true; };
    cbb.on_message = [&](uint64_t peer_id, ChannelType, MsgType type, const uint8_t* body, size_t len) {
        ByteReader r(body, len);
        if (type == MsgType::MouseMoveRel) {
            int32_t dx = 0, dy = 0;
            if (r.ReadI32(dx) && r.ReadI32(dy)) {
                b_mouse_dx += dx;
                b_mouse_dy += dy;
            }
        } else if (type == MsgType::KeyEvent) {
            b_keys_received += 1;
        } else if (type == MsgType::ClipText) {
            std::string s;
            if (r.ReadString(s)) {
                engine_b.ClipGuard().RecordRemoteReceived(crypto::Sha256(s));
                b_clip_text = s;
                b_clip_received = true;
            }
        } else if (type == MsgType::FileTransferStart) {
            recv_b.HandleStart(peer_id, body, len, dst_dir.string());
        } else if (type == MsgType::FileEntryHeader) {
            recv_b.HandleEntryHeader(peer_id, body, len);
        } else if (type == MsgType::FileDataChunk) {
            recv_b.HandleDataChunk(peer_id, body, len);
        } else if (type == MsgType::FileEntryEnd) {
            recv_b.HandleEntryEnd(peer_id, body, len);
        } else if (type == MsgType::FileTransferComplete) {
            recv_b.HandleComplete(peer_id, body, len);
        }
    };

    uint16_t port_a = 0, port_b = 0;
    CHECK(node_a.Start(10, "PC-A", 0, ScreenRect{0, 0, 1920, 1080}, key, {}, cba, &port_a));
    CHECK(node_b.Start(20, "PC-B", 0, ScreenRect{0, 0, 2560, 1440}, key, {}, cbb, &port_b));

    node_a.ConnectToPeer("127.0.0.1", port_b, 20);

    for (int i = 0; i < 50 && !(a_connected && b_connected); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    CHECK(a_connected && b_connected);

    // Send mouse rel & key events over encrypted Control channel
    {
        ByteWriter w;
        w.WriteI32(15);
        w.WriteI32(-8);
        CHECK(node_a.SendControl(20, MsgType::MouseMoveRel, w.Data()));
    }
    {
        ByteWriter w;
        w.WriteU16('A');
        w.WriteU16(30);
        w.WriteU8(0);
        w.WriteU8(0);
        CHECK(node_a.SendControl(20, MsgType::KeyEvent, w.Data()));
    }

    // Send clipboard text and verify anti-loop guard on node B
    {
        ByteWriter w;
        w.WriteString("跨机剪贴板同步测试");
        CHECK(node_a.SendControl(20, MsgType::ClipText, w.Data()));
    }

    for (int i = 0; i < 50 && !(b_clip_received && b_keys_received == 1 && b_mouse_dx == 15); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    CHECK_EQ(b_mouse_dx.load(), 15);
    CHECK_EQ(b_mouse_dy.load(), -8);
    CHECK_EQ(b_keys_received.load(), 1);
    CHECK(b_clip_received.load());
    CHECK_EQ(b_clip_text, "跨机剪贴板同步测试");
    CHECK(engine_b.ClipGuard().ShouldIgnore(crypto::Sha256(b_clip_text)));

    // Send file over separate encrypted Data channel
    FileTransferSender sender_a;
    CHECK(sender_a.SendFiles(99, 20, FileTransferMode::DragDrop, {src_file.string()},
                             [&](MsgType t, const uint8_t* body, size_t len) {
                                 return node_a.SendData(20, t, body, len);
                             },
                             nullptr));

    for (int i = 0; i < 50 && !b_file_done; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    CHECK(b_file_done.load());

    std::ifstream ifs(dst_dir / "sample.txt", std::ios::binary);
    std::string got((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    CHECK_EQ(got, payload_text);

    // CleanupDirectoryContents must empty dst_dir while keeping dst_dir itself
    CHECK(CleanupDirectoryContents(dst_dir.string()));
    CHECK(fs::exists(dst_dir));
    CHECK(!fs::exists(dst_dir / "sample.txt"));

    // Broadcast alias update and verify node B receives updated name
    node_a.UpdateLocalName("CustomAlias-A");
    for (int i = 0; i < 40; ++i) {
        auto peers = node_b.GetOnlinePeers();
        if (!peers.empty() && peers[0].name == "CustomAlias-A") break;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    auto peers_b = node_b.GetOnlinePeers();
    CHECK(!peers_b.empty() && peers_b[0].name == "CustomAlias-A");

    // Rapid Stop() + key rotation must finish quickly (<1500ms) and reject old key
    auto t0 = std::chrono::steady_clock::now();
    node_a.Stop();
    auto stop_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    CHECK(stop_ms < 1500);

    crypto::Key32 new_key = crypto::DeriveMasterKey("NEWKEY9999999999");
    std::atomic<bool> auth_failed{false};
    cbb.on_auth_failed = [&](const std::string&, uint16_t) { auth_failed = true; };
    node_b.Stop();
    CHECK(node_b.Start(20, "PC-B", 0, ScreenRect{0, 0, 2560, 1440}, new_key, {}, cbb, &port_b));
    CHECK(node_a.Start(10, "PC-A", 0, ScreenRect{0, 0, 1920, 1080}, key, {}, cba, &port_a));
    node_a.ConnectToPeer("127.0.0.1", port_b, 20);
    for (int i = 0; i < 40 && !auth_failed.load(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    CHECK(auth_failed.load());
    CHECK(!node_b.IsPeerConnected(10));

    node_a.Stop();
    node_b.Stop();
    fs::remove_all(tmp);
    net::CleanupSockets();
    return true;
}
