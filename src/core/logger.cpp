#include "core/logger.h"

#include <chrono>
#include <cstdio>
#include <ctime>

namespace bkvm {

Logger& Logger::Instance() {
    static Logger inst;
    return inst;
}

static std::string CurrentTimestamp() {
    auto now = std::chrono::system_clock::now();
    std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tm_buf{};
#ifdef _WIN32
    localtime_s(&tm_buf, &tt);
#else
    localtime_r(&tt, &tm_buf);
#endif
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%02d:%02d:%02d", tm_buf.tm_hour, tm_buf.tm_min, tm_buf.tm_sec);
    return std::string(buf);
}

void Logger::Log(LogLevel level, const std::string& message) {
    const char* tag = "[信息]";
    if (level == LogLevel::Warn) tag = "[警告]";
    else if (level == LogLevel::Error) tag = "[错误]";

    std::string line = "[" + CurrentTimestamp() + "] " + tag + " " + message;
    Listener cb;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (lines_.size() >= kMaxLines) {
            lines_.erase(lines_.begin());
        }
        lines_.push_back(line);
        cb = listener_;
    }
    if (cb) {
        cb(line);
    }
}

std::vector<std::string> Logger::GetLines() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return lines_;
}

std::string Logger::GetAllText() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::string out;
    for (size_t i = 0; i < lines_.size(); ++i) {
        if (i > 0) out += "\r\n";
        out += lines_[i];
    }
    return out;
}

void Logger::Clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    lines_.clear();
}

void Logger::SetListener(Listener listener) {
    std::lock_guard<std::mutex> lock(mutex_);
    listener_ = std::move(listener);
}

} // namespace bkvm
