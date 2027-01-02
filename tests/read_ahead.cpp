#include "nim_read_ahead.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <span>
#include <thread>

namespace {

using quickrop::nim::ReadAhead;

constexpr std::size_t kChunkBytes = 16;
constexpr std::size_t kChunks = 3;
constexpr auto kFinishDeadline = std::chrono::seconds(5);

// Runs read_ahead.finish() on a detached thread and fails loudly if it does
// not return within the deadline. A blocked finish() would also hang the
// ReadAhead destructor's join, so the overrun aborts instead of returning:
// the regression this suite guards against must fail fast, not hang CI.
void expect_finish_fails_within_deadline(ReadAhead& read_ahead) {
    std::atomic<bool> done{false};
    std::atomic<bool> result{true};
    std::thread finisher([&] {
        result = read_ahead.finish();
        done = true;
    });
    finisher.detach();
    const auto deadline = std::chrono::steady_clock::now() + kFinishDeadline;
    while (!done.load()) {
        if (std::chrono::steady_clock::now() >= deadline) {
            std::fprintf(stderr,
                         "finish() did not return within the deadline; the "
                         "producer was left parked on an unfinished slot\n");
            std::abort();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    EXPECT_TRUE(!result.load());
}

// A consumer that stops after one chunk without consumed() - the send-failure
// bail-out in nim_sender - leaves the producer parked on that slot forever.
// finish() must request stop so the join returns and reports the undrained
// stream as failed instead of blocking on a slot that never empties.
bool finish_returns_false_after_early_bail() {
    std::atomic<bool> cancel{false};
    std::atomic<bool> stop{false};
    ReadAhead read_ahead(kChunks * kChunkBytes, kChunkBytes, cancel, stop,
                         [](std::span<uint8_t>) { return true; },
                         [] { return true; });
    if (read_ahead.next().size() != kChunkBytes) return false;
    expect_finish_fails_within_deadline(read_ahead);
    return true;
}

bool finish_returns_true_after_full_drain() {
    std::atomic<bool> cancel{false};
    std::atomic<bool> stop{false};
    ReadAhead read_ahead(kChunks * kChunkBytes, kChunkBytes, cancel, stop,
                         [](std::span<uint8_t> out) {
                             for (auto& byte : out) byte = 0xAB;
                             return true;
                         },
                         [] { return true; });
    std::size_t received = 0;
    for (;;) {
        const auto chunk = read_ahead.next();
        if (chunk.empty()) break;
        received += chunk.size();
        if (!read_ahead.consumed()) return false;
    }
    return received == kChunks * kChunkBytes && read_ahead.finish();
}

bool finish_waits_for_final_verification() {
    std::atomic<bool> cancel{false};
    std::atomic<bool> stop{false};
    std::atomic<bool> verifying{false};
    std::atomic<bool> release{false};
    ReadAhead read_ahead(kChunkBytes, kChunkBytes, cancel, stop,
                         [](std::span<uint8_t> out) {
                             std::fill(out.begin(), out.end(), 0xAB);
                             return true;
                         },
                         [&] {
                             verifying.store(true);
                             while (!release.load()) std::this_thread::yield();
                             return true;
                         });
    const auto chunk = read_ahead.next();
    if (chunk.size() != kChunkBytes || !read_ahead.consumed()) {
        release.store(true);
        return false;
    }
    const auto deadline = std::chrono::steady_clock::now() + kFinishDeadline;
    while (!verifying.load() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::yield();
    }
    std::atomic<bool> finished{false};
    std::atomic<bool> succeeded{false};
    std::thread finisher([&] {
        succeeded.store(read_ahead.finish());
        finished.store(true);
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    const bool waited = !finished.load();
    release.store(true);
    finisher.join();
    return verifying.load() && waited && finished.load() && succeeded.load();
}

bool cancel_fails_finish() {
    std::atomic<bool> cancel{false};
    std::atomic<bool> stop{false};
    ReadAhead read_ahead(kChunks * kChunkBytes, kChunkBytes, cancel, stop,
                         [](std::span<uint8_t>) { return true; },
                         [] { return true; });
    if (read_ahead.next().empty()) return false;
    if (!read_ahead.consumed()) return false;
    cancel.store(true);
    if (!read_ahead.next().empty()) return false;
    return !read_ahead.finish();
}

bool failed_read_fails_finish() {
    std::atomic<bool> cancel{false};
    std::atomic<bool> stop{false};
    ReadAhead read_ahead(kChunks * kChunkBytes, kChunkBytes, cancel, stop,
                         [](std::span<uint8_t>) { return false; },
                         [] { return true; });
    if (!read_ahead.next().empty()) return false;
    return !read_ahead.finish();
}

}  // namespace

TEST(ReadAhead, FinishReturnsFalseAfterEarlyBail) {
    EXPECT_TRUE(finish_returns_false_after_early_bail());
}

TEST(ReadAhead, FinishReturnsTrueAfterFullDrain) {
    EXPECT_TRUE(finish_returns_true_after_full_drain());
}

TEST(ReadAhead, FinishWaitsForFinalVerification) {
    EXPECT_TRUE(finish_waits_for_final_verification());
}

TEST(ReadAhead, CancelFailsFinish) {
    EXPECT_TRUE(cancel_fails_finish());
}

TEST(ReadAhead, FailedReadFailsFinish) {
    EXPECT_TRUE(failed_read_fails_finish());
}
