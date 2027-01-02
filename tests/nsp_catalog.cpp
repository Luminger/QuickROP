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
#include <type_traits>
#include <vector>

namespace {

using quickrop::update::EntryKind;
using quickrop::update::PackageSpec;

void put32(std::vector<uint8_t>& bytes, size_t offset, uint32_t value) {
    for (size_t i = 0; i < 4; ++i) bytes[offset + i] = static_cast<uint8_t>(value >> (8 * i));
}

void put64(std::vector<uint8_t>& bytes, size_t offset, uint64_t value) {
    for (size_t i = 0; i < 8; ++i) bytes[offset + i] = static_cast<uint8_t>(value >> (8 * i));
}

struct PfsEntry {
    std::string name;
    std::uint64_t relative = 0;
    std::uint64_t size = 0;
};

struct BuiltPfs {
    std::vector<uint8_t> header;
    std::uint64_t data_start = 0;
    std::uint64_t file_size = 0;
    std::vector<PfsEntry> entries;
};

BuiltPfs build_pfs0(std::vector<PfsEntry> entries, std::uint64_t extra_bytes = 0) {
    const size_t count = entries.size();
    const size_t names_start = 16 + count * 24;
    std::vector<uint32_t> name_offsets;
    size_t strings_size = 0;
    for (const auto& entry : entries) {
        name_offsets.push_back(static_cast<uint32_t>(strings_size));
        strings_size += entry.name.size() + 1;
    }
    const std::uint64_t data_start = names_start + strings_size;
    BuiltPfs built;
    built.data_start = data_start;
    built.entries = std::move(entries);
    built.header.assign(static_cast<size_t>(data_start), 0);
    std::memcpy(built.header.data(), "PFS0", 4);
    put32(built.header, 4, static_cast<uint32_t>(count));
    put32(built.header, 8, static_cast<uint32_t>(strings_size));
    size_t string_cursor = names_start;
    std::uint64_t max_end = data_start;
    for (size_t i = 0; i < built.entries.size(); ++i) {
        const PfsEntry& entry = built.entries[i];
        put64(built.header, 16 + i * 24, entry.relative);
        put64(built.header, 24 + i * 24, entry.size);
        put32(built.header, 32 + i * 24, name_offsets[i]);
        std::memcpy(built.header.data() + string_cursor, entry.name.c_str(),
                    entry.name.size() + 1);
        string_cursor += entry.name.size() + 1;
        max_end = std::max(max_end, data_start + entry.relative + entry.size);
    }
    built.file_size = max_end + extra_bytes;
    return built;
}

std::vector<PfsEntry> layout_for(const PackageSpec& spec,
                                 const std::vector<bool>& compressed = {}) {
    std::vector<PfsEntry> entries;
    std::uint64_t relative = 0;
    for (size_t i = 0; i < spec.content.size(); ++i) {
        const bool use_ncz = !compressed.empty() && compressed[i];
        const EntryKind kind = use_ncz ? EntryKind::Ncz : EntryKind::Nca;
        const std::uint64_t size = use_ncz ? quickrop::update::kNczMinStoredSize + 16 * i
                                           : spec.content[i].size;
        entries.push_back({quickrop::update::content_entry_name(spec.content[i], i == 0, kind),
                           relative, size});
        relative += size;
    }
    entries.push_back({quickrop::update::ticket_entry_name(), relative, spec.ticket.size});
    relative += spec.ticket.size;
    entries.push_back({quickrop::update::certificate_entry_name(), relative,
                       spec.certificate.size});
    return entries;
}

quickrop::update::NspInspection inspect(const BuiltPfs& built) {
    return quickrop::update::identify_nsp({built.header.data(), built.header.size()},
                                          built.file_size);
}

} // namespace

TEST(NspCatalog, ProfilesExposeTextAsValues) {
    static_assert(std::is_same_v<decltype(quickrop::update::kPackages.front().version),
                                 std::string_view>);
    static_assert(std::is_same_v<decltype(quickrop::update::kPackages.front().content[0].id),
                                 std::string_view>);
    static_assert(std::is_same_v<decltype(quickrop::update::kPackages.front().content[0].sha256),
                                 std::string_view>);
}

TEST(NspCatalog, PinsOfficialMetaDigests) {
    constexpr std::array<std::string_view, 2> expected{
        "743eae5e21b894266a33c52c0f67f91ecf9c4532b862663ac3045a2d5f4c6da8",
        "1e5ac71cedf024b532df1d5840733722340256dc36b445b2b6eedc344a8cb5a4",
    };
    for (size_t i = 0; i < expected.size(); ++i) {
        const auto digest = quickrop::update::kPackages[i].content[0].sha256;
        EXPECT_EQ(digest, expected[i]);
        EXPECT_EQ(digest.size(), size_t{64});
        EXPECT_EQ(digest.substr(0, 32), quickrop::update::kPackages[i].content[0].id);
    }
}

TEST(NspCatalog, RecognizesMixedCaseExtensions) {
    EXPECT_TRUE(quickrop::update::has_update_container_extension("renamed.NSP"));
    EXPECT_TRUE(quickrop::update::has_update_container_extension("renamed.NsP"));
    EXPECT_TRUE(quickrop::update::has_update_container_extension("renamed.NSZ"));
    EXPECT_TRUE(quickrop::update::has_update_container_extension("renamed.nsz"));
    EXPECT_FALSE(quickrop::update::has_update_container_extension("renamed.nsp.zip"));
    EXPECT_FALSE(quickrop::update::has_update_container_extension("nsp"));
}

TEST(NspCatalog, SortsAndFiltersCandidateNames) {
    const std::vector<std::string> names{"pack.zip", "z.NsP", "a.nsp", "notes.txt", "B.NSP",
                                         "c.NSZ"};
    EXPECT_EQ(quickrop::update::candidate_names(names),
              (std::vector<std::string>{"a.nsp", "B.NSP", "c.NSZ", "z.NsP"}));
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
    for (size_t index = 0; index < quickrop::update::kPackages.size(); ++index) {
        const auto& spec = quickrop::update::kPackages[index];
        SCOPED_TRACE(spec.version);
        const BuiltPfs built = build_pfs0(layout_for(spec));
        const auto inspection = inspect(built);
        ASSERT_EQ(inspection.matches.size(), size_t{1}) << inspection.reason;
        const auto& match = inspection.matches.front();
        EXPECT_EQ(match.profile, index);
        EXPECT_FALSE(match.location.compressed());
        for (size_t i = 0; i < spec.content.size(); ++i) {
            EXPECT_EQ(match.location.content[i].kind, EntryKind::Nca);
            EXPECT_EQ(match.location.content[i].stored_size, spec.content[i].size);
            EXPECT_EQ(match.location.content[i].offset,
                      built.data_start + built.entries[i].relative);
        }
        EXPECT_EQ(match.location.ticket.stored_size, spec.ticket.size);
        EXPECT_EQ(match.location.certificate.stored_size, spec.certificate.size);
    }
}

TEST(NspCatalog, IdentifiesCompressedAndMixedLayouts) {
    for (const auto& spec : quickrop::update::kPackages) {
        SCOPED_TRACE(spec.version);
        const std::vector<bool> all_compressed(spec.content.size(), true);
        const auto all_ncz = inspect(build_pfs0(layout_for(spec, all_compressed)));
        ASSERT_EQ(all_ncz.matches.size(), size_t{1}) << all_ncz.reason;
        EXPECT_TRUE(all_ncz.matches.front().location.compressed());
        for (size_t i = 0; i < spec.content.size(); ++i) {
            EXPECT_EQ(all_ncz.matches.front().location.content[i].kind, EntryKind::Ncz);
            EXPECT_EQ(all_ncz.matches.front().location.content[i].stored_size,
                      quickrop::update::kNczMinStoredSize + 16 * i);
        }

        std::vector<bool> mixed(spec.content.size(), false);
        mixed[1] = true;
        const auto mixed_inspection = inspect(build_pfs0(layout_for(spec, mixed)));
        ASSERT_EQ(mixed_inspection.matches.size(), size_t{1}) << mixed_inspection.reason;
        EXPECT_TRUE(mixed_inspection.matches.front().location.compressed());
        EXPECT_EQ(mixed_inspection.matches.front().location.content[0].kind, EntryKind::Nca);
        EXPECT_EQ(mixed_inspection.matches.front().location.content[1].kind, EntryKind::Ncz);

        const auto plain = inspect(build_pfs0(layout_for(spec)));
        ASSERT_EQ(plain.matches.size(), size_t{1});
        EXPECT_FALSE(plain.matches.front().location.compressed());
    }
}

TEST(NspCatalog, IgnoresEntryOrderExtraEntriesAndContainerSize) {
    for (const auto& spec : quickrop::update::kPackages) {
        SCOPED_TRACE(spec.version);
        auto entries = layout_for(spec);
        entries.insert(entries.begin(), {".cnmt.xml", entries.back().relative, 1234});
        std::uint64_t cursor = 0;
        for (auto& entry : entries) {
            entry.relative = cursor;
            cursor += entry.size;
        }
        entries.push_back({"notes.txt", cursor, 17});
        std::reverse(entries.begin(), entries.end());
        const BuiltPfs built = build_pfs0(entries, 999999);
        const auto inspection = inspect(built);
        ASSERT_EQ(inspection.matches.size(), size_t{1}) << inspection.reason;
        const auto& location = inspection.matches.front().location;
        EXPECT_FALSE(location.compressed());
        for (size_t i = 0; i < spec.content.size(); ++i) {
            const std::string name =
                quickrop::update::content_entry_name(spec.content[i], i == 0, EntryKind::Nca);
            const auto entry = std::find_if(built.entries.begin(), built.entries.end(),
                                            [&](const PfsEntry& item) {
                                                return item.name == name;
                                            });
            ASSERT_NE(entry, built.entries.end());
            EXPECT_EQ(location.content[i].offset, built.data_start + entry->relative);
        }
    }
}

TEST(NspCatalog, IdentifiesBothProfilesInOneContainer) {
    std::vector<PfsEntry> entries = layout_for(quickrop::update::kPackages[0]);
    const std::vector<PfsEntry> second = layout_for(quickrop::update::kPackages[1]);
    for (std::size_t i = 0; i < quickrop::update::kPackages[1].content.size(); ++i) {
        entries.push_back(second[i]);
    }
    std::uint64_t cursor = 0;
    for (auto& entry : entries) {
        entry.relative = cursor;
        cursor += entry.size;
    }
    const auto inspection = inspect(build_pfs0(entries));
    ASSERT_EQ(inspection.matches.size(), size_t{2}) << inspection.reason;
    EXPECT_EQ(inspection.matches[0].profile, size_t{0});
    EXPECT_EQ(inspection.matches[1].profile, size_t{1});
}

TEST(NspCatalog, RejectsAmbiguousPlainAndCompressedEntries) {
    const auto& spec = quickrop::update::kPackages[0];
    auto entries = layout_for(spec);
    const std::string compressed = quickrop::update::content_entry_name(
        spec.content[0], true, EntryKind::Ncz);
    entries.push_back({compressed, entries.back().relative + entries.back().size, 16448});
    const auto inspection = inspect(build_pfs0(entries));
    EXPECT_TRUE(inspection.matches.empty());
    EXPECT_NE(inspection.reason.find("has both"), std::string::npos);
}

TEST(NspCatalog, RejectsMissingAndMismatchedEntries) {
    const auto& spec = quickrop::update::kPackages[0];
    const auto missing_content = [&] {
        auto entries = layout_for(spec);
        entries.erase(entries.begin());
        return inspect(build_pfs0(entries));
    }();
    EXPECT_TRUE(missing_content.matches.empty());
    EXPECT_NE(missing_content.reason.find("missing"), std::string::npos);

    const auto wrong_size = [&] {
        auto entries = layout_for(spec);
        entries[1].size -= 1;
        return inspect(build_pfs0(entries));
    }();
    EXPECT_TRUE(wrong_size.matches.empty());
    EXPECT_NE(wrong_size.reason.find("instead of"), std::string::npos);

    const auto missing_ticket = [&] {
        auto entries = layout_for(spec);
        entries.erase(entries.end() - 2);
        return inspect(build_pfs0(entries));
    }();
    EXPECT_TRUE(missing_ticket.matches.empty());
    EXPECT_NE(missing_ticket.reason.find(".tik"), std::string::npos);

    const auto missing_certificate = [&] {
        auto entries = layout_for(spec);
        entries.pop_back();
        return inspect(build_pfs0(entries));
    }();
    EXPECT_TRUE(missing_certificate.matches.empty());
    EXPECT_NE(missing_certificate.reason.find(".cert"), std::string::npos);

    const auto small_ncz = [&] {
        std::vector<bool> compressed(spec.content.size(), true);
        auto entries = layout_for(spec, compressed);
        entries[0].size = quickrop::update::kNczMinStoredSize - 1;
        return inspect(build_pfs0(entries));
    }();
    EXPECT_TRUE(small_ncz.matches.empty());
    EXPECT_NE(small_ncz.reason.find("too small"), std::string::npos);
}

TEST(NspCatalog, RejectsMalformedMetadata) {
    const auto& spec = quickrop::update::kPackages.front();
    const BuiltPfs built = build_pfs0(layout_for(spec));
    ASSERT_FALSE(built.header.empty());
    const auto check = [&](const std::vector<uint8_t>& header, std::uint64_t file_size) {
        return quickrop::update::identify_nsp({header.data(), header.size()}, file_size);
    };
    auto bad = built.header;
    bad[0] = 'X';
    EXPECT_TRUE(check(bad, built.file_size).matches.empty());
    bad = built.header;
    put32(bad, 4, static_cast<uint32_t>(quickrop::update::kPfs0EntryMax + 1));
    EXPECT_TRUE(check(bad, built.file_size).matches.empty());
    bad = built.header;
    bad[16] ^= 1;
    auto result = check(bad, built.file_size);
    EXPECT_TRUE(result.matches.empty());
    bad = built.header;
    put64(bad, 16 + 24, 0);
    result = check(bad, built.file_size);
    EXPECT_TRUE(result.matches.empty());
    EXPECT_NE(result.reason.find("overlapping"), std::string::npos);
    bad = built.header;
    put64(bad, 24, std::numeric_limits<uint64_t>::max());
    EXPECT_TRUE(check(bad, built.file_size).matches.empty());
    bad = built.header;
    put32(bad, 8, 4097);
    EXPECT_TRUE(check(bad, built.file_size).matches.empty());
    bad.assign(built.header.begin(), built.header.begin() + 8);
    EXPECT_TRUE(check(bad, built.file_size).matches.empty());
}

TEST(NspCatalog, OrdersUncompressedCandidatesFirst) {
    struct Candidate {
        int id = 0;
        quickrop::update::PackageLocation location;
    };
    auto make = [](int id, bool compressed) {
        Candidate candidate;
        candidate.id = id;
        candidate.location.content[0].kind = compressed ? EntryKind::Ncz : EntryKind::Nca;
        return candidate;
    };
    std::vector<Candidate> candidates{make(1, true), make(2, false), make(3, true),
                                      make(4, false)};
    quickrop::update::prefer_uncompressed(candidates, [](const Candidate& candidate)
                                                  -> const quickrop::update::PackageLocation& {
        return candidate.location;
    });
    ASSERT_EQ(candidates.size(), size_t{4});
    EXPECT_EQ(candidates[0].id, 2);
    EXPECT_EQ(candidates[1].id, 4);
    EXPECT_EQ(candidates[2].id, 1);
    EXPECT_EQ(candidates[3].id, 3);
}

TEST(NspCatalog, RecognizesAvailableOfficialHeaders) {
    const char* first = std::getenv("QUICKROP_TEST_NSP_11812");
    const char* second = std::getenv("QUICKROP_TEST_NSP_12662");
    if (!first || !second) GTEST_SKIP() << "Pass both official update paths to check headers.";
    const char* paths[2] = {first, second};
    for (size_t expected = 0; expected < 2; ++expected) {
        SCOPED_TRACE(paths[expected]);
        std::error_code file_error;
        const auto size = std::filesystem::file_size(paths[expected], file_error);
        ASSERT_FALSE(file_error) << file_error.message();
        std::ifstream input(paths[expected], std::ios::binary);
        ASSERT_TRUE(input.good());
        std::array<uint8_t, quickrop::update::kPfs0MetadataMax> header{};
        input.read(reinterpret_cast<char*>(header.data()), header.size());
        const auto read_bytes = static_cast<size_t>(input.gcount());
        const auto inspection = quickrop::update::identify_nsp(
            {header.data(), read_bytes}, size);
        ASSERT_EQ(inspection.matches.size(), size_t{1}) << inspection.reason;
        EXPECT_EQ(inspection.matches.front().profile, expected);
        EXPECT_FALSE(inspection.matches.front().location.compressed());
    }
}
