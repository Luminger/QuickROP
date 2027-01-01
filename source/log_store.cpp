#include "log_store.hpp"

#include <ctime>
#include <utility>

namespace quickrop {

LogStore::LogStore(FailureCallback on_failure) : on_failure_(std::move(on_failure)) {}

LogStore::~LogStore() {
    shutdown();
}

void LogStore::set_failure_callback(FailureCallback callback) {
    std::lock_guard<std::mutex> lock(mutex_);
    on_failure_ = std::move(callback);
}

bool LogStore::begin_session(std::string& error) {
    std::string path;
    const bool ready = execution_log_.begin("session", "", path, error);
    if (!ready) {
        failed_.store(true);
        return false;
    }
    async_log_.start(true, false, [this](bool wire) {
        if (!wire) handle_failure();
    });
    {
        std::lock_guard<std::mutex> lock(mutex_);
        path_ = path;
        ++revision_;
    }
    return true;
}

void LogStore::append_line_locked(const std::string& message, bool error) {
    lines_.push_back(LogLine{message, error ? LogTone::Error : LogTone::Info,
                              std::time(nullptr)});
    ++revision_;
    if (lines_.size() > 600) {
        lines_.erase(lines_.begin(), lines_.begin() + 100);
        pruned_ += 100;
    }
}

void LogStore::handle_failure() {
    if (failed_.exchange(true)) return;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        append_line_locked("SD-card execution log stopped writing.", true);
    }
    FailureCallback callback;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        callback = on_failure_;
    }
    if (callback) callback();
}

void LogStore::append(const std::string& message, bool error) {
    bool notify = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        append_line_locked(message, error);
        if (!failed_.load()) {
            if (!async_log_.append_stage(message, error ? LogLevel::Error : LogLevel::Info) &&
                !failed_.exchange(true)) {
                append_line_locked("SD-card execution log stopped writing.", true);
                notify = true;
            }
        }
    }
    if (notify) {
        FailureCallback callback;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            callback = on_failure_;
        }
        if (callback) callback();
    }
}

bool LogStore::try_take_snapshot(LogSnapshot& snapshot) {
    std::unique_lock<std::mutex> lock(mutex_, std::try_to_lock);
    if (!lock.owns_lock() || snapshot.revision == revision_) return false;
    LogSnapshot next;
    next.lines = lines_;
    next.path = path_;
    next.pruned = pruned_;
    next.revision = revision_;
    snapshot = std::move(next);
    pruned_ = 0;
    return true;
}

void LogStore::shutdown() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        on_failure_ = {};
    }
    async_log_.drain();
}

} // namespace quickrop
