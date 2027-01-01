#pragma once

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

struct FileExtent {
    std::uint64_t offset = 0;
    std::uint64_t size = 0;
};

struct EntrySpec {
    std::string_view id;
    std::uint64_t offset;
    std::uint64_t size;
};

struct PackageSpec {
    std::string_view version;
    std::string_view expected_sha1;
    std::string_view meta_digest;
    std::uint32_t application_version;
    std::uint32_t required_system;
    std::uint64_t file_size;
    std::uint64_t total_size;
    FileExtent ticket;
    FileExtent certificate;
    std::array<EntrySpec, 5> content;
};

inline constexpr std::array<PackageSpec, 2> kPackages{{
    {
        "1.18.12",
        "f0e70b8942f8f41ac1bb1ff1c9b6d8556d12e30a",
        "743eae5e21b894266a33c52c0f67f91ecf9c4532b862663ac3045a2d5f4c6da8",
        0x00360000, 0x34210000, 773243280, 773240320,
        {773240784, 704}, {773241488, 1792},
        {{{"743eae5e21b894266a33c52c0f67f91e", 773224400, 16384},
          {"f241eb83efa0049a5d49330bed9429a2", 464, 771318272},
          {"c6180527786049edb161e045a721d735", 771318736, 1610752},
          {"05800dcbd822f81ec32ed64853040672", 772929488, 128512},
          {"ee740efee810b3370e56e98661e7759f", 773058000, 166400}}},
    },
    {
        "1.26.62",
        "3c36357acddbcdeab56f8c7d4a68489ce48eddff",
        "1e5ac71cedf024b532df1d5840733722340256dc36b445b2b6eedc344a8cb5a4",
        0x00a40000, 0x5c010000, 1442089036, 1442084352,
        {2320, 704}, {528, 1792},
        {{{"1e5ac71cedf024b532df1d5840733722", 3024, 40448},
          {"4e12df40c6b91386e52277c016b145bd", 296524, 1440123392},
          {"4e2d9c3699058edf9a46c0314d604604", 1440419916, 1500160},
          {"24258658fcf5bd81d673f8ed3933a6b6", 45132, 251392},
          {"aabb28e28e03b5b8965f368c332831b1", 1441920076, 168960}}},
    },
}};

inline constexpr size_t kPfs0MetadataMax = 16 + 32 * 24 + 4096;

bool has_nsp_extension(std::string_view filename);
std::vector<std::string> candidate_names(const std::vector<std::string>& names);
std::string printable_log_text(std::string_view input);
void run_update_checks(const std::function<void(size_t index)>& check);
std::optional<size_t> identify_nsp(std::span<const std::uint8_t> header,
                                   std::uint64_t file_size, std::string& reason);

} // namespace quickrop::update
