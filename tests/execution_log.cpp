#include "execution_log.hpp"

#include <gtest/gtest.h>
#include <dirent.h>
#include <unistd.h>
#include <array>
#include <atomic>
#include <chrono>
#include <cerrno>
#include <condition_variable>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <system_error>
#include <vector>

struct DirCloser {
    void operator()(DIR* directory) const {
        if (directory) closedir(directory);
    }
};

class ExecutionLogTest : public ::testing::Test {
protected:
    void SetUp() override {
        char* created = mkdtemp(path_);
        ASSERT_NE(created, nullptr);
        root_ = created;
    }

    void TearDown() override {
        if (root_.empty()) return;
        std::error_code error;
        std::filesystem::remove_all(root_, error);
        EXPECT_FALSE(error) << error.message();
    }

    const std::string& root() const { return root_; }

private:
    char path_[sizeof("/tmp/quickrop-log-test-XXXXXX")] = "/tmp/quickrop-log-test-XXXXXX";
    std::string root_;
};

void check_async_log(const std::string& root) {
    const std::string directory = root + "/async";
    quickrop::ExecutionLog stage(directory);
    quickrop::ExecutionLog wire(directory, 512 * 1024);
    std::string stage_path;
    std::string wire_path;
    std::string error;
    ASSERT_TRUE(stage.begin("exploit-11812", "AA:BB:CC:DD:EE:FF", stage_path, error)) << error;
    ASSERT_TRUE(wire.begin("exploit-11812-wire", "AA:BB:CC:DD:EE:FF", wire_path, error))
        << error;
    const auto past = std::chrono::system_clock::from_time_t(0);
    ASSERT_TRUE(stage.append_at("timestamp witness", quickrop::LogLevel::Info, past));
    std::atomic<int> failures{0};
    quickrop::AsyncExecutionLog queued(stage, wire);
    queued.start(true, true, [&](bool) { failures.fetch_add(1); });
    constexpr std::array<uint8_t, 5> payload{'A', 'B', '\n', 0, 'C'};
    ASSERT_TRUE(queued.append_stage("queued stage", quickrop::LogLevel::Info));
    ASSERT_EQ(queued.append_wire(true, 3, payload),
              quickrop::AsyncExecutionLog::WireEnqueue::Accepted);
    ASSERT_TRUE(queued.append_stage("queued detail", quickrop::LogLevel::Debug));
    queued.drain();
    EXPECT_EQ(failures.load(), 0);
    std::ifstream stage_file(stage_path);
    std::ifstream wire_file(wire_path);
    const std::string stage_text(std::istreambuf_iterator<char>{stage_file}, {});
    const std::string wire_text(std::istreambuf_iterator<char>{wire_file}, {});
    const auto info_at = stage_text.find("INFO queued stage");
    const auto debug_at = stage_text.find("DEBUG queued detail");
    ASSERT_NE(info_at, std::string::npos);
    ASSERT_NE(debug_at, std::string::npos);
    EXPECT_GT(debug_at, info_at);
    EXPECT_NE(stage_text.find("1970-01-01T00:00:00Z INFO timestamp witness"),
              std::string::npos);
    EXPECT_NE(wire_text.find("DEBUG wire send offset=3 len=5"), std::string::npos);
    EXPECT_NE(wire_text.find("00000003  41 42 0a 00 43"), std::string::npos);
    EXPECT_EQ(stage_text.find("AB..C"), std::string::npos);
    ASSERT_TRUE(stage.begin("exploit-11812", "AA:BB:CC:DD:EE:FF", stage_path, error)) << error;
    ASSERT_TRUE(wire.begin("exploit-11812-wire", "AA:BB:CC:DD:EE:FF", wire_path, error))
        << error;
    queued.start(true, true, [&](bool) { failures.fetch_add(1); });
    const std::string oversized_stage(256 * 1024, 'x');
    const std::vector<uint8_t> oversized_wire(8 * 1024 * 1024 + 1, 'x');
    EXPECT_EQ(queued.append_wire(true, 0, oversized_wire),
              quickrop::AsyncExecutionLog::WireEnqueue::Full);
    EXPECT_EQ(queued.append_wire(true, 0, payload),
              quickrop::AsyncExecutionLog::WireEnqueue::Inactive);
    EXPECT_TRUE(queued.append_stage("stage survives wire overflow", quickrop::LogLevel::Info));
    EXPECT_FALSE(queued.append_stage(oversized_stage, quickrop::LogLevel::Info));
    queued.drain();
    EXPECT_TRUE(stage.finish());
    EXPECT_TRUE(wire.finish());
    std::ifstream after(stage_path);
    const std::string retained(std::istreambuf_iterator<char>{after}, {});
    EXPECT_EQ(failures.load(), 0);
    EXPECT_NE(retained.find("INFO stage survives wire overflow"), std::string::npos);
}

void check_async_failures(const std::string& root) {
    const std::string directory = root + "/failures";
    quickrop::ExecutionLog stage(directory, 200);
    quickrop::ExecutionLog wire(directory, 180);
    std::string stage_path;
    std::string wire_path;
    std::string error;
    ASSERT_TRUE(stage.begin("exploit-11812", "AA:BB:CC:DD:EE:FF", stage_path, error)) << error;
    ASSERT_TRUE(wire.begin("exploit-11812-wire", "AA:BB:CC:DD:EE:FF", wire_path, error))
        << error;
    std::atomic<int> stage_failures{0};
    std::atomic<int> wire_failures{0};
    quickrop::AsyncExecutionLog queued(stage, wire);
    queued.start(true, true, [&](bool failed_wire) {
        if (failed_wire) wire_failures.fetch_add(1);
        else stage_failures.fetch_add(1);
    });
    constexpr std::array<uint8_t, 32> payload{};
    ASSERT_EQ(queued.append_wire(true, 0, payload),
              quickrop::AsyncExecutionLog::WireEnqueue::Accepted);
    queued.drain();
    EXPECT_TRUE(stage.finish());
    EXPECT_TRUE(wire.finish());
    std::ifstream saved(stage_path);
    const std::string text(std::istreambuf_iterator<char>{saved}, {});
    EXPECT_EQ(wire_failures.load(), 1);
    EXPECT_EQ(stage_failures.load(), 0);
    EXPECT_NE(text.find("ERROR Wire capture stopped writing."), std::string::npos);
    ASSERT_TRUE(stage.begin("exploit-11812", "AA:BB:CC:DD:EE:FF", stage_path, error)) << error;
    queued.start(true, false, [&](bool failed_wire) {
        if (failed_wire) wire_failures.fetch_add(1);
        else stage_failures.fetch_add(1);
    });
    ASSERT_TRUE(queued.append_stage(std::string(300, 'x'), quickrop::LogLevel::Info));
    ASSERT_TRUE(queued.append_stage("queued after failure", quickrop::LogLevel::Info));
    queued.drain();
    EXPECT_TRUE(stage.finish());
    EXPECT_EQ(stage_failures.load(), 1);
    EXPECT_EQ(wire_failures.load(), 1);
}

void check_flush_failures(const std::string& root) {
    const std::string directory = root + "/flush";
    int sync_calls = 0;
    const auto failing_sync = [&](int) {
        ++sync_calls;
        errno = EIO;
        return -1;
    };
    quickrop::ExecutionLog direct(directory, 512 * 1024, failing_sync);
    std::string path;
    std::string error;
    ASSERT_TRUE(direct.begin("exploit-11812", "AA:BB:CC:DD:EE:FF", path, error)) << error;
    EXPECT_FALSE(direct.append("flush failed", quickrop::LogLevel::Error));
    EXPECT_FALSE(direct.finish());
    EXPECT_GE(sync_calls, 2);

    quickrop::ExecutionLog stage(directory, 512 * 1024, failing_sync);
    quickrop::ExecutionLog wire(directory);
    ASSERT_TRUE(stage.begin("exploit-11812", "AA:BB:CC:DD:EE:FF", path, error)) << error;
    std::atomic<int> stage_failures{0};
    quickrop::AsyncExecutionLog queued(stage, wire);
    queued.start(true, false, [&](bool failed_wire) {
        if (!failed_wire) stage_failures.fetch_add(1);
    });
    ASSERT_TRUE(queued.append_stage("queued before flush", quickrop::LogLevel::Info));
    queued.drain();
    EXPECT_EQ(stage_failures.load(), 1);
    EXPECT_TRUE(stage.finish());
}

void check_milestone_log(const std::string& root) {
    const std::string directory = root + "/milestones";
    quickrop::ExecutionLog stage(directory);
    quickrop::ExecutionLog wire(directory);
    std::string path;
    std::string error;
    ASSERT_TRUE(stage.begin("exploit-11812", "AA:BB:CC:DD:EE:FF", path, error)) << error;
    quickrop::AsyncExecutionLog queued(stage, wire);
    std::atomic<int> failures{0};
    queued.start(true, false, [&](bool) { failures.fetch_add(1); });
    constexpr std::array<uint8_t, 4> payload{'A', 'B', 'C', 'D'};
    ASSERT_TRUE(queued.append_stage("QuickJS script installed", quickrop::LogLevel::Info));
    EXPECT_EQ(queued.append_wire(true, 0, payload),
              quickrop::AsyncExecutionLog::WireEnqueue::Inactive);
    ASSERT_TRUE(queued.append_stage("Native reports missing", quickrop::LogLevel::Error));
    queued.drain();
    EXPECT_TRUE(stage.finish());
    std::ifstream saved(path);
    const std::string text(std::istreambuf_iterator<char>{saved}, {});
    std::unique_ptr<DIR, DirCloser> dir{opendir(directory.c_str())};
    ASSERT_TRUE(dir);
    size_t files = 0;
    while (dirent* entry = readdir(dir.get())) {
        if (std::string(entry->d_name).ends_with(".log")) ++files;
    }
    EXPECT_EQ(failures.load(), 0);
    EXPECT_EQ(files, size_t{1});
    EXPECT_NE(text.find("INFO QuickJS script installed"), std::string::npos);
    EXPECT_NE(text.find("ERROR Native reports missing"), std::string::npos);
    EXPECT_EQ(text.find("wire send"), std::string::npos);
}

TEST_F(ExecutionLogTest, SanitizesAndPersistsLogEntries) {
    const std::string directory = root() + "/logs";
    quickrop::ExecutionLog log(directory);
    std::string path;
    std::string error;
    ASSERT_TRUE(log.begin("exploit-11812", "AA:BB:CC:DD:EE:FF", path, error)) << error;
    ASSERT_TRUE(log.append("first\nsecond\tline", quickrop::LogLevel::Info));
    ASSERT_TRUE(log.append("request #16 payload chunk", quickrop::LogLevel::Debug));
    ASSERT_TRUE(log.append("debugger closed", quickrop::LogLevel::Error));
    EXPECT_TRUE(log.finish());
    std::ifstream saved(path);
    const std::string text(std::istreambuf_iterator<char>{saved}, {});
    EXPECT_NE(text.find("QuickROP unknown exploit-11812"), std::string::npos);
    EXPECT_NE(text.find("target=AA:BB:CC:DD:EE:FF"), std::string::npos);
    EXPECT_NE(text.find("first second line"), std::string::npos);
    EXPECT_NE(text.find("DEBUG request #16 payload chunk"), std::string::npos);
    EXPECT_EQ(text.find("INFO DBG"), std::string::npos);
    EXPECT_NE(text.find("ERROR debugger closed"), std::string::npos);
    EXPECT_EQ(text.find("first\nsecond"), std::string::npos);
}

TEST_F(ExecutionLogTest, SyncsDirtyLogWhileRunningAndSkipsCleanIntervals) {
    std::mutex mutex;
    std::condition_variable changed;
    int syncs = 0;
    quickrop::ExecutionLog stage(root() + "/live", 512 * 1024, [&](int fd) {
        const int result = fsync(fd);
        {
            std::lock_guard<std::mutex> lock(mutex);
            ++syncs;
        }
        changed.notify_one();
        return result;
    });
    quickrop::ExecutionLog wire(root() + "/live");
    std::string path;
    std::string error;
    ASSERT_TRUE(stage.begin("session", "", path, error)) << error;
    quickrop::AsyncExecutionLog queued(stage, wire, std::chrono::milliseconds(20));
    std::atomic<int> failures{0};
    queued.start(true, false, [&](bool) { failures.fetch_add(1); });
    {
        std::unique_lock<std::mutex> lock(mutex);
        ASSERT_TRUE(changed.wait_for(lock, std::chrono::seconds(5), [&] { return syncs >= 1; }));
        EXPECT_FALSE(changed.wait_for(lock, std::chrono::milliseconds(80),
                                      [&] { return syncs > 1; }));
    }
    ASSERT_TRUE(queued.append_stage("first live entry", quickrop::LogLevel::Info));
    {
        std::unique_lock<std::mutex> lock(mutex);
        ASSERT_TRUE(changed.wait_for(lock, std::chrono::seconds(5), [&] { return syncs >= 2; }));
    }
    ASSERT_TRUE(queued.append_stage("second live entry", quickrop::LogLevel::Info));
    {
        std::unique_lock<std::mutex> lock(mutex);
        ASSERT_TRUE(changed.wait_for(lock, std::chrono::seconds(5), [&] { return syncs >= 3; }));
    }
    queued.drain();
    EXPECT_EQ(failures.load(), 0);
    std::ifstream saved(path);
    const std::string text(std::istreambuf_iterator<char>{saved}, {});
    EXPECT_NE(text.find("INFO first live entry"), std::string::npos);
    EXPECT_NE(text.find("INFO second live entry"), std::string::npos);
}

TEST_F(ExecutionLogTest, ErrorEntryDoesNotTriggerRedundantPeriodicSync) {
    std::mutex mutex;
    std::condition_variable changed;
    int syncs = 0;
    quickrop::ExecutionLog stage(root() + "/live-error", 512 * 1024, [&](int fd) {
        const int result = fsync(fd);
        {
            std::lock_guard<std::mutex> lock(mutex);
            ++syncs;
        }
        changed.notify_one();
        return result;
    });
    quickrop::ExecutionLog wire(root() + "/live-error");
    std::string path;
    std::string error;
    ASSERT_TRUE(stage.begin("session", "", path, error)) << error;
    quickrop::AsyncExecutionLog queued(stage, wire, std::chrono::milliseconds(20));
    queued.start(true, false, {});
    ASSERT_TRUE(queued.append_stage("failure detail", quickrop::LogLevel::Error));
    {
        std::unique_lock<std::mutex> lock(mutex);
        ASSERT_TRUE(changed.wait_for(lock, std::chrono::seconds(5), [&] { return syncs >= 1; }));
        EXPECT_FALSE(changed.wait_for(lock, std::chrono::milliseconds(80),
                                      [&] { return syncs > 1; }));
    }
    queued.drain();
    std::ifstream saved(path);
    const std::string text(std::istreambuf_iterator<char>{saved}, {});
    EXPECT_NE(text.find("ERROR failure detail"), std::string::npos);
}

TEST_F(ExecutionLogTest, ReportsPeriodicSyncFailureOnce) {
    quickrop::ExecutionLog stage(root() + "/sync-failure", 512 * 1024, [](int) {
        errno = EIO;
        return -1;
    });
    quickrop::ExecutionLog wire(root() + "/sync-failure");
    std::string path;
    std::string error;
    ASSERT_TRUE(stage.begin("session", "", path, error)) << error;
    quickrop::AsyncExecutionLog queued(stage, wire, std::chrono::milliseconds(20));
    std::mutex mutex;
    std::condition_variable changed;
    int failures = 0;
    queued.start(true, false, [&](bool failed_wire) {
        EXPECT_FALSE(failed_wire);
        {
            std::lock_guard<std::mutex> lock(mutex);
            ++failures;
        }
        changed.notify_one();
    });
    ASSERT_TRUE(queued.append_stage("unsynced live entry", quickrop::LogLevel::Info));
    {
        std::unique_lock<std::mutex> lock(mutex);
        ASSERT_TRUE(changed.wait_for(lock, std::chrono::seconds(5), [&] { return failures > 0; }));
    }
    EXPECT_FALSE(queued.append_stage("after failure", quickrop::LogLevel::Info));
    queued.drain();
    EXPECT_EQ(failures, 1);
}

TEST_F(ExecutionLogTest, ReportsWirePeriodicSyncFailure) {
    quickrop::ExecutionLog stage(root() + "/wire-sync-failure");
    quickrop::ExecutionLog wire(root() + "/wire-sync-failure", 512 * 1024, [](int) {
        errno = EIO;
        return -1;
    });
    std::string path;
    std::string wire_path;
    std::string error;
    ASSERT_TRUE(stage.begin("session", "", path, error)) << error;
    ASSERT_TRUE(wire.begin("exploit-11812-wire", "", wire_path, error)) << error;
    quickrop::AsyncExecutionLog queued(stage, wire, std::chrono::milliseconds(20));
    std::mutex mutex;
    std::condition_variable changed;
    int failures = 0;
    queued.start(true, true, [&](bool failed_wire) {
        EXPECT_TRUE(failed_wire);
        {
            std::lock_guard<std::mutex> lock(mutex);
            ++failures;
        }
        changed.notify_one();
    });
    constexpr std::array<uint8_t, 1> payload{'A'};
    ASSERT_EQ(queued.append_wire(true, 0, payload),
              quickrop::AsyncExecutionLog::WireEnqueue::Accepted);
    {
        std::unique_lock<std::mutex> lock(mutex);
        ASSERT_TRUE(changed.wait_for(lock, std::chrono::seconds(5), [&] { return failures > 0; }));
    }
    EXPECT_EQ(queued.append_wire(true, 1, payload),
              quickrop::AsyncExecutionLog::WireEnqueue::Inactive);
    queued.drain();
    EXPECT_EQ(failures, 1);
    std::ifstream saved(path);
    const std::string text(std::istreambuf_iterator<char>{saved}, {});
    EXPECT_NE(text.find("ERROR Wire capture stopped writing."), std::string::npos);
}

TEST_F(ExecutionLogTest, RotatesOnlyLogFiles) {
    const std::string directory = root() + "/logs";
    quickrop::ExecutionLog log(directory);
    std::string path;
    std::string error;
    ASSERT_TRUE(log.begin("exploit-11812", "AA:BB:CC:DD:EE:FF", path, error)) << error;
    EXPECT_TRUE(log.finish());
    const std::string unrelated = directory + "/notes.txt";
    std::ofstream(unrelated) << "keep";
    for (int i = 0; i < 18; ++i) {
        ASSERT_TRUE(log.begin("exploit-11812", "AA:BB:CC:DD:EE:FF", path, error)) << error;
        ASSERT_TRUE(log.append("one attempt", quickrop::LogLevel::Info));
        EXPECT_TRUE(log.finish());
    }
    std::unique_ptr<DIR, DirCloser> dir{opendir(directory.c_str())};
    ASSERT_TRUE(dir);
    size_t count = 0;
    while (dirent* entry = readdir(dir.get())) {
        if (std::string(entry->d_name).ends_with(".log")) ++count;
    }
    EXPECT_EQ(count, size_t{16});
    EXPECT_EQ(access(unrelated.c_str(), F_OK), 0);
}

TEST_F(ExecutionLogTest, EnforcesByteBudget) {
    const std::string directory = root() + "/bounded";
    quickrop::ExecutionLog log(directory);
    std::string path;
    std::string error;
    ASSERT_TRUE(log.begin("exploit-11812", "AA:BB:CC:DD:EE:FF", path, error)) << error;
    const std::string large_line(2048, 'a');
    bool hit_limit = false;
    for (int i = 0; i < 400; ++i) {
        if (!log.append(large_line, quickrop::LogLevel::Info)) {
            hit_limit = true;
            break;
        }
    }
    EXPECT_TRUE(log.finish());
    std::ifstream bounded(path, std::ios::binary | std::ios::ate);
    ASSERT_TRUE(bounded.good());
    EXPECT_TRUE(hit_limit);
    EXPECT_GT(bounded.tellg(), std::streampos{0});
    EXPECT_LE(bounded.tellg(), std::streampos{512 * 1024});
}

TEST_F(ExecutionLogTest, QueuesAndBoundsDiagnosticWire) {
    check_async_log(root());
}

TEST_F(ExecutionLogTest, ReportsStageAndWireFailures) {
    check_async_failures(root());
}

TEST_F(ExecutionLogTest, ReportsFlushFailures) {
    check_flush_failures(root());
}

TEST_F(ExecutionLogTest, KeepsMilestonesWithoutDiagnosticWire) {
    check_milestone_log(root());
}
