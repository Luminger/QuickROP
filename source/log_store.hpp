#pragma once

#include "execution_log.hpp"
#include "log_line.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace quickrop {

struct LogSnapshot {
    std::vector<LogLine> lines;
    std::string path;
    int pruned = 0;
    std::uint64_t revision = 0;
};

class LogStore {
public:
    using FailureCallback = std::function<void()>;
    explicit LogStore(FailureCallback on_failure = {});
    ~LogStore();
    LogStore(const LogStore&) = delete;
    LogStore& operator=(const LogStore&) = delete;

    bool begin_session(std::string& error);
    void set_failure_callback(FailureCallback callback);
    void append(const std::string& message, bool error);
    bool healthy() const { return !failed_.load(); }
    bool try_take_snapshot(LogSnapshot& snapshot);
    void shutdown();

private:
    void append_line_locked(const std::string& message, bool error);
    void handle_failure();

    FailureCallback on_failure_;
    mutable std::mutex mutex_;
    std::vector<LogLine> lines_;
    int pruned_ = 0;
    std::uint64_t revision_ = 0;
    std::string path_;
    ExecutionLog execution_log_;
    ExecutionLog wire_log_{"sdmc:/QuickROP/logs", 8 * 1024 * 1024};
    AsyncExecutionLog async_log_{execution_log_, wire_log_};
    std::atomic<bool> failed_{false};
};

} // namespace quickrop
