#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace quickrop::update {

inline constexpr std::uint64_t kNczPreambleSize = 0x4000;
// An NCZ entry holds the 0x4000 incompressible NCA prefix, then at least a
// section table (16 + 64 bytes).
inline constexpr std::uint64_t kNczMinStoredSize = kNczPreambleSize + 16 + 64;
inline constexpr std::size_t kNczSectionCountMax = 16384;
inline constexpr std::uint8_t kNczMinBlockExponent = 14;
inline constexpr std::uint8_t kNczMaxBlockExponent = 32;
inline constexpr int kNczWindowLogMax = 24;

enum class NczCrypto : std::uint32_t { None = 1, Xts = 2, Ctr = 3, Bktr = 4 };

struct NczSpan {
    std::uint64_t offset = 0;  // absolute NCA offset
    std::uint64_t size = 0;
    NczCrypto crypto = NczCrypto::None;
    std::array<std::uint8_t, 16> key{};
    std::array<std::uint8_t, 16> counter{};

    bool encrypted() const { return crypto == NczCrypto::Ctr || crypto == NczCrypto::Bktr; }
};

struct NczBlockHeader {
    std::uint8_t version = 0;
    std::uint8_t type = 0;
    std::uint8_t block_size_exponent = 0;
    std::uint64_t decompressed_size = 0;
    std::vector<std::uint32_t> compressed_sizes;
    std::uint64_t blocks_offset = 0;  // absolute file offset of the first block
};

struct NczHeader {
    std::vector<NczSpan> spans;      // tile [kNczPreambleSize, output_size)
    std::optional<NczBlockHeader> block;
    std::uint64_t stream_offset = 0; // absolute file offset of the solid zstd stream
    std::uint64_t output_size = 0;
};

// Reads exactly `out.size()` bytes at the file's absolute offset. False means
// the container ended before the requested bytes.
using NczReadAt = std::function<bool(std::uint64_t offset, std::span<std::uint8_t> out)>;

// Parses the NCZ header of the entry at `entry_offset` (stored_size bytes in
// the container). expected_size is the pinned NCA size on the wire.
bool parse_ncz_header(const NczReadAt& read, std::uint64_t entry_offset,
                      std::uint64_t stored_size, std::uint64_t expected_size,
                      NczHeader& header, std::string& error);

std::uint64_t ncz_block_output_size(const NczBlockHeader& block, std::uint32_t index);

} // namespace quickrop::update
