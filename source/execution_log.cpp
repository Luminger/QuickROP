#include "execution_log.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <ctime>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>

#ifndef QUICKROP_BUILD_REV
#define QUICKROP_BUILD_REV "unknown"
#endif

namespace quickrop {
namespace {

constexpr size_t kMaxLineBytes = 2048;
constexpr size_t kMaxSavedLogs = 16;
constexpr size_t kStageQueueBytesMax = 256 * 1024;
constexpr size_t kWireQueueBytesMax = 8 * 1024 * 1024;

std::string timestamp(const char* format, std::time_t occurred_at = std::time(nullptr)) {
    std::tm utc{};
    if (gmtime_r(&occurred_at, &utc) == nullptr) return "unknown-time";
    std::array<char, 48> text{};
    if (std::strftime(text.data(), text.size(), format, &utc) == 0) return "unknown-time";
    return text.data();
}

std::string sanitize(const std::string& value) {
    std::string result;
    result.reserve(std::min(value.size(), kMaxLineBytes));
    for (unsigned char byte : value) {
        if (result.size() >= kMaxLineBytes) break;
        result.push_back(byte < 0x20 || byte == 0x7f ? ' ' : static_cast<char>(byte));
    }
    if (value.size() > kMaxLineBytes) result += " [truncated]";
    return result;
}

bool valid_stage(const std::string& stage) {
    return stage == "session" || stage == "share-11812" || stage == "exploit-11812" ||
           stage == "share-12662" || stage == "exploit-11812-wire";
}

}

ExecutionLog::ExecutionLog(std::string directory, size_t max_bytes, Sync sync)
    : directory_(std::move(directory)), max_bytes_(max_bytes),
      sync_(sync ? std::move(sync) : Sync{[](int fd) { return fsync(fd); }}) {}

ExecutionLog::~ExecutionLog() {
    finish();
}

bool ExecutionLog::begin(const std::string& stage, const std::string& target_mac,
                         std::string& path, std::string& error) {
    std::lock_guard<std::mutex> lock(mutex_);
    path.clear();
    error.clear();
    if (!finish_locked()) {
        error = "Previous SD-card log did not flush. Check the SD card.";
        return false;
    }
    if (!valid_stage(stage) || directory_.empty()) {
        error = "Invalid execution log stage or directory.";
        return false;
    }
    const size_t separator = directory_.find_last_of('/');
    const std::string parent = separator == std::string::npos ? std::string{} :
                               directory_.substr(0, separator);
    if (!parent.empty() && mkdir(parent.c_str(), 0700) != 0 && errno != EEXIST) {
        error = "Could not create the SD-card log directory parent.";
        return false;
    }
    if (mkdir(directory_.c_str(), 0700) != 0 && errno != EEXIST) {
        error = "Could not create the SD-card execution log directory.";
        return false;
    }
    prune_old_logs();
    for (int attempt = 0; attempt < 1000; ++attempt) {
        const std::string number = std::to_string(attempt);
        const std::string candidate = directory_ + "/quickrop-" +
            timestamp("%Y%m%dT%H%M%SZ") + "-" + stage + "-" +
            std::string(3 - number.size(), '0') + number + ".log";
        const int fd = open(candidate.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
        if (fd < 0 && errno == EEXIST) continue;
        if (fd < 0) break;
        fd_.reset(fd);
        path = candidate;
        written_ = 0;
        healthy_ = true;
        if (!append_locked("QuickROP " + std::string(QUICKROP_BUILD_REV) + " " + stage +
                           "; target=" + sanitize(target_mac), LogLevel::Info,
                           std::time(nullptr))) {
            finish_locked();
            error = "Could not write the SD-card execution log header.";
            return false;
        }
        return true;
    }
    error = "Could not create a unique SD-card execution log.";
    return false;
}

bool ExecutionLog::append(const std::string& message, LogLevel level) {
    return append_at(message, level, std::chrono::system_clock::now());
}

bool ExecutionLog::append_at(const std::string& message, LogLevel level,
                             std::chrono::system_clock::time_point occurred_at) {
    std::lock_guard<std::mutex> lock(mutex_);
    return append_locked(message, level, std::chrono::system_clock::to_time_t(occurred_at));
}

bool ExecutionLog::append_locked(const std::string& message, LogLevel level,
                                 std::time_t occurred_at) {
    if (!healthy_ || !fd_) return false;
    const char* label = level == LogLevel::Error ? "ERROR" :
                        level == LogLevel::Debug ? "DEBUG" : "INFO";
    const std::string line = timestamp("%Y-%m-%dT%H:%M:%SZ", occurred_at) +
        " " + label + " " + sanitize(message) + "\n";
    if (written_ > max_bytes_ || line.size() > max_bytes_ - written_) {
        healthy_ = false;
        return false;
    }
    size_t written = 0;
    while (written < line.size()) {
        const ssize_t count = write(fd_.get(), line.data() + written, line.size() - written);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) {
            healthy_ = false;
            return false;
        }
        written += static_cast<size_t>(count);
    }
    written_ += line.size();
    if (level == LogLevel::Error && sync_(fd_.get()) != 0) {
        healthy_ = false;
        return false;
    }
    return true;
}

bool ExecutionLog::sync() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!healthy_ || !fd_) return false;
    if (sync_(fd_.get()) == 0) return true;
    healthy_ = false;
    return false;
}

bool ExecutionLog::finish() {
    std::lock_guard<std::mutex> lock(mutex_);
    return finish_locked();
}

bool ExecutionLog::finish_locked() {
    bool closed = true;
    if (fd_) {
        if (sync_(fd_.get()) != 0) closed = false;
        if (!fd_.close_checked()) closed = false;
    }
    healthy_ = false;
    written_ = 0;
    return closed;
}

void ExecutionLog::prune_old_logs() {
    DIR* dir = opendir(directory_.c_str());
    if (!dir) return;
    std::vector<std::string> names;
    while (dirent* entry = readdir(dir)) {
        const std::string name = entry->d_name;
        if (name.starts_with("quickrop-") && name.ends_with(".log")) names.push_back(name);
    }
    closedir(dir);
    std::sort(names.begin(), names.end());
    while (names.size() >= kMaxSavedLogs) {
        unlink((directory_ + "/" + names.front()).c_str());
        names.erase(names.begin());
    }
}

void AsyncExecutionLog::start(bool stage_enabled, bool wire_enabled, ErrorCallback on_error) {
    drain();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        on_error_ = std::move(on_error);
        accepting_ = true;
        accept_stage_ = write_stage_ = stage_enabled;
        accept_wire_ = write_wire_ = wire_enabled;
    }
    worker_ = std::jthread([this] { run(); });
}

bool AsyncExecutionLog::append_stage(std::string message, LogLevel level) {
    const auto occurred_at = std::chrono::system_clock::now();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!accepting_ || !accept_stage_) return false;
        const size_t cost = message.size() + sizeof(Entry);
        if (cost > kStageQueueBytesMax - stage_queued_bytes_) {
            accept_stage_ = false;
            return false;
        }
        stage_queued_bytes_ += cost;
        queue_.push_back({Kind::Stage, occurred_at, level, std::move(message), false, 0, {}});
    }
    ready_.notify_one();
    return true;
}

AsyncExecutionLog::WireEnqueue AsyncExecutionLog::append_wire(
    bool sending, uint64_t offset, std::span<const uint8_t> bytes) {
    if (bytes.empty()) return WireEnqueue::Accepted;
    const auto occurred_at = std::chrono::system_clock::now();
    std::vector<uint8_t> copy(bytes.begin(), bytes.end());
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!accepting_ || !accept_wire_) return WireEnqueue::Inactive;
        const size_t cost = copy.size() + sizeof(Entry);
        if (cost > kWireQueueBytesMax - wire_queued_bytes_) {
            accept_wire_ = false;
            return WireEnqueue::Full;
        }
        wire_queued_bytes_ += cost;
        queue_.push_back({Kind::Wire, occurred_at, LogLevel::Debug, {},
                           sending, offset, std::move(copy)});
    }
    ready_.notify_one();
    return WireEnqueue::Accepted;
}

bool AsyncExecutionLog::write_wire(const Entry& entry) {
    const std::string header = std::string(entry.sending ? "wire send" : "wire recv") +
        " offset=" + std::to_string(entry.offset) + " len=" +
        std::to_string(entry.bytes.size());
    if (!wire_.append_at(header, LogLevel::Debug, entry.occurred_at)) return false;
    static constexpr char hex[] = "0123456789abcdef";
    for (size_t row = 0; row < entry.bytes.size(); row += 16) {
        char address[9]{};
        std::snprintf(address, sizeof(address), "%08llx",
                      static_cast<unsigned long long>(entry.offset + row));
        std::string line(address);
        line += "  ";
        std::string ascii;
        for (size_t col = 0; col < 16; ++col) {
            if (row + col < entry.bytes.size()) {
                const uint8_t byte = entry.bytes[row + col];
                line.push_back(hex[byte >> 4]);
                line.push_back(hex[byte & 15]);
                ascii.push_back(byte >= 0x20 && byte < 0x7f ? static_cast<char>(byte) : '.');
            } else {
                line += "  ";
            }
            line.push_back(' ');
            if (col == 7) line.push_back(' ');
        }
        line += "|" + ascii + "|";
        if (!wire_.append_at(line, LogLevel::Debug, entry.occurred_at)) return false;
    }
    return true;
}

void AsyncExecutionLog::fail(Kind kind, std::chrono::system_clock::time_point occurred_at) {
    if (kind == Kind::Wire) {
        stage_.append_at("Wire capture stopped writing.", LogLevel::Error, occurred_at);
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (kind == Kind::Stage) accept_stage_ = write_stage_ = false;
        else accept_wire_ = write_wire_ = false;
    }
    if (on_error_) on_error_(kind == Kind::Wire);
}

void AsyncExecutionLog::sync_dirty(bool& stage_dirty, bool& wire_dirty) {
    if (stage_dirty && !stage_.sync()) fail(Kind::Stage, std::chrono::system_clock::now());
    if (wire_dirty && !wire_.sync()) fail(Kind::Wire, std::chrono::system_clock::now());
    stage_dirty = wire_dirty = false;
}

void AsyncExecutionLog::run() {
    bool stage_dirty = false;
    bool wire_dirty = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stage_dirty = write_stage_;
        wire_dirty = write_wire_;
    }
    auto deadline = std::chrono::steady_clock::now() + sync_interval_;
    for (;;) {
        Entry entry{};
        bool writable = false;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            ready_.wait_until(lock, deadline, [&] { return !queue_.empty() || !accepting_; });
            if (queue_.empty()) {
                if (accepting_) {
                    lock.unlock();
                    sync_dirty(stage_dirty, wire_dirty);
                    deadline = std::chrono::steady_clock::now() + sync_interval_;
                    continue;
                }
                const bool stage_enabled = write_stage_;
                const bool wire_enabled = write_wire_;
                lock.unlock();
                const bool stage_closed = stage_.finish();
                const bool wire_closed = wire_.finish();
                if (!stage_closed && stage_enabled && on_error_) on_error_(false);
                if (!wire_closed && wire_enabled && on_error_) on_error_(true);
                return;
            }
            entry = std::move(queue_.front());
            queue_.pop_front();
            const size_t cost = sizeof(Entry) + (entry.kind == Kind::Stage ?
                                 entry.message.size() : entry.bytes.size());
            if (entry.kind == Kind::Stage) {
                stage_queued_bytes_ -= cost;
                writable = write_stage_;
            } else {
                wire_queued_bytes_ -= cost;
                writable = write_wire_;
            }
        }
        if (writable) {
            const bool ok = entry.kind == Kind::Stage ?
                stage_.append_at(entry.message, entry.level, entry.occurred_at) :
                write_wire(entry);
            if (!ok) {
                if (entry.kind == Kind::Stage) stage_dirty = false;
                else wire_dirty = false;
                fail(entry.kind, entry.occurred_at);
            } else if (entry.kind == Kind::Stage) {
                stage_dirty = entry.level != LogLevel::Error;
            } else {
                wire_dirty = true;
            }
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            sync_dirty(stage_dirty, wire_dirty);
            deadline = std::chrono::steady_clock::now() + sync_interval_;
        }
    }
}

void AsyncExecutionLog::drain() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        accepting_ = false;
    }
    ready_.notify_one();
    if (worker_.joinable()) worker_.join();
    std::lock_guard<std::mutex> lock(mutex_);
    queue_.clear();
    stage_queued_bytes_ = wire_queued_bytes_ = 0;
    accept_stage_ = accept_wire_ = write_stage_ = write_wire_ = false;
    on_error_ = {};
}

}
