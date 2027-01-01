#include "nsp_catalog.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <vector>

namespace {

void put32(std::vector<uint8_t>& bytes, size_t offset, uint32_t value) {
    for (size_t i = 0; i < 4; ++i) bytes[offset + i] = static_cast<uint8_t>(value >> (8 * i));
}

void put64(std::vector<uint8_t>& bytes, size_t offset, uint64_t value) {
    for (size_t i = 0; i < 8; ++i) bytes[offset + i] = static_cast<uint8_t>(value >> (8 * i));
}

std::vector<uint8_t> header_for(const quickrop::update::PackageSpec& spec) {
    struct Entry {
        std::string name;
        uint64_t offset;
        uint64_t size;
    };
    std::vector<Entry> entries;
    for (size_t i = 0; i < spec.content.size(); ++i) {
        entries.push_back({std::string(spec.content[i].id) + (i == 0 ? ".cnmt.nca" : ".nca"),
                           spec.content[i].offset, spec.content[i].size});
    }
    constexpr char rights[] = "0100d710046948000000000000000004";
    entries.push_back({std::string(rights) + ".tik", spec.ticket.offset, spec.ticket.size});
    entries.push_back({std::string(rights) + ".cert", spec.certificate.offset,
                       spec.certificate.size});
    uint64_t base = std::min(spec.ticket.offset, spec.certificate.offset);
    for (const auto& entry : spec.content) base = std::min(base, entry.offset);
    const size_t names_start = 16 + entries.size() * 24;
    const size_t strings_size = static_cast<size_t>(base) - names_start;
    std::vector<uint8_t> bytes(base, 0);
    std::memcpy(bytes.data(), "PFS0", 4);
    put32(bytes, 4, static_cast<uint32_t>(entries.size()));
    put32(bytes, 8, static_cast<uint32_t>(strings_size));
    size_t cursor = 0;
    for (size_t i = 0; i < entries.size(); ++i) {
        const auto& entry = entries[i];
        if (cursor + entry.name.size() + 1 > strings_size) return {};
        put64(bytes, 16 + i * 24, entry.offset - base);
        put64(bytes, 24 + i * 24, entry.size);
        put32(bytes, 32 + i * 24, static_cast<uint32_t>(cursor));
        std::copy(entry.name.begin(), entry.name.end(), bytes.begin() + names_start + cursor);
        cursor += entry.name.size() + 1;
    }
    return bytes;
}

} // namespace

TEST(NspCatalog, ProfilesExposeTextAsValues) {
    static_assert(std::is_same_v<decltype(quickrop::update::kPackages.front().version),
                                 std::string_view>);
    static_assert(std::is_same_v<decltype(quickrop::update::kPackages.front().content[0].id),
                                 std::string_view>);
}

TEST(NspCatalog, PinsOfficialSha1Digests) {
    constexpr std::array<std::string_view, 2> expected{
        "f0e70b8942f8f41ac1bb1ff1c9b6d8556d12e30a",
        "3c36357acddbcdeab56f8c7d4a68489ce48eddff",
    };
    for (size_t i = 0; i < expected.size(); ++i) {
        const auto digest = quickrop::update::kPackages[i].expected_sha1;
        EXPECT_EQ(digest, expected[i]);
        EXPECT_EQ(digest.size(), size_t{40});
        EXPECT_TRUE(std::all_of(digest.begin(), digest.end(), [](char ch) {
            return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
        }));
    }
}

TEST(NspCatalog, RecognizesMixedCaseExtension) {
    EXPECT_TRUE(quickrop::update::has_nsp_extension("renamed.NSP"));
    EXPECT_TRUE(quickrop::update::has_nsp_extension("renamed.NsP"));
    EXPECT_FALSE(quickrop::update::has_nsp_extension("renamed.nsp.zip"));
    EXPECT_FALSE(quickrop::update::has_nsp_extension("nsp"));
}

TEST(NspCatalog, SortsAndFiltersCandidateNames) {
    const std::vector<std::string> names{"pack.zip", "z.NsP", "a.nsp", "notes.txt", "B.NSP"};
    EXPECT_EQ(quickrop::update::candidate_names(names),
              (std::vector<std::string>{"a.nsp", "B.NSP", "z.NsP"}));
}

TEST(NspCatalog, EscapesControlBytesInCandidateLog) {
    EXPECT_EQ(quickrop::update::printable_log_text("update\nfile.NsP"), "update?file.NsP");
    EXPECT_EQ(quickrop::update::printable_log_text(std::string(200, 'a')).size(), size_t{183});
}

TEST(NspCatalog, StartsBothVersionChecksBeforeEitherFinishes) {
    std::mutex mutex;
    std::condition_variable ready;
    size_t started = 0;
    std::array<bool, 2> overlapped{};
    quickrop::update::run_update_checks([&](size_t index) {
        std::unique_lock lock(mutex);
        ++started;
        ready.notify_all();
        overlapped[index] = ready.wait_for(lock, std::chrono::seconds(2),
                                           [&] { return started == 2; });
    });
    EXPECT_TRUE(overlapped[0]);
    EXPECT_TRUE(overlapped[1]);
}

TEST(NspCatalog, IdentifiesBothPinnedContentLayouts) {
    for (const auto& spec : quickrop::update::kPackages) {
        SCOPED_TRACE(spec.version);
        const auto bytes = header_for(spec);
        ASSERT_FALSE(bytes.empty());
        std::string reason;
        const auto found = quickrop::update::identify_nsp(bytes, spec.file_size, reason);
        ASSERT_TRUE(found.has_value()) << reason;
        EXPECT_EQ(quickrop::update::kPackages[*found].version, spec.version);
    }
}

TEST(NspCatalog, RecognizesAvailableOfficialHeaders) {
    const char* first = std::getenv("QUICKROP_TEST_NSP_11812");
    const char* second = std::getenv("QUICKROP_TEST_NSP_12662");
    if (!first || !second) GTEST_SKIP() << "Pass both official NSP paths to check real headers.";
    for (const char* path : {first, second}) {
        SCOPED_TRACE(path);
        std::error_code file_error;
        const auto size = std::filesystem::file_size(path, file_error);
        ASSERT_FALSE(file_error) << file_error.message();
        std::ifstream input(path, std::ios::binary);
        ASSERT_TRUE(input.good());
        std::array<uint8_t, quickrop::update::kPfs0MetadataMax> header{};
        input.read(reinterpret_cast<char*>(header.data()), header.size());
        const auto read_bytes = static_cast<size_t>(input.gcount());
        std::string reason;
        const auto index = quickrop::update::identify_nsp(
            {header.data(), read_bytes}, size, reason);
        ASSERT_TRUE(index.has_value()) << reason;
        EXPECT_EQ(quickrop::update::kPackages[*index].file_size, size);
    }
}

TEST(NspCatalog, RejectsMalformedOrChangedMetadata) {
    const auto& spec = quickrop::update::kPackages.front();
    const auto original = header_for(spec);
    ASSERT_FALSE(original.empty());
    std::string reason;
    EXPECT_FALSE(quickrop::update::identify_nsp(original, spec.file_size - 1, reason));
    EXPECT_FALSE(reason.empty());
    auto modified = original;
    modified[0] = 'X';
    EXPECT_FALSE(quickrop::update::identify_nsp(modified, spec.file_size, reason));
    modified = original;
    put32(modified, 4, 1024);
    EXPECT_FALSE(quickrop::update::identify_nsp(modified, spec.file_size, reason));
    modified = original;
    modified[16] ^= 1;
    EXPECT_FALSE(quickrop::update::identify_nsp(modified, spec.file_size, reason));
    modified = original;
    modified[16 + 7 * 24] = 'X';
    EXPECT_FALSE(quickrop::update::identify_nsp(modified, spec.file_size, reason));
    modified = original;
    modified.resize(50);
    EXPECT_FALSE(quickrop::update::identify_nsp(modified, spec.file_size, reason));
    modified = original;
    put64(modified, 16, 0);
    EXPECT_FALSE(quickrop::update::identify_nsp(modified, spec.file_size, reason));
    EXPECT_NE(reason.find("overlapping"), std::string::npos);
    modified = original;
    put64(modified, 24, std::numeric_limits<uint64_t>::max());
    EXPECT_FALSE(quickrop::update::identify_nsp(modified, spec.file_size, reason));
    modified = original;
    put32(modified, 8, 4097);
    EXPECT_FALSE(quickrop::update::identify_nsp(modified, spec.file_size, reason));
}
