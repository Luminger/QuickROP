#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>

namespace quickrop::nim {

class CompletionGate {
public:
    CompletionGate() = default;
    CompletionGate(const CompletionGate&) = delete;
    CompletionGate& operator=(const CompletionGate&) = delete;

    bool begin_content() {
        std::lock_guard<std::mutex> lock(mutex_);
        if (failed_.load() || finished_.load()) return false;
        ++active_;
        return true;
    }

    void end_content(bool succeeded) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (active_ == 0) {
            mark_failed();
            return;
        }
        --active_;
        if (succeeded) ++completed_;
        else mark_failed();
    }

    bool finish(std::uint64_t bytes_sent) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (failed_.load() || finished_.load() || active_ != 0 ||
            completed_ == 0 || bytes_sent == 0) return false;
        finished_.store(true);
        return true;
    }

    void fail() {
        std::lock_guard<std::mutex> lock(mutex_);
        mark_failed();
    }

    bool failed() const { return failed_.load(); }
    bool finished() const { return finished_.load(); }

private:
    void mark_failed() {
        failed_.store(true);
        finished_.store(false);
    }

    mutable std::mutex mutex_;
    std::atomic<bool> failed_{false};
    std::atomic<bool> finished_{false};
    std::size_t active_ = 0;
    std::size_t completed_ = 0;
};

} // namespace quickrop::nim
