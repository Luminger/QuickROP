#include "rop_image.hpp"

#include <gtest/gtest.h>
#include <openssl/sha.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {

void append_word(std::vector<uint8_t>& bytes, uint64_t value, size_t width) {
    for (size_t i = 0; i < width; ++i) bytes.push_back(static_cast<uint8_t>(value >> (i * 8)));
}

std::vector<uint8_t> snapshot(const quickrop::rop::Image& image) {
    std::vector<uint8_t> bytes = image.source;
    bytes.insert(bytes.end(), image.scratch.begin(), image.scratch.end());
    for (const auto& step : image.plan) {
        append_word(bytes, static_cast<uint16_t>(step.phase), 2);
        append_word(bytes, static_cast<uint16_t>(step.call), 2);
        append_word(bytes, step.ordinal, 2);
    }
    append_word(bytes, image.chunk_count, 8);
    return bytes;
}

void check_fixture(const std::string& fixture, const std::vector<std::string>& directories,
                   const std::vector<quickrop::rop::PayloadFile>& files, size_t payload_size,
                   uint64_t scratch_pointer = 0x3180559a00) {
    using namespace quickrop::rop;
    Inputs input{0x6028605000, 0x31500006c0, 0x3180000010, scratch_pointer,
                 payload_size, directories, files, {{192, 168, 131, 153}, 5555}, {}};
    input.run_id.fill(0x42);
    Image image;
    std::string error;
    ASSERT_TRUE(build_image(input, image, error)) << fixture << ": " << error;
    std::ifstream file("tests/fixtures/" + fixture + ".bin", std::ios::binary);
    ASSERT_TRUE(file.good()) << "Missing pinned fixture: " << fixture;
    const std::vector<uint8_t> expected(std::istreambuf_iterator<char>{file}, {});
    const std::vector<uint8_t> actual = snapshot(image);
    EXPECT_EQ(actual.size(), expected.size()) << fixture;
    EXPECT_TRUE(actual == expected) << "ROP image differs from fixture: " << fixture;
    input.payload_size = 0;
    EXPECT_FALSE(build_image(input, image, error)) << fixture;
    EXPECT_FALSE(error.empty()) << fixture;
}

}

TEST(RopParity, SingleFileFixture) {
    check_fixture("single", {}, {{"user0:/existing/data/marker.dat", 0, 4}}, 4);
}

TEST(RopParity, MultiFileFixture) {
    using quickrop::rop::PayloadFile;
    const std::vector<std::string> directories{"user0:/games", "user0:/games/com.mojang"};
    const std::vector<PayloadFile> files{
        {"user0:/games/com.mojang/manifest.json", 0, 4},
        {"user0:/games/com.mojang/content.zipe", 4, (1 << 20) + 17},
        {"user0:/games/com.mojang/empty", (1 << 20) + 21, 0},
    };
    check_fixture("multi", directories, files, (1 << 20) + 21);
}

TEST(RopParity, PackFixture) {
    using quickrop::rop::PayloadFile;
    const std::string base = "user0:/games/com.mojang/resource_packs/payload";
    const std::vector<std::string> pack_directories{base, base + "/hbui"};
    const std::vector<PayloadFile> pack_files{
        {base + "/bedropfs-persist.json", 0, 1166},
        {base + "/content.zipe", 1168, 0},
        {base + "/hbui/bedropfs-persist.js", 1168, 160922},
        {base + "/hbui/bedropfs-runner.js", 162096, 74279},
        {base + "/hbui/index.before-bedropfs.html", 236376, 798},
        {base + "/hbui/index.html", 237176, 878},
        {base + "/hbui/main.js", 238056, 69033},
        {base + "/manifest.json", 307096, 480},
    };
    check_fixture("eight-files", pack_directories, pack_files, 307576, 0x318004b188);
}

TEST(RopParity, MeasuresNineFileChainBeforeStaging) {
    using quickrop::rop::PayloadFile;
    const std::string base = "user0:/games/com.mojang/resource_packs/payload";
    const std::vector<std::string> directories{base, base + "/hbui"};
    std::vector<PayloadFile> files{
        {base + "/bedropfs-persist.json", 0, 1166},
        {base + "/content.zipe", 1168, 0},
        {base + "/hbui/bedropfs-persist.js", 1168, 160922},
        {base + "/hbui/bedropfs-runner.js", 162096, 74279},
        {base + "/hbui/index.before-bedropfs.html", 236376, 798},
        {base + "/hbui/index.html", 237176, 878},
        {base + "/hbui/main.js", 238056, 69033},
        {base + "/manifest.json", 307096, 480},
    };
    quickrop::rop::ImageMeasure eight;
    std::string error;
    ASSERT_TRUE(quickrop::rop::measure_image(directories, files, 307576, eight, error)) << error;
    EXPECT_EQ(eight.source_bytes, size_t{64944});
    files.push_back({"user0:/minecraftpe/global_resource_packs.json", 307576, 200});
    quickrop::rop::ImageMeasure nine;
    ASSERT_TRUE(quickrop::rop::measure_image(directories, files, 307776, nine, error)) << error;
    EXPECT_EQ(nine.source_bytes, size_t{72016});
    EXPECT_EQ(nine.report_count, eight.report_count + 6);
    quickrop::rop::Inputs input{0x6028605000, 0x31500006c0, 0x3180000010, 0x3180559a00,
                                307776, directories, files, {{127, 0, 0, 1}, 5555}, {}};
    quickrop::rop::Image image;
    ASSERT_TRUE(quickrop::rop::build_image(input, image, error)) << error;
    ASSERT_EQ(image.source.size(), nine.source_bytes);
    std::array<unsigned char, SHA256_DIGEST_LENGTH> digest{};
    SHA256(image.source.data(), image.source.size(), digest.data());
    std::string hex;
    constexpr char digits[] = "0123456789abcdef";
    for (const unsigned char byte : digest) {
        hex.push_back(digits[byte >> 4]);
        hex.push_back(digits[byte & 15]);
    }
    EXPECT_EQ(hex, "4b9e3ef76873f0db546b4725f0b314fc03d97537cf11e3ff4527d5bae3f18a5f");
    // Invalid inputs must fail preflight instead of being mistaken for a fitting pack.
    EXPECT_FALSE(quickrop::rop::measure_image(directories, files, 0, nine, error));
    EXPECT_EQ(nine.source_bytes, size_t{0});
    EXPECT_FALSE(error.empty());
}

TEST(RopParity, OversizedChainFailsBeforeStaging) {
    std::vector<quickrop::rop::PayloadFile> files;
    for (size_t i = 0; i < 16; ++i) {
        files.push_back({"user0:/games/com.mojang/resource_packs/payload/" +
                             std::string(70, 'a') + std::to_string(i), 0, 0});
    }
    std::vector<std::string> directories;
    for (size_t i = 0; i < 8; ++i) {
        directories.push_back("user0:/" + std::string(112, 'd') + std::to_string(i));
    }
    quickrop::rop::ImageMeasure measure;
    std::string error;
    EXPECT_FALSE(quickrop::rop::measure_image(directories, files, 1, measure, error));
    EXPECT_EQ(measure.source_bytes, size_t{0});
    EXPECT_NE(error.find("capacity"), std::string::npos) << error;
}

TEST(RopParity, StackGrowsWithoutWritingPastTheStagingBound) {
    constexpr uint64_t base = 0x6028605000;
    quickrop::rop::Stack stack(base, quickrop::rop::kMaxChainBytes);
    ASSERT_TRUE(stack.q(0, 0x1122334455667788ULL));
    ASSERT_TRUE(stack.q(65520, 0xaabbccddeeff0011ULL));
    EXPECT_TRUE(stack.q(quickrop::rop::kMaxChainBytes - 8, 1));
    EXPECT_FALSE(stack.q(quickrop::rop::kMaxChainBytes - 7, 1));
    EXPECT_EQ(stack.error(), "ROP qword outside capacity");
    quickrop::rop::Stack measured(base, quickrop::rop::kMaxChainBytes);
    ASSERT_TRUE(measured.x8(1, 2, 3, 4, 5));
    EXPECT_EQ(measured.bytes().size(), size_t{0x30});
    EXPECT_EQ(measured.bytes()[0], uint8_t{1});
}

TEST(RopParity, ScratchSlotsKeepPathsOutOfPacketAndHandle) {
    using quickrop::rop::ScratchLayout;
    static_assert(ScratchLayout::kPacket + ScratchLayout::kPacketBytes <=
                  ScratchLayout::kHandle);
    static_assert(ScratchLayout::kHandle + 8 <= ScratchLayout::kWriteOption);
    static_assert(ScratchLayout::kWriteOption + 8 <= ScratchLayout::kPath);
    static_assert(ScratchLayout::kPath + ScratchLayout::kPathBytes <=
                  ScratchLayout::kCommitPath);
    static_assert(ScratchLayout::kCommitPath + ScratchLayout::kPathBytes <=
                  quickrop::rop::SCRATCH_SIZE);
    const std::string path = "user0:/" + std::string(120, 'x');
    std::array<uint8_t, quickrop::rop::SCRATCH_SIZE> scratch{};
    std::string error;
    ASSERT_TRUE(quickrop::rop::scratch_template(path, scratch, error)) << error;
    EXPECT_TRUE(std::equal(path.begin(), path.end(),
                           scratch.begin() + ScratchLayout::kPath));
    EXPECT_EQ(scratch[ScratchLayout::kPath + path.size()], 0);
    EXPECT_EQ(scratch[ScratchLayout::kPacket], 0);
    EXPECT_EQ(scratch[ScratchLayout::kHandle], 0);
    EXPECT_EQ(scratch[ScratchLayout::kWriteOption], 0);
    EXPECT_EQ(scratch[ScratchLayout::kCommitPath], 'u');
    EXPECT_EQ(scratch[ScratchLayout::kPath + ScratchLayout::kPathBytes], 'R');
}

TEST(RopParity, DataFrameRejectsBytesPastSpill) {
    constexpr uint64_t base = 0x6028605000;
    quickrop::rop::Stack stack(base, 4096);
    const std::vector<uint8_t> island(quickrop::rop::DATA_ISLAND_SAFE, 'A');
    ASSERT_TRUE(stack.data(island, base + 1, {}));
    EXPECT_EQ(stack.cursor(), size_t{0x4c0});
    EXPECT_EQ(stack.bytes()[0x50 + island.size() - 1], 'A');
    quickrop::rop::Stack rejected(base, 4096);
    EXPECT_FALSE(rejected.data(std::vector<uint8_t>(island.size() + 1), base + 1, {}));
}

TEST(RopParity, RejectsInvalidScratchPath) {
    std::array<uint8_t, quickrop::rop::SCRATCH_SIZE> scratch{};
    std::string error;
    EXPECT_FALSE(quickrop::rop::scratch_template("user0:/existing/data/a\nb", scratch, error));
    EXPECT_FALSE(error.empty());
    error.clear();
    EXPECT_FALSE(quickrop::rop::scratch_template("user0:/a\xc2\x85", scratch, error));
    EXPECT_FALSE(error.empty());
}
