#pragma once

#include "ncz_format.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace quickrop::update {

struct EntrySpec {
    std::string_view id;      // 32 lowercase hex characters
    std::uint64_t size;       // NCA size sent to NIM
    std::string_view sha256;  // 64 lowercase hex characters
};

struct ExtentSpec {
    std::uint64_t size;
    std::string_view sha256;
};

struct PackageSpec {
    std::string_view version;
    std::uint32_t application_version;
    std::uint32_t required_system;
    std::uint64_t total_size;
    std::array<EntrySpec, 5> content;  // [0] is the cnmt NCA; its digest is the meta digest
    ExtentSpec ticket;
    ExtentSpec certificate;
};

inline constexpr std::string_view kRightsId = "0100d710046948000000000000000004";

// The official update NCAs are pinned by content: the content ID is the first
// 16 bytes of the NCA's SHA-256, and the full digest fixes the exact bytes.
// Container offsets and layout are read from whatever NSP or NSZ holds them.
inline constexpr std::array<PackageSpec, 2> kPackages{{
    {
        "1.18.12", 0x00360000, 0x34210000, 773240320,
        {{{"743eae5e21b894266a33c52c0f67f91e", 16384,
           "743eae5e21b894266a33c52c0f67f91ecf9c4532b862663ac3045a2d5f4c6da8"},
          {"f241eb83efa0049a5d49330bed9429a2", 771318272,
           "f241eb83efa0049a5d49330bed9429a226e162bed1fb9346029fd1db99338a26"},
          {"c6180527786049edb161e045a721d735", 1610752,
           "c6180527786049edb161e045a721d735fa141b7982dfc2ff589dbf9eb187dd1d"},
          {"05800dcbd822f81ec32ed64853040672", 128512,
           "05800dcbd822f81ec32ed64853040672cc611e79d50926d2191cdcf39690d41e"},
          {"ee740efee810b3370e56e98661e7759f", 166400,
           "ee740efee810b3370e56e98661e7759f15b63d5adf50781e62b7c4ce71c97bb8"}}},
        {704, "11f68595db85fb24434f76396c9a869ffa0ddfc052f4bb2e8ab6c0e2428af4ca"},
        {1792, "06c7dab4888ba1883dbc45ebdf5ca6ac5bc24e5c789000c4350810b7c19e1aa4"},
    },
    {
        "1.26.62", 0x00a40000, 0x5c010000, 1442084352,
        {{{"1e5ac71cedf024b532df1d5840733722", 40448,
           "1e5ac71cedf024b532df1d5840733722340256dc36b445b2b6eedc344a8cb5a4"},
          {"4e12df40c6b91386e52277c016b145bd", 1440123392,
           "4e12df40c6b91386e52277c016b145bdf86fbdbf95fe1eb67789dfe7086032eb"},
          {"4e2d9c3699058edf9a46c0314d604604", 1500160,
           "4e2d9c3699058edf9a46c0314d604604f0e15769feab177ecdd8e6783ae7d5c5"},
          {"24258658fcf5bd81d673f8ed3933a6b6", 251392,
           "24258658fcf5bd81d673f8ed3933a6b67404740cdf16f23ea164fbec5b5cdf93"},
          {"aabb28e28e03b5b8965f368c332831b1", 168960,
           "aabb28e28e03b5b8965f368c332831b1b9bafd14b91eb22911385cefc356516b"}}},
        {704, "11f68595db85fb24434f76396c9a869ffa0ddfc052f4bb2e8ab6c0e2428af4ca"},
        {1792, "06c7dab4888ba1883dbc45ebdf5ca6ac5bc24e5c789000c4350810b7c19e1aa4"},
    },
}};

inline constexpr bool is_lower_hex(std::string_view text) {
    for (const char ch : text) {
        if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'))) return false;
    }
    return true;
}

constexpr bool valid_spec(const PackageSpec& spec) {
    std::uint64_t total = 0;
    for (const auto& entry : spec.content) {
        if (entry.id.size() != 32 || !is_lower_hex(entry.id) || entry.size == 0) return false;
        if (entry.sha256.size() != 64 || !is_lower_hex(entry.sha256)) return false;
        if (entry.sha256.substr(0, 32) != entry.id) return false;
        total += entry.size;
    }
    if (total != spec.total_size) return false;
    if (spec.ticket.size == 0 || spec.ticket.sha256.size() != 64 ||
        !is_lower_hex(spec.ticket.sha256)) return false;
    if (spec.certificate.size == 0 || spec.certificate.sha256.size() != 64 ||
        !is_lower_hex(spec.certificate.sha256)) return false;
    return true;
}

static_assert(valid_spec(kPackages[0]));
static_assert(valid_spec(kPackages[1]));

enum class EntryKind : std::uint8_t { Nca, Ncz };

struct EntryLocation {
    EntryKind kind = EntryKind::Nca;
    std::uint64_t offset = 0;       // absolute offset in the container file
    std::uint64_t stored_size = 0;  // bytes the entry occupies in the container
};

struct PackageLocation {
    std::array<EntryLocation, 5> content{};
    EntryLocation ticket{};
    EntryLocation certificate{};

    bool compressed() const {
        for (const auto& entry : content) {
            if (entry.kind == EntryKind::Ncz) return true;
        }
        return false;
    }
};

struct NspMatch {
    std::size_t profile = 0;
    PackageLocation location{};
};

struct NspInspection {
    std::vector<NspMatch> matches;
    std::string reason;   // why no profile matched; empty when matches is not empty
    std::string summary;  // bounded printable description of the container entries
};

std::string content_entry_name(const EntrySpec& entry, bool meta, EntryKind kind);
std::string ticket_entry_name();
std::string certificate_entry_name();

inline constexpr std::size_t kPfs0EntryMax = 64;
inline constexpr std::size_t kPfs0StringTableMax = 8192;
inline constexpr std::size_t kPfs0MetadataMax =
    16 + kPfs0EntryMax * 24 + kPfs0StringTableMax;

bool has_update_container_extension(std::string_view filename);
std::vector<std::string> candidate_names(const std::vector<std::string>& names);
std::string printable_log_text(std::string_view input);
void run_update_checks(const std::function<void(size_t index)>& check);
NspInspection identify_nsp(std::span<const std::uint8_t> header, std::uint64_t file_size);

// Orders candidates so containers whose required entries are all plain NCAs are
// tried before containers that need NCZ decoding; equal ranks keep their order.
template <typename Candidate, typename LocationOf>
void prefer_uncompressed(std::vector<Candidate>& candidates, LocationOf location_of) {
    std::stable_sort(candidates.begin(), candidates.end(),
                     [&](const Candidate& left, const Candidate& right) {
                         return !location_of(left).compressed() &&
                                location_of(right).compressed();
                     });
}

} // namespace quickrop::update
