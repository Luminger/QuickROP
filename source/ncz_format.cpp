#include "ncz_format.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <limits>
#include <utility>

namespace quickrop::update {
namespace {

std::uint32_t read32(const std::uint8_t* bytes) {
    std::uint32_t value = 0;
    for (size_t i = 0; i < 4; ++i) value |= std::uint32_t(bytes[i]) << (8 * i);
    return value;
}

std::uint64_t read64(const std::uint8_t* bytes) {
    std::uint64_t value = 0;
    for (size_t i = 0; i < 8; ++i) value |= std::uint64_t(bytes[i]) << (8 * i);
    return value;
}

std::int64_t signed64(const std::uint8_t* bytes) {
    return std::bit_cast<std::int64_t>(read64(bytes));
}

bool read_entry(const NczReadAt& read, std::uint64_t entry_offset, std::uint64_t stored_size,
                std::uint64_t relative, std::span<std::uint8_t> bytes) {
    if (relative > stored_size || bytes.size() > stored_size - relative) return false;
    return read(entry_offset + relative, bytes);
}

std::optional<NczCrypto> parse_crypto(std::int64_t value) {
    switch (value) {
        case static_cast<std::int64_t>(NczCrypto::None): return NczCrypto::None;
        case static_cast<std::int64_t>(NczCrypto::Ctr): return NczCrypto::Ctr;
        case static_cast<std::int64_t>(NczCrypto::Bktr): return NczCrypto::Bktr;
        default: return std::nullopt;
    }
}

bool parse_sections(std::span<const std::uint8_t> bytes, std::uint64_t nca_size,
                    NczHeader& header, std::string& error) {
    std::uint64_t next_offset = kNczPreambleSize;
    for (size_t i = 0; i < bytes.size() / 64; ++i) {
        const std::uint8_t* section = bytes.data() + i * 64;
        const std::int64_t raw_offset = signed64(section);
        const std::int64_t raw_size = signed64(section + 8);
        if (raw_offset < 0 || raw_size <= 0) {
            error = "NCZ section has an invalid range";
            return false;
        }
        const std::uint64_t offset = static_cast<std::uint64_t>(raw_offset);
        const std::uint64_t size = static_cast<std::uint64_t>(raw_size);
        if (offset > nca_size || size > nca_size - offset) {
            error = "NCZ section exceeds the NCA size";
            return false;
        }
        if (i != 0 && offset != next_offset) {
            error = "NCZ sections are not contiguous";
            return false;
        }
        const auto crypto = parse_crypto(signed64(section + 16));
        if (!crypto) {
            error = "NCZ section uses an unsupported crypto type";
            return false;
        }
        if (*crypto != NczCrypto::None && (offset & 0xf) != 0) {
            error = "NCZ CTR section is not 16-byte aligned";
            return false;
        }
        if (i == 0 && offset > kNczPreambleSize) {
            header.spans.push_back({kNczPreambleSize, offset - kNczPreambleSize});
        }
        next_offset = offset + size;
        const std::uint64_t start = std::max(offset, kNczPreambleSize);
        if (start >= next_offset) continue;
        NczSpan span;
        span.offset = start;
        span.size = next_offset - start;
        span.crypto = *crypto;
        std::memcpy(span.key.data(), section + 32, span.key.size());
        std::memcpy(span.counter.data(), section + 48, span.counter.size());
        header.spans.push_back(span);
    }
    if (next_offset != nca_size || header.spans.empty() ||
        header.spans.front().offset != kNczPreambleSize) {
        error = "NCZ sections do not cover the NCA payload";
        return false;
    }
    header.output_size = nca_size;
    return true;
}

bool parse_block_sizes(std::span<const std::uint8_t> bytes, std::uint64_t payload_size,
                       std::uint64_t data_offset, std::uint64_t stored_size,
                       std::uint64_t entry_offset, NczHeader& header, std::string& error) {
    const std::uint8_t version = bytes[8];
    const std::uint8_t type = bytes[9];
    const std::uint8_t exponent = bytes[11];
    const auto count = std::bit_cast<std::int32_t>(read32(bytes.data() + 12));
    if (version == 0 || version > 2) {
        error = "NCZ block header version is not supported";
        return false;
    }
    if (type != 1) {
        error = "NCZ block compression type is not supported";
        return false;
    }
    if (exponent < kNczMinBlockExponent || exponent > kNczMaxBlockExponent) {
        error = "NCZ block size exponent is out of range";
        return false;
    }
    if (read64(bytes.data() + 16) != payload_size) {
        error = "NCZ decompressed size does not match the NCA size";
        return false;
    }
    const std::uint64_t block_size = std::uint64_t{1} << exponent;
    const std::uint64_t expected_count =
        payload_size / block_size + (payload_size % block_size != 0 ? 1 : 0);
    if (count <= 0 || static_cast<std::uint64_t>(count) != expected_count) {
        error = "NCZ block count does not match the decompressed size";
        return false;
    }
    const std::uint64_t list_size = static_cast<std::uint64_t>(count) * 4;
    if (data_offset > stored_size || list_size > stored_size - data_offset ||
        bytes.size() != 24 + list_size) {
        error = "NCZ block size list is truncated";
        return false;
    }
    NczBlockHeader block;
    block.version = version;
    block.type = type;
    block.block_size_exponent = exponent;
    block.decompressed_size = payload_size;
    block.compressed_sizes.resize(static_cast<std::size_t>(count));
    std::uint64_t remaining = stored_size - data_offset - list_size;
    for (size_t i = 0; i < block.compressed_sizes.size(); ++i) {
        const std::uint32_t stored = read32(bytes.data() + 24 + i * 4);
        const auto target = ncz_block_output_size(block, static_cast<std::uint32_t>(i));
        if (stored == 0 || stored > target || stored > remaining) {
            error = "NCZ block size exceeds its output or the entry size";
            return false;
        }
        block.compressed_sizes[i] = stored;
        remaining -= stored;
    }
    if (remaining != 0) {
        error = "NCZ block sizes do not add up to the entry size";
        return false;
    }
    block.blocks_offset = entry_offset + data_offset + list_size;
    header.stream_offset = block.blocks_offset;
    header.block = std::move(block);
    return true;
}

bool parse_payload(const NczReadAt& read, std::uint64_t entry_offset,
                   std::uint64_t stored_size, std::uint64_t payload_size,
                   std::uint64_t header_end, NczHeader& header, std::string& error) {
    std::array<std::uint8_t, 24> block_bytes{};
    if (read_entry(read, entry_offset, stored_size, header_end,
                   std::span(block_bytes).first(8)) &&
        std::memcmp(block_bytes.data(), "NCZBLOCK", 8) == 0) {
        if (!read_entry(read, entry_offset, stored_size, header_end, block_bytes)) {
            error = "NCZ block header is truncated";
            return false;
        }
        const auto count = std::bit_cast<std::int32_t>(read32(block_bytes.data() + 12));
        const auto exponent = block_bytes[11];
        if (count <= 0 || exponent < kNczMinBlockExponent ||
            exponent > kNczMaxBlockExponent) {
            error = "NCZ block count or exponent is out of range";
            return false;
        }
        const std::uint64_t block_size = std::uint64_t{1} << exponent;
        const std::uint64_t expected_count =
            payload_size / block_size + (payload_size % block_size != 0 ? 1 : 0);
        if (static_cast<std::uint64_t>(count) != expected_count) {
            error = "NCZ block count does not match the decompressed size";
            return false;
        }
        const std::uint64_t list_size = static_cast<std::uint64_t>(count) * 4;
        if (header_end + 24 > stored_size || list_size > stored_size - header_end - 24) {
            error = "NCZ block size list is truncated";
            return false;
        }
        std::vector<std::uint8_t> bytes(24 + static_cast<size_t>(list_size));
        if (!read_entry(read, entry_offset, stored_size, header_end, bytes)) {
            error = "could not read the NCZ block size list";
            return false;
        }
        return parse_block_sizes(bytes, payload_size, header_end + 24, stored_size,
                                 entry_offset, header, error);
    }
    if (header_end > stored_size || stored_size - header_end < 4) {
        error = "NCZ zstd stream is missing";
        return false;
    }
    header.stream_offset = entry_offset + header_end;
    return true;
}

} // namespace

std::uint64_t ncz_block_output_size(const NczBlockHeader& block, std::uint32_t index) {
    const std::uint64_t size = std::uint64_t{1} << block.block_size_exponent;
    if (index + 1 != block.compressed_sizes.size()) return size;
    const std::uint64_t remainder = block.decompressed_size % size;
    return remainder == 0 ? size : remainder;
}

bool parse_ncz_header(const NczReadAt& read, std::uint64_t entry_offset,
                      std::uint64_t stored_size, std::uint64_t expected_size,
                      NczHeader& header, std::string& error) {
    header = {};
    error.clear();
    if (!read || expected_size <= kNczPreambleSize || stored_size < kNczMinStoredSize ||
        stored_size > std::numeric_limits<std::uint64_t>::max() - entry_offset) {
        error = "NCZ entry has an invalid size or offset";
        return false;
    }
    std::array<std::uint8_t, 16> section_header{};
    if (!read_entry(read, entry_offset, stored_size, kNczPreambleSize, section_header)) {
        error = "could not read the NCZ section header";
        return false;
    }
    if (std::memcmp(section_header.data(), "NCZSECTN", 8) != 0) {
        error = "NCZ entry has no NCZSECTN header";
        return false;
    }
    const auto signed_count = signed64(section_header.data() + 8);
    if (signed_count <= 0 || static_cast<std::uint64_t>(signed_count) > kNczSectionCountMax) {
        error = "NCZ section count is invalid";
        return false;
    }
    const size_t count = static_cast<size_t>(signed_count);
    const std::uint64_t section_start = kNczPreambleSize + 16;
    const std::uint64_t table_size = count * 64;
    std::vector<std::uint8_t> sections(static_cast<size_t>(table_size));
    if (!read_entry(read, entry_offset, stored_size, section_start, sections)) {
        error = "NCZ section table is truncated";
        return false;
    }
    NczHeader parsed;
    if (!parse_sections(sections, expected_size, parsed, error)) return false;
    const std::uint64_t header_end = section_start + table_size;
    if (!parse_payload(read, entry_offset, stored_size, expected_size - kNczPreambleSize,
                       header_end, parsed, error)) return false;
    header = std::move(parsed);
    return true;
}

} // namespace quickrop::update
