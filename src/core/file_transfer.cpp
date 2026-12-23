#include "core/file_transfer.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace bkvm {

namespace {

#ifdef _WIN32
std::wstring ToWide(const std::string& u8) {
    if (u8.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, u8.data(), static_cast<int>(u8.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, u8.data(), static_cast<int>(u8.size()), &w[0], n);
    return w;
}

std::string ToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string u8(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), &u8[0], n, nullptr, nullptr);
    return u8;
}

constexpr char kPathSep = '\\';
#else
constexpr char kPathSep = '/';
#endif

std::string JoinPath(const std::string& base, const std::string& rel_slash) {
    std::string out = base;
    if (!out.empty() && out.back() != '/' && out.back() != '\\') {
        out.push_back(kPathSep);
    }
    for (char c : rel_slash) {
        out.push_back((c == '/' || c == '\\') ? kPathSep : c);
    }
    return out;
}

std::string BaseName(const std::string& path) {
    std::string p = path;
    while (p.size() > 1 && (p.back() == '/' || p.back() == '\\')) p.pop_back();
    size_t pos = p.find_last_of("/\\");
    return (pos == std::string::npos) ? p : p.substr(pos + 1);
}

bool PathExists(const std::string& path_utf8) {
#ifdef _WIN32
    DWORD attr = GetFileAttributesW(ToWide(path_utf8).c_str());
    return attr != INVALID_FILE_ATTRIBUTES;
#else
    struct stat st{};
    return stat(path_utf8.c_str(), &st) == 0;
#endif
}

bool CreateDirRecursive(const std::string& dir_utf8) {
    if (dir_utf8.empty()) return false;
#ifdef _WIN32
    std::wstring w = ToWide(dir_utf8);
    for (size_t i = 0; i <= w.size(); ++i) {
        if (i == w.size() || w[i] == L'\\' || w[i] == L'/') {
            if (i == 0) continue;
            if (i == 2 && w[1] == L':') continue;
            std::wstring sub = w.substr(0, i);
            if (!sub.empty() && sub.back() != L'\\' && sub.back() != L'/') {
                CreateDirectoryW(sub.c_str(), nullptr);
            }
        }
    }
    DWORD attr = GetFileAttributesW(w.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY);
#else
    for (size_t i = 1; i <= dir_utf8.size(); ++i) {
        if (i == dir_utf8.size() || dir_utf8[i] == '/') {
            std::string sub = dir_utf8.substr(0, i);
            if (!sub.empty()) mkdir(sub.c_str(), 0755);
        }
    }
    struct stat st{};
    return stat(dir_utf8.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
#endif
}

void EnsureParentDir(const std::string& file_path_utf8) {
    size_t pos = file_path_utf8.find_last_of("/\\");
    if (pos != std::string::npos && pos > 0) {
        CreateDirRecursive(file_path_utf8.substr(0, pos));
    }
}

FILE* OpenFileUtf8(const std::string& path_utf8, const char* mode) {
#ifdef _WIN32
    std::wstring wp = ToWide(path_utf8);
    std::wstring wm;
    for (const char* p = mode; *p; ++p) wm.push_back(static_cast<wchar_t>(*p));
    return _wfopen(wp.c_str(), wm.c_str());
#else
    return std::fopen(path_utf8.c_str(), mode);
#endif
}

void RemoveFileUtf8(const std::string& path_utf8) {
#ifdef _WIN32
    DeleteFileW(ToWide(path_utf8).c_str());
#else
    unlink(path_utf8.c_str());
#endif
}

void CollectRecursive(const std::string& local_path, const std::string& rel_path, TransferPlan& plan) {
#ifdef _WIN32
    std::wstring wl = ToWide(local_path);
    DWORD attr = GetFileAttributesW(wl.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) return;

    if (attr & FILE_ATTRIBUTE_DIRECTORY) {
        FileEntryPlan ep;
        ep.local_path_utf8 = local_path;
        ep.rel_path_utf8 = rel_path;
        ep.is_dir = true;
        ep.file_size = 0;
        plan.entries.push_back(ep);

        std::wstring pattern = wl;
        if (!pattern.empty() && pattern.back() != L'\\' && pattern.back() != L'/') pattern += L'\\';
        pattern += L'*';
        WIN32_FIND_DATAW fd{};
        HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
                std::string name = ToUtf8(fd.cFileName);
                std::string child_local = JoinPath(local_path, name);
                std::string child_rel = rel_path + "/" + name;
                CollectRecursive(child_local, child_rel, plan);
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    } else {
        WIN32_FILE_ATTRIBUTE_DATA fad{};
        uint64_t sz = 0;
        if (GetFileAttributesExW(wl.c_str(), GetFileExInfoStandard, &fad)) {
            sz = (uint64_t(fad.nFileSizeHigh) << 32) | uint64_t(fad.nFileSizeLow);
        }
        FileEntryPlan ep;
        ep.local_path_utf8 = local_path;
        ep.rel_path_utf8 = rel_path;
        ep.is_dir = false;
        ep.file_size = sz;
        plan.entries.push_back(ep);
        plan.total_files += 1;
        plan.total_bytes += sz;
    }
#else
    struct stat st{};
    if (lstat(local_path.c_str(), &st) != 0) return;
    if (S_ISLNK(st.st_mode)) return;

    if (S_ISDIR(st.st_mode)) {
        FileEntryPlan ep;
        ep.local_path_utf8 = local_path;
        ep.rel_path_utf8 = rel_path;
        ep.is_dir = true;
        ep.file_size = 0;
        plan.entries.push_back(ep);

        DIR* d = opendir(local_path.c_str());
        if (d) {
            while (struct dirent* ent = readdir(d)) {
                std::string name = ent->d_name;
                if (name == "." || name == "..") continue;
                std::string child_local = JoinPath(local_path, name);
                std::string child_rel = rel_path + "/" + name;
                CollectRecursive(child_local, child_rel, plan);
            }
            closedir(d);
        }
    } else if (S_ISREG(st.st_mode)) {
        FileEntryPlan ep;
        ep.local_path_utf8 = local_path;
        ep.rel_path_utf8 = rel_path;
        ep.is_dir = false;
        ep.file_size = static_cast<uint64_t>(st.st_size);
        plan.entries.push_back(ep);
        plan.total_files += 1;
        plan.total_bytes += ep.file_size;
    }
#endif
}

} // namespace

bool SanitizeRelativePath(const std::string& input, std::string& out_clean) {
    out_clean.clear();
    if (input.empty()) return false;
    if (input[0] == '/' || input[0] == '\\') return false;

    for (unsigned char c : input) {
        if (c < 0x20 || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') {
            return false;
        }
    }

    std::vector<std::string> segments;
    size_t start = 0;
    while (start <= input.size()) {
        size_t pos = input.find_first_of("/\\", start);
        std::string seg = (pos == std::string::npos) ? input.substr(start) : input.substr(start, pos - start);
        if (!seg.empty()) {
            if (seg == "." || seg == "..") return false;
            segments.push_back(seg);
        }
        if (pos == std::string::npos) break;
        start = pos + 1;
    }
    if (segments.empty()) return false;

    for (size_t i = 0; i < segments.size(); ++i) {
        if (i > 0) out_clean.push_back('/');
        out_clean += segments[i];
    }
    return true;
}

bool BuildTransferPlan(const std::vector<std::string>& source_paths_utf8, TransferPlan& out_plan) {
    out_plan = {};
    for (const auto& p : source_paths_utf8) {
        if (p.empty() || !PathExists(p)) continue;
        std::string root = BaseName(p);
        std::string clean_root;
        if (!SanitizeRelativePath(root, clean_root)) continue;
        out_plan.root_names.push_back(clean_root);
        CollectRecursive(p, clean_root, out_plan);
    }
    return !out_plan.entries.empty();
}

namespace {

bool RemoveRecursive(const std::string& path_utf8, bool remove_self) {
#ifdef _WIN32
    std::wstring wp = ToWide(path_utf8);
    DWORD attr = GetFileAttributesW(wp.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) return false;
    if (attr & FILE_ATTRIBUTE_DIRECTORY) {
        std::wstring pattern = wp;
        if (!pattern.empty() && pattern.back() != L'\\' && pattern.back() != L'/') pattern += L'\\';
        pattern += L'*';
        WIN32_FIND_DATAW fd{};
        HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
                std::string child = JoinPath(path_utf8, ToUtf8(fd.cFileName));
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_READONLY) {
                    SetFileAttributesW(ToWide(child).c_str(), fd.dwFileAttributes & ~FILE_ATTRIBUTE_READONLY);
                }
                RemoveRecursive(child, true);
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        if (remove_self) return RemoveDirectoryW(wp.c_str()) != FALSE;
        return true;
    }
    if (attr & FILE_ATTRIBUTE_READONLY) {
        SetFileAttributesW(wp.c_str(), attr & ~FILE_ATTRIBUTE_READONLY);
    }
    return DeleteFileW(wp.c_str()) != FALSE;
#else
    struct stat st{};
    if (lstat(path_utf8.c_str(), &st) != 0) return false;
    if (S_ISDIR(st.st_mode)) {
        DIR* d = opendir(path_utf8.c_str());
        if (d) {
            while (struct dirent* ent = readdir(d)) {
                std::string name = ent->d_name;
                if (name == "." || name == "..") continue;
                RemoveRecursive(JoinPath(path_utf8, name), true);
            }
            closedir(d);
        }
        if (remove_self) return rmdir(path_utf8.c_str()) == 0;
        return true;
    }
    return unlink(path_utf8.c_str()) == 0;
#endif
}

} // namespace

bool CleanupDirectoryContents(const std::string& dir_utf8) {
    if (dir_utf8.empty()) return false;
    if (!PathExists(dir_utf8)) return CreateDirRecursive(dir_utf8);
    return RemoveRecursive(dir_utf8, false);
}

void FileTransferSender::Cancel(uint64_t transfer_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    cancel_flags_[transfer_id] = true;
}

void FileTransferSender::CancelAll() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& kv : cancel_flags_) kv.second = true;
}

bool FileTransferSender::IsCanceled(uint64_t transfer_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = cancel_flags_.find(transfer_id);
    return it != cancel_flags_.end() && it->second;
}

bool FileTransferSender::SendFiles(
    uint64_t transfer_id,
    uint64_t peer_id,
    FileTransferMode mode,
    const std::vector<std::string>& source_paths_utf8,
    const SendMsgFn& send_fn,
    const ProgressFn& progress_fn) {
    TransferPlan plan;
    if (!BuildTransferPlan(source_paths_utf8, plan)) {
        if (progress_fn) {
            FileTransferProgress p;
            p.transfer_id = transfer_id;
            p.peer_id = peer_id;
            p.is_sending = true;
            p.mode = mode;
            p.failed = true;
            p.error_message = "未找到可传输的文件或文件夹";
            progress_fn(p);
        }
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        cancel_flags_[transfer_id] = false;
    }

    auto cleanup_flag = [&]() {
        std::lock_guard<std::mutex> lock(mutex_);
        cancel_flags_.erase(transfer_id);
    };

    auto start_time = std::chrono::steady_clock::now();
    auto last_report = start_time;

    FileTransferProgress prog;
    prog.transfer_id = transfer_id;
    prog.peer_id = peer_id;
    prog.is_sending = true;
    prog.mode = mode;
    prog.total_files = plan.total_files;
    prog.total_bytes = plan.total_bytes;

    // FileTransferStart
    {
        ByteWriter w;
        w.WriteU64(transfer_id);
        w.WriteU8(static_cast<uint8_t>(mode));
        w.WriteU32(plan.total_files);
        w.WriteU64(plan.total_bytes);
        w.WriteU32(static_cast<uint32_t>(plan.root_names.size()));
        for (const auto& rn : plan.root_names) w.WriteString(rn);
        if (!send_fn(MsgType::FileTransferStart, w.Data().data(), w.Data().size())) {
            prog.failed = true;
            prog.error_message = "发送传输起始消息失败";
            if (progress_fn) progress_fn(prog);
            cleanup_flag();
            return false;
        }
    }

    auto send_cancel = [&]() {
        ByteWriter w;
        w.WriteU64(transfer_id);
        send_fn(MsgType::FileTransferCancel, w.Data().data(), w.Data().size());
    };

    std::vector<uint8_t> chunk(kFileChunkSize);

    for (const auto& ent : plan.entries) {
        if (IsCanceled(transfer_id)) {
            send_cancel();
            prog.canceled = true;
            if (progress_fn) progress_fn(prog);
            cleanup_flag();
            return false;
        }

        prog.current_name = ent.rel_path_utf8;

        // Entry header
        {
            ByteWriter w;
            w.WriteU64(transfer_id);
            w.WriteU8(ent.is_dir ? 1 : 0);
            w.WriteString(ent.rel_path_utf8);
            w.WriteU64(ent.file_size);
            if (!send_fn(MsgType::FileEntryHeader, w.Data().data(), w.Data().size())) {
                prog.failed = true;
                prog.error_message = "发送文件头失败";
                if (progress_fn) progress_fn(prog);
                cleanup_flag();
                return false;
            }
        }

        if (!ent.is_dir) {
            FILE* f = OpenFileUtf8(ent.local_path_utf8, "rb");
            if (!f) {
                send_cancel();
                prog.failed = true;
                prog.error_message = "无法打开源文件: " + ent.rel_path_utf8;
                if (progress_fn) progress_fn(prog);
                cleanup_flag();
                return false;
            }

            uint64_t sent_for_file = 0;
            while (sent_for_file < ent.file_size) {
                if (IsCanceled(transfer_id)) {
                    std::fclose(f);
                    send_cancel();
                    prog.canceled = true;
                    if (progress_fn) progress_fn(prog);
                    cleanup_flag();
                    return false;
                }
                size_t to_read = static_cast<size_t>(std::min<uint64_t>(chunk.size(), ent.file_size - sent_for_file));
                size_t got = std::fread(chunk.data(), 1, to_read, f);
                if (got == 0) {
                    std::fclose(f);
                    send_cancel();
                    prog.failed = true;
                    prog.error_message = "读取源文件失败: " + ent.rel_path_utf8;
                    if (progress_fn) progress_fn(prog);
                    cleanup_flag();
                    return false;
                }

                ByteWriter w;
                w.WriteU64(transfer_id);
                w.WriteU32(static_cast<uint32_t>(got));
                w.WriteBytes(chunk.data(), got);
                if (!send_fn(MsgType::FileDataChunk, w.Data().data(), w.Data().size())) {
                    std::fclose(f);
                    prog.failed = true;
                    prog.error_message = "发送文件数据失败";
                    if (progress_fn) progress_fn(prog);
                    cleanup_flag();
                    return false;
                }

                sent_for_file += got;
                prog.bytes_done += got;

                auto now = std::chrono::steady_clock::now();
                double elapsed = std::chrono::duration<double>(now - start_time).count();
                prog.bytes_per_sec = (elapsed > 0.001) ? double(prog.bytes_done) / elapsed : 0.0;
                if (progress_fn && std::chrono::duration_cast<std::chrono::milliseconds>(now - last_report).count() >= 80) {
                    last_report = now;
                    progress_fn(prog);
                }
            }
            std::fclose(f);
            prog.files_done += 1;
        }

        // Entry end
        {
            ByteWriter w;
            w.WriteU64(transfer_id);
            if (!send_fn(MsgType::FileEntryEnd, w.Data().data(), w.Data().size())) {
                prog.failed = true;
                prog.error_message = "发送文件结束标记失败";
                if (progress_fn) progress_fn(prog);
                cleanup_flag();
                return false;
            }
        }
    }

    // Complete
    {
        ByteWriter w;
        w.WriteU64(transfer_id);
        if (!send_fn(MsgType::FileTransferComplete, w.Data().data(), w.Data().size())) {
            prog.failed = true;
            prog.error_message = "发送完成标记失败";
            if (progress_fn) progress_fn(prog);
            cleanup_flag();
            return false;
        }
    }

    double total_elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start_time).count();
    prog.bytes_per_sec = (total_elapsed > 0.001) ? double(prog.bytes_done) / total_elapsed : 0.0;
    prog.finished = true;
    if (progress_fn) progress_fn(prog);
    cleanup_flag();
    return true;
}

FileTransferReceiver::~FileTransferReceiver() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& kv : active_) {
        CloseCurrentFile(kv.second, true);
    }
    active_.clear();
}

void FileTransferReceiver::SetCallbacks(ProgressFn progress_fn, CompleteFn complete_fn) {
    std::lock_guard<std::mutex> lock(mutex_);
    progress_fn_ = std::move(progress_fn);
    complete_fn_ = std::move(complete_fn);
}

void FileTransferReceiver::CloseCurrentFile(ActiveRecv& s, bool delete_partial) {
    if (s.current_file) {
        std::fclose(s.current_file);
        s.current_file = nullptr;
    }
    if (delete_partial && !s.current_local_path.empty()) {
        RemoveFileUtf8(s.current_local_path);
        s.current_local_path.clear();
    }
}

std::string FileTransferReceiver::ResolveUniquePath(const std::string& full_path_utf8) {
    if (!PathExists(full_path_utf8)) return full_path_utf8;

    size_t slash = full_path_utf8.find_last_of("/\\");
    std::string dir = (slash == std::string::npos) ? "" : full_path_utf8.substr(0, slash + 1);
    std::string name = (slash == std::string::npos) ? full_path_utf8 : full_path_utf8.substr(slash + 1);
    size_t dot = name.find_last_of('.');
    std::string stem = (dot == std::string::npos || dot == 0) ? name : name.substr(0, dot);
    std::string ext = (dot == std::string::npos || dot == 0) ? "" : name.substr(dot);

    for (int i = 1; i <= 9999; ++i) {
        std::string cand = dir + stem + " (" + std::to_string(i) + ")" + ext;
        if (!PathExists(cand)) return cand;
    }
    return full_path_utf8;
}

std::string FileTransferReceiver::MakeUniqueTargetPath(const ActiveRecv& s, const std::string& rel_clean) {
    if (s.rename_on_collision) {
        size_t slash = rel_clean.find('/');
        std::string root = (slash == std::string::npos) ? rel_clean : rel_clean.substr(0, slash);
        std::string rest = (slash == std::string::npos) ? "" : rel_clean.substr(slash + 1);
        auto it = s.root_remap.find(root);
        if (it != s.root_remap.end()) {
            std::string mapped = it->second;
            if (!rest.empty()) {
                mapped += "/";
                mapped += rest;
            }
            return JoinPath(s.target_dir_utf8, mapped);
        }
    }
    return JoinPath(s.target_dir_utf8, rel_clean);
}

void FileTransferReceiver::EmitProgress(ActiveRecv& s, bool force, bool finished, bool canceled, bool failed, const std::string& err) {
    auto now = std::chrono::steady_clock::now();
    if (!force && !finished && !canceled && !failed) {
        if (std::chrono::duration_cast<std::chrono::milliseconds>(now - s.last_report).count() < 80) {
            return;
        }
    }
    s.last_report = now;
    double elapsed = std::chrono::duration<double>(now - s.start_time).count();

    FileTransferProgress p;
    p.transfer_id = s.transfer_id;
    p.peer_id = s.peer_id;
    p.is_sending = false;
    p.mode = s.mode;
    p.current_name = s.current_name;
    p.bytes_done = s.bytes_done;
    p.total_bytes = s.total_bytes;
    p.files_done = s.files_done;
    p.total_files = s.total_files;
    p.bytes_per_sec = (elapsed > 0.001) ? double(s.bytes_done) / elapsed : 0.0;
    p.finished = finished;
    p.canceled = canceled;
    p.failed = failed;
    p.error_message = err;
    p.target_dir = s.target_dir_utf8;
    p.output_paths = s.output_paths;

    ProgressFn pfn = progress_fn_;
    CompleteFn cfn = complete_fn_;
    // Note: callbacks invoked under separate scope avoided by caller if needed; keep minimal & non-reentrant
    if (pfn) pfn(p);
    if ((finished || canceled || failed) && cfn) cfn(p);
}

void FileTransferReceiver::HandleStart(uint64_t peer_id, const uint8_t* body, size_t len, const std::string& base_dir_utf8) {
    ByteReader r(body, len);
    uint64_t tid = 0;
    uint8_t mode_u8 = 0;
    uint32_t total_files = 0;
    uint64_t total_bytes = 0;
    uint32_t root_count = 0;
    if (!r.ReadU64(tid) || !r.ReadU8(mode_u8) || !r.ReadU32(total_files) ||
        !r.ReadU64(total_bytes) || !r.ReadU32(root_count) || root_count > 10000) {
        return;
    }
    ActiveRecv s;
    s.transfer_id = tid;
    s.peer_id = peer_id;
    s.mode = (mode_u8 == 1) ? FileTransferMode::DragDrop : FileTransferMode::ClipPaste;
    s.total_files = total_files;
    s.total_bytes = total_bytes;
    s.target_dir_utf8 = base_dir_utf8;
    s.rename_on_collision = (s.mode == FileTransferMode::DragDrop);
    s.start_time = std::chrono::steady_clock::now();
    s.last_report = s.start_time;

    for (uint32_t i = 0; i < root_count; ++i) {
        std::string rn, clean;
        if (!r.ReadString(rn, 1024)) return;
        if (SanitizeRelativePath(rn, clean)) {
            s.root_names.push_back(clean);
            if (s.rename_on_collision) {
                std::string unique_full = ResolveUniquePath(JoinPath(s.target_dir_utf8, clean));
                s.root_remap[clean] = BaseName(unique_full);
                s.output_paths.push_back(unique_full);
            } else {
                s.output_paths.push_back(JoinPath(s.target_dir_utf8, clean));
            }
        }
    }

    CreateDirRecursive(s.target_dir_utf8);

    std::lock_guard<std::mutex> lock(mutex_);
    // Replace any stale session with same id
    auto it = active_.find(tid);
    if (it != active_.end()) {
        CloseCurrentFile(it->second, true);
    }
    active_[tid] = std::move(s);
    EmitProgress(active_[tid], true);
}

void FileTransferReceiver::HandleEntryHeader(uint64_t peer_id, const uint8_t* body, size_t len) {
    ByteReader r(body, len);
    uint64_t tid = 0;
    uint8_t is_dir = 0;
    std::string rel_raw;
    uint64_t file_size = 0;
    if (!r.ReadU64(tid) || !r.ReadU8(is_dir) || !r.ReadString(rel_raw, 4096) || !r.ReadU64(file_size)) {
        return;
    }

    std::string rel_clean;
    if (!SanitizeRelativePath(rel_raw, rel_clean)) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = active_.find(tid);
        if (it != active_.end() && it->second.peer_id == peer_id) {
            CloseCurrentFile(it->second, true);
            EmitProgress(it->second, true, false, false, true, "检测到不安全的文件路径，已拒绝");
            active_.erase(it);
        }
        return;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    auto it = active_.find(tid);
    if (it == active_.end() || it->second.peer_id != peer_id) return;
    ActiveRecv& s = it->second;
    CloseCurrentFile(s, true);

    s.current_name = rel_clean;
    std::string target_path = MakeUniqueTargetPath(s, rel_clean);

    if (is_dir) {
        CreateDirRecursive(target_path);
        s.current_local_path.clear();
        s.current_expected = 0;
        s.current_written = 0;
    } else {
        EnsureParentDir(target_path);
        s.current_local_path = target_path;
        s.current_expected = file_size;
        s.current_written = 0;
        s.current_file = OpenFileUtf8(target_path, "wb");
        if (!s.current_file) {
            EmitProgress(s, true, false, false, true, "无法创建接收文件: " + rel_clean);
            active_.erase(it);
            return;
        }
    }
    EmitProgress(s, false);
}

void FileTransferReceiver::HandleDataChunk(uint64_t peer_id, const uint8_t* body, size_t len) {
    ByteReader r(body, len);
    uint64_t tid = 0;
    uint32_t chunk_len = 0;
    if (!r.ReadU64(tid) || !r.ReadU32(chunk_len) || chunk_len > r.Remaining()) return;

    std::lock_guard<std::mutex> lock(mutex_);
    auto it = active_.find(tid);
    if (it == active_.end() || it->second.peer_id != peer_id) return;
    ActiveRecv& s = it->second;
    if (!s.current_file) return;

    size_t written = std::fwrite(body + (len - r.Remaining()), 1, chunk_len, s.current_file);
    if (written != chunk_len) {
        CloseCurrentFile(s, true);
        EmitProgress(s, true, false, false, true, "写入磁盘失败（可能空间不足）");
        active_.erase(it);
        return;
    }
    s.current_written += written;
    s.bytes_done += written;
    EmitProgress(s, false);
}

void FileTransferReceiver::HandleEntryEnd(uint64_t peer_id, const uint8_t* body, size_t len) {
    ByteReader r(body, len);
    uint64_t tid = 0;
    if (!r.ReadU64(tid)) return;

    std::lock_guard<std::mutex> lock(mutex_);
    auto it = active_.find(tid);
    if (it == active_.end() || it->second.peer_id != peer_id) return;
    ActiveRecv& s = it->second;
    if (s.current_file) {
        std::fclose(s.current_file);
        s.current_file = nullptr;
        s.files_done += 1;
        s.current_local_path.clear();
    }
    EmitProgress(s, false);
}

void FileTransferReceiver::HandleComplete(uint64_t peer_id, const uint8_t* body, size_t len) {
    ByteReader r(body, len);
    uint64_t tid = 0;
    if (!r.ReadU64(tid)) return;

    std::lock_guard<std::mutex> lock(mutex_);
    auto it = active_.find(tid);
    if (it == active_.end() || it->second.peer_id != peer_id) return;
    ActiveRecv s = std::move(it->second);
    CloseCurrentFile(s, false);
    active_.erase(it);
    EmitProgress(s, true, true, false, false);
}

void FileTransferReceiver::HandleCancel(uint64_t peer_id, const uint8_t* body, size_t len) {
    ByteReader r(body, len);
    uint64_t tid = 0;
    if (!r.ReadU64(tid)) return;

    std::lock_guard<std::mutex> lock(mutex_);
    auto it = active_.find(tid);
    if (it == active_.end() || it->second.peer_id != peer_id) return;
    ActiveRecv s = std::move(it->second);
    CloseCurrentFile(s, true);
    active_.erase(it);
    EmitProgress(s, true, false, true, false);
}

void FileTransferReceiver::CancelActive(uint64_t transfer_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = active_.find(transfer_id);
    if (it == active_.end()) return;
    ActiveRecv s = std::move(it->second);
    CloseCurrentFile(s, true);
    active_.erase(it);
    EmitProgress(s, true, false, true, false);
}

void FileTransferReceiver::CleanupPeer(uint64_t peer_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto it = active_.begin(); it != active_.end(); ) {
        if (it->second.peer_id == peer_id) {
            ActiveRecv s = std::move(it->second);
            CloseCurrentFile(s, true);
            it = active_.erase(it);
            EmitProgress(s, true, false, false, true, "连接已断开");
        } else {
            ++it;
        }
    }
}

} // namespace bkvm
