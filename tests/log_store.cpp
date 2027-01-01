#include "log_line.hpp"
#include "log_store.hpp"
#include "scope_exit.hpp"

#include <gtest/gtest.h>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <unistd.h>
#include <string>
#include <string_view>
#include <vector>

TEST(LogStore, WrapsAtWordsAndSplitsOnlyLongTokens) {
    const auto rows = [](std::string_view text, size_t columns) {
        std::vector<std::string> result;
        const size_t count = quickrop::for_each_log_row(text, columns,
            [&](std::string_view row) { result.emplace_back(row); });
        EXPECT_EQ(count, result.size());
        return result;
    };
    EXPECT_EQ(rows("checking official 1.18.12 digest.", 22),
              (std::vector<std::string>{"checking official", "1.18.12 digest."}));
    EXPECT_EQ(rows("abcdefghijk", 5),
              (std::vector<std::string>{"abcde", "fghij", "k"}));
    EXPECT_EQ(rows("ééé", 3), (std::vector<std::string>{"é", "é", "é"}));
    EXPECT_EQ(rows("é", 1), (std::vector<std::string>{"é"}));
    EXPECT_EQ(rows("  directory  payload", 12),
              (std::vector<std::string>{"  directory", "payload"}));
    EXPECT_EQ(rows("alpha\nbeta", 20), (std::vector<std::string>{"alpha", "beta"}));
    EXPECT_EQ(rows("alpha\n", 20), (std::vector<std::string>{"alpha", ""}));
    EXPECT_EQ(rows("", 20), (std::vector<std::string>{""}));
}

TEST(LogStore, PruningAndShutdown) {
    namespace fs = std::filesystem;
    char template_path[] = "/tmp/quickrop-log-store-XXXXXX";
    const char* root = mkdtemp(template_path);
    ASSERT_NE(root, nullptr);
    const fs::path original = fs::current_path();
    const auto cleanup = quickrop::ScopeExit{[original, root] {
        std::error_code error;
        fs::current_path(original, error);
        fs::remove_all(root, error);
    }};
    std::error_code error;
    fs::current_path(root, error);
    ASSERT_FALSE(error) << error.message();
    fs::create_directories("sdmc:", error);
    ASSERT_FALSE(error) << error.message();
    int failures = 0;
    quickrop::LogStore store([&] { ++failures; });
    std::string log_error;
    ASSERT_TRUE(store.begin_session(log_error)) << log_error;
    EXPECT_TRUE(log_error.empty());
    EXPECT_TRUE(store.healthy());
    for (int i = 0; i < 700; ++i) store.append("line-" + std::to_string(i), false);
    quickrop::LogSnapshot snapshot;
    ASSERT_TRUE(store.try_take_snapshot(snapshot));
    EXPECT_FALSE(snapshot.path.empty());
    ASSERT_EQ(snapshot.lines.size(), size_t{600});
    EXPECT_EQ(snapshot.pruned, 100);
    EXPECT_EQ(snapshot.lines.front().text, "line-100");
    EXPECT_EQ(snapshot.lines.back().text, "line-699");
    const auto revision = snapshot.revision;
    snapshot.pruned = 0;
    EXPECT_FALSE(store.try_take_snapshot(snapshot));
    EXPECT_EQ(snapshot.revision, revision);
    EXPECT_EQ(snapshot.pruned, 0);
    store.append("line-700", true);
    ASSERT_TRUE(store.try_take_snapshot(snapshot));
    ASSERT_EQ(snapshot.lines.size(), size_t{501});
    EXPECT_EQ(snapshot.pruned, 100);
    EXPECT_EQ(snapshot.lines.back().tone, quickrop::LogTone::Error);
    store.shutdown();
    EXPECT_EQ(failures, 0);
}

TEST(LogStore, PersistsTargetScanError) {
    namespace fs = std::filesystem;
    char template_path[] = "/tmp/quickrop-scan-log-XXXXXX";
    const char* root = mkdtemp(template_path);
    ASSERT_NE(root, nullptr);
    const fs::path original = fs::current_path();
    const auto cleanup = quickrop::ScopeExit{[original, root] {
        std::error_code error;
        fs::current_path(original, error);
        fs::remove_all(root, error);
    }};
    std::error_code error;
    fs::current_path(root, error);
    ASSERT_FALSE(error) << error.message();
    fs::create_directories("sdmc:", error);
    ASSERT_FALSE(error) << error.message();
    quickrop::LogStore store;
    std::string log_error;
    ASSERT_TRUE(store.begin_session(log_error)) << log_error;
    const std::string message = "Target scan: Could not open LDN station (0x0000F601).";
    store.append(message, true);
    quickrop::LogSnapshot snapshot;
    ASSERT_TRUE(store.try_take_snapshot(snapshot));
    store.shutdown();
    std::ifstream input(snapshot.path, std::ios::binary);
    ASSERT_TRUE(input.good());
    const std::string contents(std::istreambuf_iterator<char>{input}, {});
    EXPECT_NE(contents.find(message), std::string::npos);
}

TEST(LogStore, LateBoundFailureHandlerRunsOnce) {
    quickrop::LogStore store;
    int failures = 0;
    store.set_failure_callback([&] { ++failures; });
    store.append("no session", true);
    store.append("still no session", true);
    EXPECT_FALSE(store.healthy());
    EXPECT_EQ(failures, 1);
    store.shutdown();
}
