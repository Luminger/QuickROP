#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <span>
#include <stop_token>
#include <thread>
#include <utility>
#include <vector>

namespace quickrop::nim {

// libnx starts TCP sends at 32 KiB and allows 256 KiB. Keep a larger
// buffer if the socket already has one.
constexpr int send_buffer_target_bytes(int current) {
    return std::max(current, 256 * 1024);
}

// A full pinned NSP can outlast the old transfer deadline at normal LDN rates.
// Per-socket I/O still has its shorter stall deadline and user cancellation.
inline constexpr uint64_t kTransferTimeoutNs = 20ULL * 60 * 1'000'000'000;

template <typename Read>
bool read_into_prefetch(Read read, std::span<uint8_t> scratch, std::span<uint8_t> output) {
    if (scratch.empty() || output.empty() || scratch.size() < output.size()) return false;
    size_t done = 0;
    while (done < output.size()) {
        const auto got = read(scratch.first(output.size() - done));
        if (got <= 0 || static_cast<size_t>(got) > output.size() - done) return false;
        std::copy_n(scratch.begin(), static_cast<size_t>(got), output.begin() + done);
        done += static_cast<size_t>(got);
    }
    return true;
}

class ReadAhead {
public:
    using Read = std::function<bool(std::span<uint8_t> output)>;
    using Verify = std::function<bool()>;

    ReadAhead(uint64_t size, size_t chunk_bytes, const std::atomic<bool>& cancel,
              const std::atomic<bool>& stop, Read read, Verify verify)
        : expected_(size), cancel_(cancel), stop_(stop),
          read_(std::move(read)), verify_(std::move(verify)) {
        if (size == 0 || chunk_bytes == 0 || chunk_bytes > 1024 * 1024 ||
            !read_ || !verify_) {
            failed_ = true;
            done_ = true;
            return;
        }
        for (auto& slot : slots_) slot.bytes.resize(chunk_bytes);
        reader_ = std::jthread([this](std::stop_token token) { produce(token); });
    }

    ~ReadAhead() { stop(); }
    ReadAhead(const ReadAhead&) = delete;
    ReadAhead& operator=(const ReadAhead&) = delete;

    std::span<uint8_t> next() {
        std::unique_lock<std::mutex> lock(mutex_);
        if (slots_[consumer_].state == State::InUse) return {};
        while (slots_[consumer_].state != State::Ready && !done_ && !cancelled({})) {
            changed_.wait_for(lock, std::chrono::milliseconds(250));
        }
        if (cancelled({}) || slots_[consumer_].state != State::Ready) return {};
        Slot& slot = slots_[consumer_];
        slot.state = State::InUse;
        return std::span<uint8_t>(slot.bytes).first(slot.used);
    }

    bool consumed() {
        std::lock_guard<std::mutex> lock(mutex_);
        Slot& slot = slots_[consumer_];
        if (slot.state != State::InUse) return false;
        slot.state = State::Empty;
        slot.used = 0;
        consumer_ = (consumer_ + 1) % slots_.size();
        changed_.notify_all();
        return true;
    }

    bool finish() {
        std::unique_lock<std::mutex> lock(mutex_);
        const auto drained = [&] {
            return std::all_of(slots_.begin(), slots_.end(), [](const Slot& slot) {
                return slot.state == State::Empty;
            });
        };
        if (produced_ == expected_ && drained() && !cancelled({})) {
            changed_.wait(lock, [&] { return done_; });
        } else if (reader_.joinable()) {
            reader_.request_stop();
            changed_.notify_all();
        }
        lock.unlock();
        if (reader_.joinable()) reader_.join();
        lock.lock();
        return done_ && !failed_ && produced_ == expected_ && drained() && !cancelled({});
    }

    void stop() {
        if (!reader_.joinable()) return;
        reader_.request_stop();
        changed_.notify_all();
        reader_.join();
    }

private:
    enum class State { Empty, Reading, Ready, InUse };
    struct Slot {
        std::vector<uint8_t> bytes;
        size_t used = 0;
        State state = State::Empty;
    };

    bool cancelled(std::stop_token token) const {
        return token.stop_requested() || cancel_.load() || stop_.load();
    }

    void produce(std::stop_token token) {
        uint64_t remaining = expected_;
        while (remaining && !cancelled(token)) {
            std::unique_lock<std::mutex> lock(mutex_);
            while (slots_[producer_].state != State::Empty && !cancelled(token)) {
                changed_.wait_for(lock, std::chrono::milliseconds(250));
            }
            if (cancelled(token)) break;
            Slot& slot = slots_[producer_];
            slot.state = State::Reading;
            const size_t count = static_cast<size_t>(std::min<uint64_t>(remaining,
                                                                         slot.bytes.size()));
            lock.unlock();
            const bool read_ok = read_(std::span<uint8_t>(slot.bytes).first(count));
            lock.lock();
            if (!read_ok) {
                slot.state = State::Empty;
                failed_ = true;
                break;
            }
            slot.used = count;
            slot.state = State::Ready;
            produced_ += count;
            remaining -= count;
            producer_ = (producer_ + 1) % slots_.size();
            lock.unlock();
            changed_.notify_all();
        }
        const bool verified = remaining == 0 && !cancelled(token) && verify_();
        {
            std::lock_guard<std::mutex> lock(mutex_);
            failed_ |= !verified;
            done_ = true;
        }
        changed_.notify_all();
    }

    const uint64_t expected_;
    const std::atomic<bool>& cancel_;
    const std::atomic<bool>& stop_;
    Read read_;
    Verify verify_;
    std::array<Slot, 2> slots_;
    std::mutex mutex_;
    std::condition_variable changed_;
    std::jthread reader_;
    uint64_t produced_ = 0;
    size_t producer_ = 0;
    size_t consumer_ = 0;
    bool failed_ = false;
    bool done_ = false;
};

}
