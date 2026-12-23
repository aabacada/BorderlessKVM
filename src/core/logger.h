#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace bkvm {

enum class LogLevel {
    Info,
    Warn,
    Error,
};

class Logger {
public:
    using Listener = std::function<void(const std::string& line)>;

    static Logger& Instance();

    void Log(LogLevel level, const std::string& message);
    void Info(const std::string& message) { Log(LogLevel::Info, message); }
    void Warn(const std::string& message) { Log(LogLevel::Warn, message); }
    void Error(const std::string& message) { Log(LogLevel::Error, message); }

    std::vector<std::string> GetLines() const;
    std::string GetAllText() const;
    void Clear();
    void SetListener(Listener listener);

private:
    Logger() = default;
    mutable std::mutex mutex_;
    std::vector<std::string> lines_;
    Listener listener_;
    static constexpr size_t kMaxLines = 500;
};

} // namespace bkvm
