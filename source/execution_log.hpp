#pragma once

#include "owned_fd.hpp"

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <functional>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace quickrop {

enum class LogLevel {
    Info,
    Debug,
    Error,
};

class ExecutionLog {
public:
    using Sync = std::function<int(int)>;

    explicit ExecutionLog(std::string directory = "sdmc:/QuickROP/logs",
                          size_t max_bytes = 512 * 1024, Sync sync = {});
    ~ExecutionLog();
    ExecutionLog(const ExecutionLog&) = delete;
    ExecutionLog& operator=(const ExecutionLog&) = delete;

    bool begin(const std::string& stage, const std::string& target_mac,
               std::string& path, std::string& error);
    bool append(const std::string& message, LogLevel level);
    bool append_at(const std::string& message, LogLevel level,
                   std::chrono::system_clock::time_point occurred_at);
    bool sync();
    bool finish();

private:
    bool append_locked(const std::string& message, LogLevel level, std::time_t occurred_at);
    bool finish_locked();
    void prune_old_logs();

    std::mutex mutex_;
    std::string directory_;
    size_t max_bytes_;
    OwnedFd fd_;
    Sync sync_;
    size_t written_ = 0;
    bool healthy_ = false;
};

class AsyncExecutionLog {
public:
    enum class WireEnqueue { Accepted, Full, Inactive };
    using ErrorCallback = std::function<void(bool wire)>;

    AsyncExecutionLog(ExecutionLog& stage, ExecutionLog& wire,
                      std::chrono::milliseconds sync_interval = std::chrono::seconds(2))
        : stage_(stage), wire_(wire), sync_interval_(sync_interval) {
        if (sync_interval_ <= std::chrono::milliseconds::zero()) std::abort();
    }
    ~AsyncExecutionLog() { drain(); }
    AsyncExecutionLog(const AsyncExecutionLog&) = delete;
    AsyncExecutionLog& operator=(const AsyncExecutionLog&) = delete;

    void start(bool stage_enabled, bool wire_enabled, ErrorCallback on_error);
    bool append_stage(std::string message, LogLevel level);
    WireEnqueue append_wire(bool sending, uint64_t offset, std::span<const uint8_t> bytes);
    void drain();

private:
    enum class Kind { Stage, Wire };
    struct Entry {
        Kind kind;
        std::chrono::system_clock::time_point occurred_at;
        LogLevel level = LogLevel::Debug;
        std::string message;
        bool sending = false;
        uint64_t offset = 0;
        std::vector<uint8_t> bytes;
    };

    bool write_wire(const Entry& entry);
    void fail(Kind kind, std::chrono::system_clock::time_point occurred_at);
    void sync_dirty(bool& stage_dirty, bool& wire_dirty);
    void run();

    ExecutionLog& stage_;
    ExecutionLog& wire_;
    const std::chrono::milliseconds sync_interval_;
    ErrorCallback on_error_;
    std::mutex mutex_;
    std::condition_variable ready_;
    std::deque<Entry> queue_;
    std::jthread worker_;
    size_t stage_queued_bytes_ = 0;
    size_t wire_queued_bytes_ = 0;
    bool accepting_ = false;
    bool accept_stage_ = false;
    bool accept_wire_ = false;
    bool write_stage_ = false;
    bool write_wire_ = false;
};

}
