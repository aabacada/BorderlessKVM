#include "core/file_transfer.h"
#include "test_harness.h"

#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace bkvm;

static std::string ReadFileStr(const fs::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
}

bool TestFileTransfer() {
    // 1. Path traversal sanitization
    std::string clean;
    CHECK(!SanitizeRelativePath("", clean));
    CHECK(!SanitizeRelativePath("../secret.txt", clean));
    CHECK(!SanitizeRelativePath("a/../../b", clean));
    CHECK(!SanitizeRelativePath("/etc/passwd", clean));
    CHECK(!SanitizeRelativePath("C:\\Windows\\System32", clean));
    CHECK(SanitizeRelativePath("folder\\sub/中文文件.txt", clean));
    CHECK_EQ(clean, "folder/sub/中文文件.txt");

    // 2. Prepare temp directories with nested files (> 64KB chunk boundary)
    fs::path tmp = fs::temp_directory_path() / "bkvm_ft_test";
    fs::remove_all(tmp);
    fs::path src_dir = tmp / "src" / "我的文件夹";
    fs::path sub_dir = src_dir / "nested";
    fs::path dst_dir = tmp / "dst";
    fs::create_directories(sub_dir);
    fs::create_directories(dst_dir);

    std::string big_data(180 * 1024 + 37, 'X');
    for (size_t i = 0; i < big_data.size(); ++i) big_data[i] = char('A' + (i % 26));
    {
        std::ofstream f(sub_dir / "big.bin", std::ios::binary);
        f.write(big_data.data(), static_cast<std::streamsize>(big_data.size()));
    }
    {
        std::ofstream f(src_dir / "hello.txt", std::ios::binary);
        f << "你好，无界键鼠！";
    }

    FileTransferSender sender;
    FileTransferReceiver receiver;
    std::atomic<bool> done{false};
    FileTransferProgress last_done;
    receiver.SetCallbacks(nullptr, [&](const FileTransferProgress& p) {
        last_done = p;
        done = true;
    });

    auto dispatch = [&](MsgType type, const uint8_t* body, size_t len) -> bool {
        switch (type) {
            case MsgType::FileTransferStart:
                receiver.HandleStart(1, body, len, dst_dir.string());
                break;
            case MsgType::FileEntryHeader:
                receiver.HandleEntryHeader(1, body, len);
                break;
            case MsgType::FileDataChunk:
                receiver.HandleDataChunk(1, body, len);
                break;
            case MsgType::FileEntryEnd:
                receiver.HandleEntryEnd(1, body, len);
                break;
            case MsgType::FileTransferComplete:
                receiver.HandleComplete(1, body, len);
                break;
            case MsgType::FileTransferCancel:
                receiver.HandleCancel(1, body, len);
                break;
            default:
                break;
        }
        return true;
    };

    CHECK(sender.SendFiles(101, 1, FileTransferMode::DragDrop, {src_dir.string()}, dispatch, nullptr));
    CHECK(done.load());
    CHECK(last_done.finished);
    CHECK_EQ(last_done.files_done, 2u);

    CHECK_EQ(ReadFileStr(dst_dir / "我的文件夹" / "nested" / "big.bin"), big_data);
    CHECK_EQ(ReadFileStr(dst_dir / "我的文件夹" / "hello.txt"), "你好，无界键鼠！");

    // 2b. Duplicate folder DragDrop collision renaming keeps nested files inside renamed folder
    done = false;
    last_done = {};
    CHECK(sender.SendFiles(102, 1, FileTransferMode::DragDrop, {src_dir.string()}, dispatch, nullptr));
    CHECK(done.load());
    CHECK(last_done.finished);
    CHECK_EQ(last_done.files_done, 2u);
    CHECK_EQ(ReadFileStr(dst_dir / "我的文件夹 (1)" / "nested" / "big.bin"), big_data);
    CHECK_EQ(ReadFileStr(dst_dir / "我的文件夹 (1)" / "hello.txt"), "你好，无界键鼠！");

    // 3. Cancellation test
    done = false;
    bool canceled_seen = false;
    size_t msg_count = 0;
    auto cancel_dispatch = [&](MsgType type, const uint8_t* body, size_t len) -> bool {
        if (++msg_count == 4) sender.Cancel(202);
        return dispatch(type, body, len);
    };
    bool ok = sender.SendFiles(202, 1, FileTransferMode::ClipPaste, {src_dir.string()}, cancel_dispatch,
                               [&](const FileTransferProgress& p) { if (p.canceled) canceled_seen = true; });
    CHECK(!ok);
    CHECK(canceled_seen);
    CHECK(done.load() && last_done.canceled);

    fs::remove_all(tmp);
    return true;
}
