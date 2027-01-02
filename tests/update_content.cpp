#include "content_stream.hpp"
#include "ncz_format.hpp"
#include "nsp_catalog.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <tuple>
#include <vector>

#include <openssl/evp.h>
#include <unistd.h>
#include <zstd.h>

namespace {

using quickrop::update::ContentStream;
using quickrop::update::EntryKind;
using quickrop::update::EntryLocation;
using quickrop::update::NczBlockHeader;
using quickrop::update::NczCrypto;
using quickrop::update::NczHeader;
using quickrop::update::PackageSpec;
using Bytes = std::vector<std::uint8_t>;

void put32(Bytes& bytes, std::size_t offset, std::uint32_t value) {
    for (std::size_t i = 0; i < 4; ++i) bytes[offset + i] = static_cast<std::uint8_t>(value >> (8 * i));
}

void put64(Bytes& bytes, std::size_t offset, std::uint64_t value) {
    for (std::size_t i = 0; i < 8; ++i) bytes[offset + i] = static_cast<std::uint8_t>(value >> (8 * i));
}

void append64(Bytes& bytes, std::uint64_t value) {
    for (std::size_t i = 0; i < 8; ++i) bytes.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
}

void append32(Bytes& bytes, std::uint32_t value) {
    for (std::size_t i = 0; i < 4; ++i) bytes.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
}

std::array<std::uint8_t, 16> counter_for(std::uint64_t nca_offset,
                                         const std::array<std::uint8_t, 16>& stored) {
    std::array<std::uint8_t, 16> counter{};
    for (std::size_t i = 0; i < 8; ++i) counter[i] = stored[i];
    const std::uint64_t index = nca_offset >> 4;
    for (std::size_t i = 0; i < 8; ++i) {
        counter[8 + i] = static_cast<std::uint8_t>(index >> (56 - 8 * i));
    }
    return counter;
}

bool ctr_xor(const std::array<std::uint8_t, 16>& key, std::uint64_t nca_offset,
             const std::array<std::uint8_t, 16>& stored_counter, std::uint8_t* data,
             std::size_t size) {
    const auto counter = counter_for(nca_offset, stored_counter);
    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    if (!ctx) return false;
    bool ok = EVP_EncryptInit_ex(ctx, EVP_aes_128_ctr(), nullptr, key.data(), counter.data()) == 1 &&
              EVP_CIPHER_CTX_set_padding(ctx, 0) == 1;
    int produced = 0;
    if (ok) ok = EVP_EncryptUpdate(ctx, data, &produced, data, static_cast<int>(size)) == 1 &&
                 static_cast<std::size_t>(produced) == size;
    EVP_CIPHER_CTX_free(ctx);
    return ok;
}

class Sha256 {
public:
    Sha256() : ctx_(EVP_MD_CTX_new()) { EXPECT_NE(ctx_, nullptr); }
    ~Sha256() { if (ctx_) EVP_MD_CTX_free(ctx_); }
    Sha256(const Sha256&) = delete;
    Sha256& operator=(const Sha256&) = delete;

    bool init() { return EVP_DigestInit_ex(ctx_, EVP_sha256(), nullptr) == 1; }
    bool update(const std::uint8_t* data, std::size_t size) {
        return size == 0 || EVP_DigestUpdate(ctx_, data, size) == 1;
    }
    std::string hex() {
        std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
        unsigned int size = 0;
        if (EVP_DigestFinal_ex(ctx_, digest.data(), &size) != 1) return {};
        static constexpr char digits[] = "0123456789abcdef";
        std::string text;
        text.reserve(size * 2);
        for (unsigned int i = 0; i < size; ++i) {
            text.push_back(digits[digest[i] >> 4]);
            text.push_back(digits[digest[i] & 0x0f]);
        }
        return text;
    }

private:
    EVP_MD_CTX* ctx_;
};

class TempFile {
public:
    explicit TempFile(const Bytes& data) {
        static int counter = 0;
        const std::string name = "quickrop-update-content-" + std::to_string(::getpid()) +
                                 "-" + std::to_string(++counter) + ".bin";
        path_ = std::filesystem::temp_directory_path() / name;
        std::ofstream output(path_, std::ios::binary);
        output.write(reinterpret_cast<const char*>(data.data()),
                     static_cast<std::streamsize>(data.size()));
    }
    ~TempFile() {
        std::error_code error;
        std::filesystem::remove(path_, error);
    }
    TempFile(const TempFile&) = delete;
    TempFile& operator=(const TempFile&) = delete;

    std::string path() const { return path_.string(); }

private:
    std::filesystem::path path_;
};

std::string read_string(const char* name) {
    const char* value = std::getenv(name);
    return value ? value : std::string{};
}

struct SectionDef {
    std::uint64_t offset = 0;
    std::uint64_t size = 0;
    std::uint64_t crypto = 1;
    std::array<std::uint8_t, 16> key{};
    std::array<std::uint8_t, 16> counter{};
};

struct Fixture {
    Bytes nca;
    Bytes container;
    std::vector<SectionDef> sections;
};

SectionDef section(std::uint64_t offset, std::uint64_t size, std::uint64_t crypto,
                   std::uint8_t seed) {
    SectionDef def;
    def.offset = offset;
    def.size = size;
    def.crypto = crypto;
    for (std::size_t i = 0; i < 16; ++i) {
        def.key[i] = static_cast<std::uint8_t>(seed + i * 7);
        def.counter[i] = static_cast<std::uint8_t>(seed * 3 + i);
    }
    return def;
}

std::vector<SectionDef> default_sections() {
    return {
        section(0xC00, 0x7400, 3, 0x11),
        section(0x8000, 0x8000, 1, 0x22),
        section(0x10000, 0xB000, 4, 0x33),
        section(0x1B000, 0x8000, 3, 0x44),
    };
}

Bytes deterministic(std::size_t size, std::uint8_t seed) {
    Bytes bytes(size);
    for (std::size_t i = 0; i < size; ++i) {
        bytes[i] = static_cast<std::uint8_t>((seed + i * 37 + (i >> 8) * 11) & 0xff);
    }
    return bytes;
}

Bytes payload_bytes(std::size_t size) {
    Bytes bytes(size);
    std::uint64_t state = 0x9e3779b97f4a7c15ULL;
    for (std::size_t i = 0; i < size; ++i) {
        const std::size_t block = i / 0x4000;
        if (block % 3 == 2) {
            bytes[i] = 0x41;
        } else {
            state = state * 6364136223846793005ULL + 1442695040888963407ULL;
            bytes[i] = static_cast<std::uint8_t>(state >> 33);
        }
    }
    return bytes;
}

Fixture make_fixture(const std::vector<SectionDef>& sections, std::uint64_t nca_size,
                     bool block_mode, std::uint8_t exponent = 14) {
    Fixture fixture;
    fixture.sections = sections;
    fixture.nca.assign(static_cast<std::size_t>(nca_size), 0);
    const Bytes preamble = deterministic(quickrop::update::kNczPreambleSize, 0x5A);
    std::copy(preamble.begin(), preamble.end(), fixture.nca.begin());
    const std::size_t payload_size =
        static_cast<std::size_t>(nca_size - quickrop::update::kNczPreambleSize);
    Bytes payload = payload_bytes(payload_size);
    Bytes nca_payload = payload;
    if (!sections.empty() && sections.front().offset > quickrop::update::kNczPreambleSize) {
        const std::size_t gap = static_cast<std::size_t>(
            sections.front().offset - quickrop::update::kNczPreambleSize);
        std::memcpy(fixture.nca.data() + quickrop::update::kNczPreambleSize,
                    nca_payload.data(), gap);
    }
    for (const SectionDef& def : sections) {
        const std::uint64_t start = std::max(def.offset, quickrop::update::kNczPreambleSize);
        const std::uint64_t end = def.offset + def.size;
        if (end <= start) continue;
        const std::size_t relative = static_cast<std::size_t>(start -
                                                              quickrop::update::kNczPreambleSize);
        const std::size_t length = static_cast<std::size_t>(end - start);
        if (def.crypto == 3 || def.crypto == 4) {
            if (start % 16 != 0) continue;
            EXPECT_TRUE(ctr_xor(def.key, start, def.counter, nca_payload.data() + relative,
                                length));
        }
        std::memcpy(fixture.nca.data() + start, nca_payload.data() + relative, length);
    }

    Bytes container = preamble;
    const char magic[8] = {'N', 'C', 'Z', 'S', 'E', 'C', 'T', 'N'};
    container.insert(container.end(), magic, magic + 8);
    append64(container, sections.size());
    for (const SectionDef& def : sections) {
        append64(container, def.offset);
        append64(container, def.size);
        append64(container, def.crypto);
        append64(container, 0);
        container.insert(container.end(), def.key.begin(), def.key.end());
        container.insert(container.end(), def.counter.begin(), def.counter.end());
    }
    if (block_mode) {
        const std::size_t block_size = std::size_t{1} << exponent;
        std::vector<Bytes> blocks;
        std::vector<std::uint32_t> sizes;
        std::size_t cursor = 0;
        while (cursor < payload.size()) {
            const std::size_t take = std::min(block_size, payload.size() - cursor);
            Bytes compressed(ZSTD_compressBound(take));
            const std::size_t result = ZSTD_compress(compressed.data(), compressed.size(),
                                                     payload.data() + cursor, take, 3);
            EXPECT_FALSE(ZSTD_isError(result));
            if (result < take) {
                compressed.resize(result);
                blocks.push_back(std::move(compressed));
            } else {
                blocks.emplace_back(payload.begin() + static_cast<std::ptrdiff_t>(cursor),
                                    payload.begin() + static_cast<std::ptrdiff_t>(cursor + take));
            }
            sizes.push_back(static_cast<std::uint32_t>(blocks.back().size()));
            cursor += take;
        }
        const char block_magic[8] = {'N', 'C', 'Z', 'B', 'L', 'O', 'C', 'K'};
        container.insert(container.end(), block_magic, block_magic + 8);
        container.push_back(2);
        container.push_back(1);
        container.push_back(0);
        container.push_back(exponent);
        append32(container, static_cast<std::uint32_t>(blocks.size()));
        append64(container, payload.size());
        for (const std::uint32_t size : sizes) append32(container, size);
        for (const Bytes& block : blocks) {
            container.insert(container.end(), block.begin(), block.end());
        }
    } else {
        Bytes compressed(ZSTD_compressBound(payload.size()));
        const std::size_t result = ZSTD_compress(compressed.data(), compressed.size(),
                                                 payload.data(), payload.size(), 3);
        EXPECT_FALSE(ZSTD_isError(result));
        compressed.resize(result);
        container.insert(container.end(), compressed.begin(), compressed.end());
    }
    fixture.container = std::move(container);
    return fixture;
}

bool parse_memory(const Bytes& entry, std::uint64_t entry_offset, std::uint64_t expected_size,
                  NczHeader& header, std::string& error) {
    const auto reader = [&](std::uint64_t offset, std::span<std::uint8_t> out) {
        if (offset < entry_offset || offset - entry_offset > entry.size() ||
            out.size() > entry.size() - (offset - entry_offset)) return false;
        std::memcpy(out.data(), entry.data() + (offset - entry_offset), out.size());
        return true;
    };
    return quickrop::update::parse_ncz_header(reader, entry_offset, entry.size(), expected_size,
                                              header, error);
}

std::string read_stream(const std::string& path, const EntryLocation& location,
                        std::uint64_t nca_size, std::size_t chunk_size) {
    ContentStream stream;
    std::string error;
    if (!stream.open(path, location, nca_size, error)) return "OPEN:" + error;
    Sha256 hash;
    if (!hash.init()) return "HASH";
    Bytes buffer(chunk_size);
    std::uint64_t remaining = nca_size;
    while (remaining > 0) {
        const std::size_t take = static_cast<std::size_t>(
            std::min<std::uint64_t>(remaining, buffer.size()));
        if (!stream.read({buffer.data(), take})) return "READ:" + stream.error();
        if (!hash.update(buffer.data(), take)) return "HASH";
        remaining -= take;
    }
    if (!stream.finish(error)) return "FINISH:" + error;
    return hash.hex();
}

std::string sha256_of(const Bytes& bytes) {
    Sha256 hash;
    if (!hash.init() || !hash.update(bytes.data(), bytes.size())) return {};
    return hash.hex();
}

std::string sample_hex(const std::string& text) {
    return text.substr(0, std::min<std::size_t>(text.size(), 80));
}

} // namespace

TEST(NczFormat, ParsesSolidAndBlockHeaders) {
    const auto sections = default_sections();
    const std::uint64_t nca_size = 0x23000;
    NczHeader header;
    std::string error;
    const Fixture solid = make_fixture(sections, nca_size, false);
    ASSERT_TRUE(parse_memory(solid.container, 0, nca_size, header, error))
        << sample_hex(error);
    EXPECT_EQ(header.output_size, nca_size);
    EXPECT_FALSE(header.block.has_value());
    ASSERT_EQ(header.spans.size(), size_t{4});
    EXPECT_EQ(header.spans[0].offset, quickrop::update::kNczPreambleSize);
    EXPECT_EQ(header.spans[0].size, std::uint64_t{0x4000});
    EXPECT_EQ(header.spans[0].crypto, NczCrypto::Ctr);
    EXPECT_TRUE(header.spans[0].encrypted());
    EXPECT_EQ(header.spans[1].crypto, NczCrypto::None);
    EXPECT_EQ(header.spans[2].crypto, NczCrypto::Bktr);
    EXPECT_EQ(header.stream_offset, std::uint64_t{0x4000 + 16 + 4 * 64});

    const Fixture blocked = make_fixture(sections, nca_size, true, 14);
    ASSERT_TRUE(parse_memory(blocked.container, 0, nca_size, header, error))
        << sample_hex(error);
    ASSERT_TRUE(header.block.has_value());
    const NczBlockHeader& block = *header.block;
    EXPECT_EQ(block.block_size_exponent, 14);
    EXPECT_EQ(block.decompressed_size, nca_size - quickrop::update::kNczPreambleSize);
    const std::uint64_t block_size = std::uint64_t{1} << 14;
    const std::uint64_t expected_blocks =
        block.decompressed_size / block_size + (block.decompressed_size % block_size != 0);
    EXPECT_EQ(block.compressed_sizes.size(), expected_blocks);
    EXPECT_EQ(quickrop::update::ncz_block_output_size(
                  block, static_cast<std::uint32_t>(block.compressed_sizes.size() - 1)),
              block.decompressed_size % block_size);
    bool found_raw = false;
    bool found_compressed = false;
    for (std::size_t i = 0; i < block.compressed_sizes.size(); ++i) {
        const auto output_size = quickrop::update::ncz_block_output_size(
            block, static_cast<std::uint32_t>(i));
        found_raw |= block.compressed_sizes[i] == output_size;
        found_compressed |= block.compressed_sizes[i] < output_size;
    }
    EXPECT_TRUE(found_raw);
    EXPECT_TRUE(found_compressed);
}

TEST(NczFormat, RejectsMalformedHeaders) {
    const auto sections = default_sections();
    const std::uint64_t nca_size = 0x23000;
    const Fixture solid = make_fixture(sections, nca_size, false);
    const Fixture blocked = make_fixture(sections, nca_size, true, 14);
    NczHeader header;
    std::string error;
    const auto rejected = [&](const Bytes& entry, std::uint64_t size) {
        error.clear();
        const bool ok = parse_memory(entry, 0, size, header, error);
        EXPECT_FALSE(ok);
        EXPECT_FALSE(error.empty());
        EXPECT_TRUE(header.spans.empty());
        EXPECT_FALSE(header.block.has_value());
    };

    Bytes bad = solid.container;
    bad[quickrop::update::kNczPreambleSize] = 'X';
    rejected(bad, nca_size);
    bad = solid.container;
    put64(bad, quickrop::update::kNczPreambleSize + 8, 0);
    rejected(bad, nca_size);
    bad = solid.container;
    put64(bad, quickrop::update::kNczPreambleSize + 8,
          quickrop::update::kNczSectionCountMax + 1);
    rejected(bad, nca_size);
    bad = solid.container;
    put64(bad, quickrop::update::kNczPreambleSize + 16, 0x24);
    rejected(bad, nca_size);
    bad = solid.container;
    put64(bad, quickrop::update::kNczPreambleSize + 24, 0);
    rejected(bad, nca_size);
    bad = solid.container;
    put64(bad, quickrop::update::kNczPreambleSize + 16, 0);
    put64(bad, quickrop::update::kNczPreambleSize + 24, 0x23fff);
    rejected(bad, nca_size);
    bad = solid.container;
    put64(bad, quickrop::update::kNczPreambleSize + 16 + 16, 2);
    rejected(bad, nca_size);
    bad = solid.container;
    put64(bad, quickrop::update::kNczPreambleSize + 16 + 16, 0);
    rejected(bad, nca_size);
    bad = solid.container;
    put64(bad, quickrop::update::kNczPreambleSize + 16 + 64, sections[1].offset + 1);
    rejected(bad, nca_size);
    bad = solid.container;
    put64(bad, quickrop::update::kNczPreambleSize + 16 + 3 * 64 + 8, sections[3].size - 1);
    rejected(bad, nca_size);
    rejected(Bytes(solid.container.begin(), solid.container.begin() + 0x4000 + 6), nca_size);

    const std::size_t header_end = 0x4000 + 16 + 4 * 64;
    bad = blocked.container;
    bad[header_end + 8] = 0;
    rejected(bad, nca_size);
    bad = blocked.container;
    bad[header_end + 8] = 3;
    rejected(bad, nca_size);
    bad = blocked.container;
    bad[header_end + 9] = 2;
    rejected(bad, nca_size);
    bad = blocked.container;
    bad[header_end + 11] = 13;
    rejected(bad, nca_size);
    bad = blocked.container;
    bad[header_end + 11] = 33;
    rejected(bad, nca_size);
    bad = blocked.container;
    put64(bad, header_end + 16, nca_size);
    rejected(bad, nca_size);
    bad = blocked.container;
    put32(bad, header_end + 12, 1);
    rejected(bad, nca_size);
    bad = blocked.container;
    bad.resize(bad.size() - 1);
    rejected(bad, nca_size);
    const Bytes truncated(blocked.container.begin(),
                          blocked.container.begin() +
                              static_cast<std::ptrdiff_t>(header_end + 2));
    rejected(truncated, nca_size);

    const auto unaligned = make_fixture({section(0x4008, 0x1000, 3, 1)}, 0x5008, false);
    ASSERT_FALSE(parse_memory(unaligned.container, 0, 0x5008, header, error));
    EXPECT_NE(error.find("aligned"), std::string::npos);
    const auto gap = make_fixture({section(0x8000, 0x4000, 1, 1),
                                   section(0x10000, 0x4000, 1, 2)},
                                  0x14000, false);
    ASSERT_FALSE(parse_memory(gap.container, 0, 0x14000, header, error));
    const auto short_sections = make_fixture({section(0x4000, 0x4000, 1, 1)}, 0x9000, false);
    ASSERT_FALSE(parse_memory(short_sections.container, 0, 0x9000, header, error));
}

TEST(ContentStream, RebuildsSyntheticNczInEveryChunking) {
    const auto sections = default_sections();
    const std::uint64_t nca_size = 0x23000;
    for (const bool block_mode : {false, true}) {
        SCOPED_TRACE(block_mode ? "block" : "solid");
        const Fixture fixture = make_fixture(sections, nca_size, block_mode);
        const std::uint64_t prefix = 0x123;
        Bytes file_bytes(prefix, 0xCC);
        file_bytes.insert(file_bytes.end(), fixture.container.begin(), fixture.container.end());
        const TempFile temp(file_bytes);
        const EntryLocation location{EntryKind::Ncz, prefix, fixture.container.size()};
        for (const std::size_t chunk : {std::size_t{1}, std::size_t{7}, std::size_t{4096},
                                        std::size_t{0x4000}, std::size_t{0x21000}}) {
            const std::string digest = read_stream(temp.path(), location, nca_size, chunk);
            EXPECT_EQ(digest, sha256_of(fixture.nca))
                << "chunk " << chunk << " result " << sample_hex(digest);
        }
        const std::string full = read_stream(temp.path(), location, nca_size, nca_size);
        EXPECT_EQ(full, sha256_of(fixture.nca));
    }
}

TEST(ContentStream, StreamsLargeCompressedBlocksWithoutWholeBlockBuffers) {
    const std::uint64_t size = 0x4000 + (std::uint64_t{1} << 21) + 0x4000;
    for (const std::uint8_t exponent : {std::uint8_t{21}, std::uint8_t{32}}) {
        SCOPED_TRACE(static_cast<int>(exponent));
        const Fixture fixture = make_fixture({section(0x4000, size - 0x4000, 3, 0x47)},
                                             size, true, exponent);
        const TempFile temp(fixture.container);
        const EntryLocation location{EntryKind::Ncz, 0, fixture.container.size()};
        EXPECT_EQ(read_stream(temp.path(), location, size, 1 << 14), sha256_of(fixture.nca));
    }
}

TEST(ContentStream, HandlesLeadingGapAndPlainEntries) {
    const auto gap = make_fixture({section(0x6000, 0x8000, 3, 0x21)}, 0xE000, false);
    const TempFile temp(gap.container);
    const EntryLocation location{EntryKind::Ncz, 0, gap.container.size()};
    const std::string digest = read_stream(temp.path(), location, 0xE000, 0x1000);
    EXPECT_EQ(digest, sha256_of(gap.nca)) << sample_hex(digest);

    const Bytes plain = deterministic(0x2345, 0x77);
    const std::uint64_t prefix = 3;
    Bytes file_bytes(prefix, 0xAA);
    file_bytes.insert(file_bytes.end(), plain.begin(), plain.end());
    const TempFile plain_temp(file_bytes);
    const EntryLocation plain_location{EntryKind::Nca, prefix, plain.size()};
    EXPECT_EQ(read_stream(plain_temp.path(), plain_location, plain.size(), 1000),
              sha256_of(plain));
    ContentStream stream;
    std::string error;
    EXPECT_FALSE(stream.open(plain_temp.path(), {EntryKind::Nca, prefix, plain.size() - 1},
                             plain.size(), error));
    EXPECT_FALSE(error.empty());
    EXPECT_FALSE(stream.open(plain_temp.path(), {EntryKind::Nca, prefix + 1, plain.size()},
                             plain.size(), error));
    EXPECT_NE(error.find("exceeds"), std::string::npos);
    EXPECT_TRUE(stream.open(plain_temp.path(), plain_location, plain.size(), error));
    EXPECT_TRUE(error.empty());
    Bytes out(plain.size());
    EXPECT_TRUE(stream.read(out));
    Bytes extra(1);
    EXPECT_FALSE(stream.read(extra));
    EXPECT_FALSE(stream.error().empty());
}

TEST(ContentStream, RejectsDamagedStreams) {
    const auto sections = default_sections();
    const std::uint64_t nca_size = 0x23000;
    const Fixture solid = make_fixture(sections, nca_size, false);
    const auto expect_read_fails = [&](const Bytes& container) {
        const TempFile temp(container);
        ContentStream stream;
        std::string error;
        ASSERT_TRUE(stream.open(temp.path(), {EntryKind::Ncz, 0, container.size()}, nca_size,
                                error))
            << sample_hex(error);
        Bytes buffer(0x20000);
        bool failed = false;
        while (!failed) {
            if (!stream.read({buffer.data(), 0x1000})) {
                failed = true;
                break;
            }
            if (stream.produced() >= nca_size) break;
        }
        if (!failed) {
            const bool finished = stream.finish(error);
            EXPECT_FALSE(finished);
            EXPECT_FALSE(error.empty());
        } else {
            EXPECT_FALSE(stream.error().empty());
        }
    };
    {
        SCOPED_TRACE("corrupt solid stream header");
        NczHeader parsed;
        std::string parse_error;
        ASSERT_TRUE(parse_memory(solid.container, 0, nca_size, parsed, parse_error))
            << sample_hex(parse_error);
        Bytes corrupt = solid.container;
        corrupt[static_cast<std::size_t>(parsed.stream_offset)] ^= 0xff;
        expect_read_fails(corrupt);
    }
    {
        SCOPED_TRACE("trailing byte after solid stream");
        Bytes trailing = solid.container;
        trailing.push_back(0);
        expect_read_fails(trailing);
    }
    {
        SCOPED_TRACE("truncated solid stream");
        Bytes truncated(solid.container.begin(), solid.container.end() - 8);
        expect_read_fails(truncated);
    }

    const Fixture blocked = make_fixture(sections, nca_size, true, 14);
    NczHeader parsed;
    std::string parse_error;
    ASSERT_TRUE(parse_memory(blocked.container, 0, nca_size, parsed, parse_error))
        << sample_hex(parse_error);
    ASSERT_TRUE(parsed.block.has_value());
    const auto& block = *parsed.block;
    std::uint64_t block_at = block.blocks_offset;
    bool corrupted = false;
    for (std::size_t i = 0; i < block.compressed_sizes.size(); ++i) {
        const std::uint64_t target =
            quickrop::update::ncz_block_output_size(block, static_cast<std::uint32_t>(i));
        if (block.compressed_sizes[i] < target) {
            Bytes bad_block = blocked.container;
            bad_block[static_cast<std::size_t>(block_at + 1)] ^= 0xff;
            expect_read_fails(bad_block);
            corrupted = true;
            break;
        }
        block_at += block.compressed_sizes[i];
    }
    ASSERT_TRUE(corrupted);
}

TEST(ContentStream, RejectsShortReadAndFinishBeforeEnd) {
    const auto sections = default_sections();
    const std::uint64_t nca_size = 0x23000;
    const Fixture fixture = make_fixture(sections, nca_size, false);
    const TempFile temp(fixture.container);
    ContentStream stream;
    std::string error;
    ASSERT_TRUE(stream.open(temp.path(), {EntryKind::Ncz, 0, fixture.container.size()},
                            nca_size, error)) << sample_hex(error);
    Bytes part(0x1000);
    ASSERT_TRUE(stream.read(part));
    EXPECT_FALSE(stream.finish(error));
    EXPECT_FALSE(error.empty());
}

namespace {

void verify_file(const std::string& path, std::size_t expected_profile) {
    std::error_code file_error;
    const auto size = std::filesystem::file_size(path, file_error);
    ASSERT_FALSE(file_error) << file_error.message();
    std::ifstream input(path, std::ios::binary);
    ASSERT_TRUE(input.good());
    std::array<std::uint8_t, quickrop::update::kPfs0MetadataMax> header{};
    input.read(reinterpret_cast<char*>(header.data()), header.size());
    const auto read_bytes = static_cast<std::size_t>(input.gcount());
    const auto inspection = quickrop::update::identify_nsp(
        {header.data(), read_bytes}, size);
    ASSERT_EQ(inspection.matches.size(), size_t{1}) << inspection.reason;
    const auto& match = inspection.matches.front();
    ASSERT_EQ(match.profile, expected_profile);
    const PackageSpec& spec = quickrop::update::kPackages[match.profile];
    for (std::size_t i = 0; i < spec.content.size(); ++i) {
        ContentStream stream;
        std::string error;
        ASSERT_TRUE(stream.open(path, match.location.content[i], spec.content[i].size, error))
            << sample_hex(error);
        Sha256 hash;
        ASSERT_TRUE(hash.init());
        Bytes buffer(1024 * 1024);
        std::uint64_t remaining = spec.content[i].size;
        while (remaining > 0) {
            const std::size_t take = static_cast<std::size_t>(
                std::min<std::uint64_t>(remaining, buffer.size()));
            ASSERT_TRUE(stream.read({buffer.data(), take})) << sample_hex(stream.error());
            ASSERT_TRUE(hash.update(buffer.data(), take));
            remaining -= take;
        }
        ASSERT_TRUE(stream.finish(error)) << sample_hex(error);
        EXPECT_EQ(hash.hex(), spec.content[i].sha256) << "entry " << i;
    }
    for (const auto& [location, blob, label] :
         {std::tuple{match.location.ticket, spec.ticket, "ticket"},
          std::tuple{match.location.certificate, spec.certificate, "certificate"}}) {
        ContentStream stream;
        std::string error;
        ASSERT_TRUE(stream.open(path, location, blob.size, error)) << sample_hex(error);
        Sha256 hash;
        ASSERT_TRUE(hash.init());
        Bytes buffer(static_cast<std::size_t>(blob.size));
        ASSERT_TRUE(stream.read(buffer)) << sample_hex(stream.error());
        ASSERT_TRUE(hash.update(buffer.data(), buffer.size()));
        ASSERT_TRUE(stream.finish(error)) << sample_hex(error);
        EXPECT_EQ(hash.hex(), blob.sha256) << label;
    }
}

} // namespace

TEST(ContentStream, VerifiesOfficialNsp11812) {
    const std::string path = read_string("QUICKROP_TEST_NSP_11812");
    if (path.empty()) GTEST_SKIP() << "Set QUICKROP_TEST_NSP_11812 to verify the real file.";
    verify_file(path, 0);
}

TEST(ContentStream, VerifiesOfficialNsp12662) {
    const std::string path = read_string("QUICKROP_TEST_NSP_12662");
    if (path.empty()) GTEST_SKIP() << "Set QUICKROP_TEST_NSP_12662 to verify the real file.";
    verify_file(path, 1);
}

TEST(ContentStream, VerifiesOfficialNsz11812) {
    const std::string path = read_string("QUICKROP_TEST_NSZ_11812");
    if (path.empty()) GTEST_SKIP() << "Set QUICKROP_TEST_NSZ_11812 to verify the real file.";
    verify_file(path, 0);
}

TEST(ContentStream, VerifiesOfficialNsz12662) {
    const std::string path = read_string("QUICKROP_TEST_NSZ_12662");
    if (path.empty()) GTEST_SKIP() << "Set QUICKROP_TEST_NSZ_12662 to verify the real file.";
    verify_file(path, 1);
}
