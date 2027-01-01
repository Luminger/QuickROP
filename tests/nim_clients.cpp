#include "nim_client_workers.hpp"
#include "nim_completion.hpp"
#include "owned_fd.hpp"

#include <gtest/gtest.h>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <fcntl.h>
#include <iostream>
#include <thread>
#include <unistd.h>
#include <utility>

namespace {

bool wait_until_empty(quickrop::nim::ClientWorkers& clients) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (std::chrono::steady_clock::now() < deadline) {
        if (clients.active() == 0) return true;
        std::this_thread::yield();
    }
    return false;
}

bool limits_active_clients_only() {
    quickrop::nim::ClientWorkers clients;
    std::atomic<bool> release{false};
    bool started = true;
    for (std::size_t index = 0; index < quickrop::nim::ClientWorkers::kMaxActive; ++index) {
        started &= clients.start([&] {
            while (!release.load()) std::this_thread::yield();
        });
    }
    const bool full = clients.active() == quickrop::nim::ClientWorkers::kMaxActive &&
                      !clients.start([] {});
    release.store(true);
    if (!started || !full || !wait_until_empty(clients)) return false;
    for (int index = 0; index < 8; ++index) {
        if (!clients.start([] {}) || !wait_until_empty(clients)) return false;
    }
    return true;
}

bool rejects_premature_finish() {
    quickrop::nim::CompletionGate gate;
    if (gate.finish(1) || !gate.begin_content() || gate.finish(1)) return false;
    gate.end_content(true);
    if (!gate.finish(1) || !gate.finished() || gate.begin_content()) return false;
    gate.fail();
    return gate.failed() && !gate.finished() && !gate.finish(1);
}

bool rejects_failed_content() {
    quickrop::nim::CompletionGate gate;
    if (!gate.begin_content()) return false;
    gate.end_content(true);
    if (!gate.begin_content()) return false;
    gate.end_content(false);
    return gate.failed() && !gate.finished() && !gate.finish(1);
}

bool joins_and_closes_moved_fds() {
    quickrop::nim::ClientWorkers clients;
    quickrop::OwnedFd file{open("/dev/null", O_RDONLY)};
    if (!file) return false;
    const int raw = file.get();
    if (!clients.start([file = std::move(file)] { (void)file.get(); })) return false;
    if (!wait_until_empty(clients)) return false;
    errno = 0;
    return fcntl(raw, F_GETFD) == -1 && errno == EBADF;
}

}

TEST(NimClients, LimitsActiveClientsOnly) {
    EXPECT_TRUE(limits_active_clients_only());
}

TEST(NimClients, RejectsPrematureFinish) {
    EXPECT_TRUE(rejects_premature_finish());
}

TEST(NimClients, RejectsFailedContent) {
    EXPECT_TRUE(rejects_failed_content());
}

TEST(NimClients, JoinsAndClosesMovedFds) {
    EXPECT_TRUE(joins_and_closes_moved_fds());
}
