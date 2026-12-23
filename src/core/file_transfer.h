#pragma once

#include "core/protocol.h"
#include "core/types.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace bkvm {

// Validates and normalizes a relative UTF-8 transfer path using '/'.
// Returns false on empty, absolute, drive-letter, traversal ('..'), or control chars.
bool SanitizeRelativePath(const std::string& input, std::string& out_clean);

struct FileEntryPlan {
    std::string local_path_utf8;
    std::string rel_path_utf8;
    bool is_dir = false;
    uint64_t file_size = 0;
};

struct TransferPlan {
    std::vector<FileEntryPlan> entries;
    std::vector<std::string> root_names;
    uint32_t total_files = 0;
    uint64_t total_bytes = 0;
};

bool BuildTransferPlan(const std::vector<std::string>& source_paths_utf8, TransferPlan& out_plan);

// Removes all files and subdirectories inside dir_utf8 while preserving dir_utf8 itself.
bool CleanupDirectoryContents(const std::string& dir_utf8);

class FileTransferSender {
public:
    using SendMsgFn = std::function<bool(MsgType type, const uint8_t* body, size_t len)>;
    using ProgressFn = std::function<void(const FileTransferProgress& p)>;

    void Cancel(uint64_t transfer_id);
    void CancelAll();

    bool SendFiles(
        uint64_t transfer_id,
        uint64_t peer_id,
        FileTransferMode mode,
        const std::vector<std::string>& source_paths_utf8,
        const SendMsgFn& send_fn,
        const ProgressFn& progress_fn);

private:
    bool IsCanceled(uint64_t transfer_id);

    std::mutex mutex_;
    std::unordered_map<uint64_t, bool> cancel_flags_;
};

class FileTransferReceiver {
public:
    using ProgressFn = std::function<void(const FileTransferProgress& p)>;
    using CompleteFn = std::function<void(const FileTransferProgress& p)>;

    FileTransferReceiver() = default;
    ~FileTransferReceiver();

    void SetCallbacks(ProgressFn progress_fn, CompleteFn complete_fn);

    void HandleStart(uint64_t peer_id, const uint8_t* body, size_t len, const std::string& base_dir_utf8);
    void HandleEntryHeader(uint64_t peer_id, const uint8_t* body, size_t len);
    void HandleDataChunk(uint64_t peer_id, const uint8_t* body, size_t len);
    void HandleEntryEnd(uint64_t peer_id, const uint8_t* body, size_t len);
    void HandleComplete(uint64_t peer_id, const uint8_t* body, size_t len);
    void HandleCancel(uint64_t peer_id, const uint8_t* body, size_t len);

    void CancelActive(uint64_t transfer_id);
    void CleanupPeer(uint64_t peer_id);

private:
    struct ActiveRecv {
        uint64_t transfer_id = 0;
        uint64_t peer_id = 0;
        FileTransferMode mode = FileTransferMode::ClipPaste;
        std::string target_dir_utf8;
        std::vector<std::string> root_names;
        std::vector<std::string> output_paths;
        std::unordered_map<std::string, std::string> root_remap;
        uint32_t total_files = 0;
        uint32_t files_done = 0;
        uint64_t total_bytes = 0;
        uint64_t bytes_done = 0;
        std::string current_name;
        std::string current_local_path;
        FILE* current_file = nullptr;
        uint64_t current_written = 0;
        uint64_t current_expected = 0;
        std::chrono::steady_clock::time_point start_time;
        std::chrono::steady_clock::time_point last_report;
        bool rename_on_collision = true;
    };

    void CloseCurrentFile(ActiveRecv& s, bool delete_partial);
    std::string ResolveUniquePath(const std::string& full_path_utf8);
    std::string MakeUniqueTargetPath(const ActiveRecv& s, const std::string& rel_clean);
    void EmitProgress(ActiveRecv& s, bool force, bool finished = false, bool canceled = false, bool failed = false, const std::string& err = "");

    std::mutex mutex_;
    std::unordered_map<uint64_t, ActiveRecv> active_;
    ProgressFn progress_fn_;
    CompleteFn complete_fn_;
};

} // namespace bkvm
