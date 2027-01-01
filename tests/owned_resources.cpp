#include "checklist.hpp"
#include "owned_fd.hpp"
#include "scope_exit.hpp"

#include <gtest/gtest.h>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <fcntl.h>
#include <iostream>
#include <mutex>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <utility>

namespace {

bool fd_closes_once() {
    const int raw = open("/dev/null", O_RDONLY);
    if (raw < 0) return false;
    {
        quickrop::OwnedFd first{raw};
        quickrop::OwnedFd second{std::move(first)};
        if (first || second.get() != raw || fcntl(raw, F_GETFD) < 0) return false;
        quickrop::OwnedFd third;
        third = std::move(second);
        if (second || third.get() != raw) return false;
    }
    errno = 0;
    return fcntl(raw, F_GETFD) == -1 && errno == EBADF;
}

bool released_fd_survives() {
    quickrop::OwnedFd file{open("/dev/null", O_RDONLY)};
    if (!file) return false;
    const int raw = file.release();
    const bool live = !file && fcntl(raw, F_GETFD) >= 0;
    close(raw);
    return live;
}

bool checked_close_reports_completion() {
    quickrop::OwnedFd file{open("/dev/null", O_RDONLY)};
    if (!file) return false;
    const int raw = file.get();
    if (!file.close_checked() || file || !file.close_checked()) return false;
    errno = 0;
    return fcntl(raw, F_GETFD) == -1 && errno == EBADF;
}

bool scope_exit_runs_once() {
    int calls = 0;
    {
        quickrop::ScopeExit first{[&] { ++calls; }};
        auto second = std::move(first);
    }
    if (calls != 1) return false;
    {
        quickrop::ScopeExit guard{[&] { ++calls; }};
        guard.release();
    }
    return calls == 1;
}

}

TEST(OwnedResources, FdClosesOnce) {
    EXPECT_TRUE(fd_closes_once());
}

TEST(OwnedResources, ReleasedFdSurvives) {
    EXPECT_TRUE(released_fd_survives());
}

TEST(OwnedResources, CheckedCloseReportsCompletion) {
    EXPECT_TRUE(checked_close_reports_completion());
}

TEST(OwnedResources, ScopeExitRunsOnce) {
    EXPECT_TRUE(scope_exit_runs_once());
}

TEST(OwnedResources, SocketGroupClosesDescriptorsBeforeSubsystem) {
    int sockets[2]{};
    ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets), 0);
    bool closed_before_exit = false;
    int exits = 0;
    {
        quickrop::SocketGroup group{[&] {
            ++exits;
            closed_before_exit = fcntl(sockets[0], F_GETFD) == -1 &&
                                 fcntl(sockets[1], F_GETFD) == -1;
        }};
        group.udp().reset(sockets[0]);
        group.tcp().reset(sockets[1]);
    }
    EXPECT_EQ(exits, 1);
    EXPECT_TRUE(closed_before_exit);
}

TEST(OwnedResources, ChecklistRecheckDoesNotJoinActiveScanOnCaller) {
    std::mutex mutex;
    std::condition_variable changed;
    bool first_started = false;
    bool first_released = false;
    bool request_returned = false;
    bool second_started = false;
    bool first_cancelled = false;
    quickrop::ChecklistWorker worker([&](quickrop::ChecklistTask task,
                                         const std::atomic<bool>& cancel) {
        std::unique_lock<std::mutex> lock(mutex);
        if (task == quickrop::ChecklistTask::Prerequisites) {
            first_started = true;
            changed.notify_all();
            changed.wait(lock, [&] { return first_released; });
            first_cancelled = cancel.load();
        } else {
            second_started = true;
            changed.notify_all();
        }
    });
    worker.request(quickrop::ChecklistTask::Prerequisites);
    bool started = false;
    {
        std::unique_lock<std::mutex> lock(mutex);
        started = changed.wait_for(lock, std::chrono::seconds(2),
                                   [&] { return first_started; });
        if (!started) first_released = true;
    }
    if (!started) {
        changed.notify_all();
        worker.stop();
        FAIL() << "Checklist worker did not start.";
    }
    std::thread requester([&] {
        worker.request(quickrop::ChecklistTask::Payloads);
        {
            std::lock_guard<std::mutex> lock(mutex);
            request_returned = true;
        }
        changed.notify_all();
    });
    bool prompt = false;
    {
        std::unique_lock<std::mutex> lock(mutex);
        prompt = changed.wait_for(lock, std::chrono::milliseconds(200),
                                  [&] { return request_returned; });
        first_released = true;
    }
    changed.notify_all();
    requester.join();
    {
        std::unique_lock<std::mutex> lock(mutex);
        EXPECT_TRUE(changed.wait_for(lock, std::chrono::seconds(2),
                                     [&] { return second_started; }));
    }
    worker.stop();
    EXPECT_TRUE(prompt);
    EXPECT_TRUE(first_cancelled);
}

TEST(OwnedResources, PartialSocketGroupClosesAcquiredDescriptor) {
    int sockets[2]{};
    ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets), 0);
    quickrop::OwnedFd peer{sockets[1]};
    int exits = 0;
    {
        quickrop::SocketGroup group{[&] { ++exits; }};
        group.udp().reset(sockets[0]);
    }
    EXPECT_EQ(exits, 1);
    errno = 0;
    EXPECT_EQ(fcntl(sockets[0], F_GETFD), -1);
    EXPECT_EQ(errno, EBADF);
    EXPECT_GE(fcntl(peer.get(), F_GETFD), 0);
}
