#include "checklist.hpp"
#include "nim_read_ahead.hpp"
#include "pack_plan.hpp"
#include "scope_exit.hpp"

#include <gtest/gtest.h>
#include <minizip/zip.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <memory>
#include <span>
#include <unistd.h>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

static_assert(quickrop::nim::send_buffer_target_bytes(32 * 1024) == 256 * 1024);
static_assert(quickrop::nim::send_buffer_target_bytes(256 * 1024) == 256 * 1024);
static_assert(quickrop::nim::send_buffer_target_bytes(512 * 1024) == 512 * 1024);
static_assert(quickrop::nim::kTransferTimeoutNs >
              1'442'084'352ULL * 1'000'000'000 / (2 * 1024 * 1024));

bool check_aligned_prefetch() {
    std::unique_ptr<uint8_t, decltype(&std::free)> aligned(
        static_cast<uint8_t*>(std::aligned_alloc(0x1000, 0x1000)), &std::free);
    if (!aligned) return false;
    const bool page_aligned = (reinterpret_cast<uintptr_t>(aligned.get()) & 0xfff) == 0;
    std::vector<uint8_t> source(19);
    for (size_t i = 0; i < source.size(); ++i) source[i] = static_cast<uint8_t>(i + 1);
    std::vector<uint8_t> output(source.size());
    size_t position = 0;
    const auto read = [&](std::span<uint8_t> scratch) -> ssize_t {
        const size_t count = std::min({scratch.size(), size_t(3), source.size() - position});
        std::copy_n(source.begin() + position, count, scratch.begin());
        position += count;
        return static_cast<ssize_t>(count);
    };
    const bool copied = quickrop::nim::read_into_prefetch(
        read, {aligned.get(), source.size()}, output);
    const bool rejected_short_scratch = !quickrop::nim::read_into_prefetch(
        read, {aligned.get(), source.size() - 1}, output);
    const bool rejected_eof = !quickrop::nim::read_into_prefetch(
        [](std::span<uint8_t>) -> ssize_t { return 0; },
        {aligned.get(), source.size()}, output);
    const bool rejected_overflow = !quickrop::nim::read_into_prefetch(
        [](std::span<uint8_t> available) -> ssize_t {
            return static_cast<ssize_t>(available.size() + 1);
        }, {aligned.get(), source.size()}, output);
    return page_aligned && copied && position == source.size() && output == source &&
           rejected_short_scratch && rejected_eof && rejected_overflow;
}

bool check_read_ahead() {
    std::vector<uint8_t> source(19);
    for (size_t i = 0; i < source.size(); ++i) source[i] = static_cast<uint8_t>(i + 1);
    std::atomic<bool> cancel{false};
    std::atomic<bool> stop{false};
    std::atomic<int> reads{0};
    std::atomic<int> verified{0};
    size_t position = 0;
    quickrop::nim::ReadAhead prefetch(source.size(), 5, cancel, stop,
        [&](std::span<uint8_t> output) {
            if (output.size() > source.size() - position) return false;
            for (size_t done = 0; done < output.size();) {
                const size_t part = std::min<size_t>(3, output.size() - done);
                std::copy_n(source.begin() + position, part, output.begin() + done);
                position += part;
                done += part;
            }
            reads.fetch_add(1);
            return true;
        },
        [&] { verified.fetch_add(1); return position == source.size(); });
    std::vector<uint8_t> received;
    const auto first = prefetch.next();
    if (first.empty()) return false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    while (reads.load() < 2 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    if (reads.load() < 2) return false;
    received.insert(received.end(), first.begin(), first.end());
    if (!prefetch.consumed()) return false;
    while (received.size() < source.size()) {
        const auto chunk = prefetch.next();
        if (chunk.empty()) return false;
        received.insert(received.end(), chunk.begin(), chunk.end());
        if (!prefetch.consumed()) return false;
    }
    return prefetch.finish() && received == source && verified.load() == 1;
}

bool check_read_ahead_errors() {
    std::atomic<bool> cancel{false};
    std::atomic<bool> stop{false};
    std::atomic<int> reads{0};
    quickrop::nim::ReadAhead failed(12, 5, cancel, stop,
        [&](std::span<uint8_t> output) {
            if (reads.fetch_add(1) != 0) return false;
            std::fill(output.begin(), output.end(), 0x7f);
            return true;
        }, [] { return true; });
    if (failed.next().size() != 5 || !failed.consumed() ||
        !failed.next().empty() || failed.finish()) return false;
    cancel.store(true);
    quickrop::nim::ReadAhead canceled(5, 5, cancel, stop,
        [](std::span<uint8_t>) { return true; }, [] { return true; });
    if (!canceled.next().empty() || canceled.finish()) return false;
    quickrop::nim::ReadAhead invalid(5, 1024 * 1024 + 1, cancel, stop,
        [](std::span<uint8_t>) { return true; }, [] { return true; });
    return invalid.next().empty() && !invalid.finish();
}

bool add_zip_entry(zipFile archive, const char* name, const std::string& body) {
    zip_fileinfo info{};
    if (zipOpenNewFileInZip(archive, name, &info, nullptr, 0, nullptr, 0, nullptr,
                            Z_DEFLATED, Z_DEFAULT_COMPRESSION) != ZIP_OK) return false;
    const bool written = body.empty() ||
        zipWriteInFileInZip(archive, body.data(), static_cast<unsigned>(body.size())) == ZIP_OK;
    return zipCloseFileInZip(archive) == ZIP_OK && written;
}

TEST(PackPlan, ReadAheadCallbackUsesSpan) {
    static_assert(std::is_same_v<quickrop::nim::ReadAhead::Read,
                                 std::function<bool(std::span<uint8_t>)>>);
}

TEST(PackPlan, PayloadNamesAreViews) {
    static_assert(std::is_same_v<decltype(quickrop::pack::kPayloadBase),
                                 const std::string_view>);
    static_assert(std::is_same_v<decltype(quickrop::pack::kPayloadDefaultDir),
                                 const std::string_view>);
}

TEST(PackPlan, ArchivePrefixHasValueSemantics) {
    static_assert(std::is_same_v<decltype(quickrop::pack::archive_payload_prefix(
                      std::declval<unzFile>())), quickrop::pack::ArchivePrefix>);
}

TEST(PackPlan, PrerequisitesRequireEveryCheck) {
    quickrop::PrereqResult progress;
    progress.items.resize(4);
    for (auto& item : progress.items) item.pending = true;
    for (int index : {3, 2, 0}) {
        progress.items[index].pending = false;
        progress.items[index].ok = true;
        EXPECT_FALSE(progress.all_ok());
    }
    progress.items[1].pending = false;
    progress.items[1].ok = true;
    EXPECT_TRUE(progress.all_ok());
}

TEST(PackPlan, ZipSelectionRejectsUnavailableFiles) {
    quickrop::PrereqResult checklist;
    checklist.items.resize(4);
    checklist.items[2].ok = true;
    checklist.items[2].status = quickrop::payload_zip_status(2);
    checklist.payload_zip_paths = {"/QuickROP/bedropfs-kaihen-payload.zip",
                                   "/QuickROP/test-pack-11920.zip"};
    EXPECT_TRUE(checklist.payload_zip_path.empty());
    EXPECT_FALSE(checklist.choose_payload_zip("/QuickROP/missing.zip"));
    ASSERT_TRUE(checklist.choose_payload_zip("/QuickROP/test-pack-11920.zip"));
    EXPECT_EQ(checklist.payload_zip_path, "/QuickROP/test-pack-11920.zip");
    EXPECT_EQ(checklist.items[2].status, "2 valid ZIPs found");
    ASSERT_TRUE(checklist.choose_payload_zip(checklist.payload_zip_paths.front()));
    EXPECT_EQ(checklist.payload_zip_path, checklist.payload_zip_paths.front());
    EXPECT_EQ(checklist.items[2].status, "2 valid ZIPs found");
    checklist.items[2].ok = false;
    EXPECT_FALSE(checklist.choose_payload_zip(checklist.payload_zip_paths.back()));
}

TEST(PackPlan, ZipStatusReportsOnlyValidPackCount) {
    EXPECT_EQ(quickrop::payload_zip_status(0), "No valid payload ZIP found");
    EXPECT_EQ(quickrop::payload_zip_status(1), "1 valid ZIP found");
    EXPECT_EQ(quickrop::payload_zip_status(3), "3 valid ZIPs found");
    EXPECT_EQ(quickrop::payload_zip_scan_status(0, "Too many files in ZIP\nChoose another pack."),
              "Too many files in ZIP");
    EXPECT_EQ(quickrop::payload_zip_scan_status(1, "Too many files in ZIP"),
              "1 valid ZIP found");
}

TEST(PackPlan, ValidPackIncludesGlobalActivation) {
    char path[] = "/tmp/quickrop-valid-pack-XXXXXX";
    const int fd = mkstemp(path);
    ASSERT_GE(fd, 0);
    close(fd);
    const quickrop::ScopeExit cleanup{[&] { unlink(path); }};
    const std::string manifest_body =
        "{\"header\":{\"uuid\":\"555251d1-365e-45ea-a334-ec71dd3d0f0c\","
        "\"version\":[1,2,3]}}";
    zipFile archive = zipOpen64(path, APPEND_STATUS_CREATE);
    ASSERT_NE(archive, nullptr);
    const bool created = add_zip_entry(archive, "manifest.json", manifest_body) &&
        add_zip_entry(archive, "content.zipe", "content") &&
        add_zip_entry(archive, "hbui/index.html", "<html></html>");
    EXPECT_EQ(zipClose(archive, nullptr), ZIP_OK);
    ASSERT_TRUE(created);
    std::atomic<bool> cancel{false};
    quickrop::pack::Plan plan;
    std::string error;
    std::vector<std::string> stages;
    ASSERT_TRUE(quickrop::pack::inspect_resource_pack_zip(path, error,
        [&](const std::string& stage) { stages.push_back(stage); })) << error;
    EXPECT_EQ(stages, (std::vector<std::string>{
        "Checking regular file and ZIP signature.",
        "ZIP opened; checking archive directory.",
        "Archive directory readable; checking pack layout.",
        "Pack layout accepted; checking required files.",
        "Verifying ZIP entries and the native save-write plan.",
    }));
    const std::string dest = quickrop::pack::payload_destination("custompack");
    ASSERT_TRUE(quickrop::pack::read_resource_pack(path, dest, cancel, plan, error)) << error;
    ASSERT_GE(plan.files.size(), size_t{3});
    ASSERT_FALSE(plan.directories.empty());
    ASSERT_FALSE(plan.blob.empty());
    EXPECT_NE(plan.directories.front().find("/resource_packs/custompack"), std::string::npos);
    bool manifest = false;
    bool content = false;
    bool html = false;
    std::string global_body;
    for (const auto& file : plan.files) {
        ASSERT_LE(file.offset, plan.blob.size());
        ASSERT_LE(file.size, plan.blob.size() - file.offset);
        if (file.path == "user0:/minecraftpe/global_resource_packs.json") {
            global_body.assign(plan.blob.begin() + file.offset,
                               plan.blob.begin() + file.offset + file.size);
            continue;
        }
        EXPECT_NE(file.path.find("/resource_packs/custompack/"), std::string::npos);
        manifest |= file.path.ends_with("/manifest.json");
        content |= file.path.ends_with("/content.zipe");
        html |= file.path.ends_with("/hbui/index.html");
    }
    EXPECT_TRUE(manifest);
    EXPECT_TRUE(content);
    EXPECT_TRUE(html);
    EXPECT_NE(global_body.find("\"pack_id\""), std::string::npos);
    EXPECT_NE(global_body.find("555251d1-365e-45ea-a334-ec71dd3d0f0c"), std::string::npos);
    EXPECT_NE(global_body.find("\"version\""), std::string::npos);
}

TEST(PackPlan, FiltersPacksThatExceedTheSaveWriteFileLimit) {
    char path[] = "/tmp/quickrop-too-many-pack-files-XXXXXX";
    const int fd = mkstemp(path);
    ASSERT_GE(fd, 0);
    close(fd);
    const quickrop::ScopeExit cleanup{[&] { unlink(path); }};
    zipFile archive = zipOpen64(path, APPEND_STATUS_CREATE);
    ASSERT_NE(archive, nullptr);
    bool created = add_zip_entry(archive, "manifest.json", "{\"header\":{\"uuid\":\"bedrop\"}}") &&
                   add_zip_entry(archive, "content.zipe", "") &&
                   add_zip_entry(archive, "hbui/index.html", "<html></html>") &&
                   add_zip_entry(archive, "hbui/main.js", "main");
    for (int i = 0; i < 5; ++i) {
        const std::string name = "textures/ui/panorama_" + std::to_string(i) + ".png";
        created &= add_zip_entry(archive, name.c_str(), "image");
    }
    EXPECT_EQ(zipClose(archive, nullptr), ZIP_OK);
    ASSERT_TRUE(created);
    std::string error;
    EXPECT_FALSE(quickrop::pack::inspect_resource_pack_zip(path, error,
        [](const std::string&) {}));
    EXPECT_NE(error.find("Too many files in ZIP"), std::string::npos) << error;
}

TEST(PackPlan, RejectsInvalidManifestBeforeSelection) {
    char path[] = "/tmp/quickrop-invalid-manifest-XXXXXX";
    const int fd = mkstemp(path);
    ASSERT_GE(fd, 0);
    close(fd);
    const quickrop::ScopeExit cleanup{[&] { unlink(path); }};
    zipFile archive = zipOpen64(path, APPEND_STATUS_CREATE);
    ASSERT_NE(archive, nullptr);
    const bool created = add_zip_entry(archive, "manifest.json", "{}") &&
        add_zip_entry(archive, "content.zipe", "") &&
        add_zip_entry(archive, "hbui/index.html", "<html></html>");
    EXPECT_EQ(zipClose(archive, nullptr), ZIP_OK);
    ASSERT_TRUE(created);
    std::string error;
    EXPECT_FALSE(quickrop::pack::inspect_resource_pack_zip(path, error,
        [](const std::string&) {}));
    EXPECT_NE(error.find("Resource manifest has no header UUID"), std::string::npos) << error;
}

TEST(PackPlan, AcceptsKnownPayloadZipBeforeSelection) {
    const char* path = std::getenv("QUICKROP_TEST_VALID_PAYLOAD_ZIP");
    if (!path) GTEST_SKIP() << "Pass a valid Resource Pack ZIP to check the real pack.";
    std::string error;
    EXPECT_TRUE(quickrop::pack::inspect_resource_pack_zip(path, error,
        [](const std::string&) {})) << error;
}

TEST(PackPlan, StockBedropZipIsNotSelectable) {
    const char* path = std::getenv("QUICKROP_TEST_STOCK_BEDROP_ZIP");
    if (!path) GTEST_SKIP() << "Pass an upstream bedROP ZIP to check the real pack.";
    std::string error;
    EXPECT_FALSE(quickrop::pack::inspect_resource_pack_zip(path, error,
        [](const std::string&) {}));
    EXPECT_NE(error.find("Too many files in ZIP"), std::string::npos) << error;
}

TEST(PackPlan, ZipInspectionReportsFinalRejectionStage) {
    char path[] = "/tmp/quickrop-incomplete-pack-XXXXXX";
    const int fd = mkstemp(path);
    ASSERT_GE(fd, 0);
    close(fd);
    const quickrop::ScopeExit cleanup{[&] { unlink(path); }};
    zipFile archive = zipOpen64(path, APPEND_STATUS_CREATE);
    ASSERT_NE(archive, nullptr);
    const bool created = add_zip_entry(archive, "manifest.json", "{}") &&
        add_zip_entry(archive, "content.zipe", "content") &&
        add_zip_entry(archive, "other.txt", "other");
    EXPECT_EQ(zipClose(archive, nullptr), ZIP_OK);
    ASSERT_TRUE(created);
    std::vector<std::string> stages;
    std::string error;
    EXPECT_FALSE(quickrop::pack::inspect_resource_pack_zip(path, error,
        [&](const std::string& stage) { stages.push_back(stage); }));
    ASSERT_EQ(stages.size(), size_t{4});
    EXPECT_EQ(stages.back(), "Pack layout accepted; checking required files.");
    EXPECT_NE(error.find("Missing hbui/index.html"), std::string::npos);
    stages.clear();
    EXPECT_FALSE(quickrop::pack::inspect_resource_pack_zip("quickjs/build.mjs", error,
        [&](const std::string& stage) { stages.push_back(stage); }));
    ASSERT_EQ(stages.size(), size_t{1});
    EXPECT_EQ(stages.front(), "Checking regular file and ZIP signature.");
}

TEST(PackPlan, RejectsInvalidPayloadSourceAndFolder) {
    EXPECT_EQ(quickrop::pack::payload_destination("bad/name"),
              quickrop::pack::payload_destination("payload"));
    std::atomic<bool> cancel{false};
    quickrop::pack::Plan plan;
    std::string error;
    const std::string dest = quickrop::pack::payload_destination("custompack");
    EXPECT_FALSE(quickrop::pack::read_resource_pack("quickjs/build.mjs", dest,
                                                    cancel, plan, error));
    EXPECT_FALSE(error.empty());
}

TEST(PackPlan, StripsMacOSWrapperAndMetadata) {
    std::atomic<bool> cancel{false};
    quickrop::pack::Plan mac_plan;
    std::string error;
    const std::string dest = quickrop::pack::payload_destination("custompack");
    const std::string manifest_json = "{\"header\":{\"uuid\":\"abc\"}}";
    char mac_zip[] = "/tmp/quickrop-macstyle-XXXXXX";
    const int fd = mkstemp(mac_zip);
    ASSERT_GE(fd, 0);
    close(fd);
    const quickrop::ScopeExit cleanup{[&] { unlink(mac_zip); }};
    {
        zipFile zf = zipOpen64(mac_zip, APPEND_STATUS_CREATE);
        ASSERT_NE(zf, nullptr);
        const bool ok = add_zip_entry(zf, "pack/", "") &&
            add_zip_entry(zf, "__MACOSX/._pack", "meta") &&
            add_zip_entry(zf, "pack/manifest.json", manifest_json) &&
            add_zip_entry(zf, "__MACOSX/pack/._manifest.json", "meta") &&
            add_zip_entry(zf, "pack/content.zipe", "content") &&
            add_zip_entry(zf, "pack/hbui/index.html", "<html></html>");
        EXPECT_EQ(zipClose(zf, nullptr), ZIP_OK);
        ASSERT_TRUE(ok);
    }
    ASSERT_TRUE(quickrop::pack::read_resource_pack(mac_zip, dest, cancel, mac_plan, error))
        << error;
    EXPECT_EQ(mac_plan.wrapper, "pack/");
    EXPECT_GE(mac_plan.ignored_entries, size_t{2});
    bool mac_manifest = false, mac_content = false, mac_html = false, mac_global = false;
    for (const auto& file : mac_plan.files) {
        mac_manifest |= file.path.ends_with("/resource_packs/custompack/manifest.json");
        mac_content |= file.path.ends_with("/resource_packs/custompack/content.zipe");
        mac_html |= file.path.ends_with("/resource_packs/custompack/hbui/index.html");
        mac_global |= file.path == "user0:/minecraftpe/global_resource_packs.json";
    }
    EXPECT_TRUE(mac_manifest);
    EXPECT_TRUE(mac_content);
    EXPECT_TRUE(mac_html);
    EXPECT_TRUE(mac_global);
}

TEST(PackPlan, RejectsMultipleWrapperFolders) {
    std::atomic<bool> cancel{false};
    quickrop::pack::Plan plan;
    std::string error;
    const std::string dest = quickrop::pack::payload_destination("custompack");
    const std::string manifest_json = "{\"header\":{\"uuid\":\"abc\"}}";
    char multi_zip[] = "/tmp/quickrop-multidir-XXXXXX";
    const int fd = mkstemp(multi_zip);
    ASSERT_GE(fd, 0);
    close(fd);
    const quickrop::ScopeExit cleanup{[&] { unlink(multi_zip); }};
    {
        zipFile zf = zipOpen64(multi_zip, APPEND_STATUS_CREATE);
        ASSERT_NE(zf, nullptr);
        const bool ok = add_zip_entry(zf, "a/manifest.json", manifest_json) &&
            add_zip_entry(zf, "b/content.zipe", "content");
        EXPECT_EQ(zipClose(zf, nullptr), ZIP_OK);
        ASSERT_TRUE(ok);
    }
    EXPECT_FALSE(quickrop::pack::read_resource_pack(multi_zip, dest, cancel, plan, error));
    EXPECT_NE(error.find("multiple top-level folders"), std::string::npos);
}

TEST(PackPlan, AlignedPrefetch) {
    EXPECT_TRUE(check_aligned_prefetch());
}

TEST(PackPlan, ReadAheadCompletes) {
    EXPECT_TRUE(check_read_ahead());
}

TEST(PackPlan, ReadAheadRejectsErrors) {
    EXPECT_TRUE(check_read_ahead_errors());
}
