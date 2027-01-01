#pragma once

#include "rop_udp.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace quickrop::rop {

inline constexpr size_t SCRATCH_SIZE = 512;

struct ScratchLayout {
    static constexpr size_t kFd = 0;
    static constexpr size_t kPacket = 8;
    static constexpr size_t kPacketBytes = 40;
    static constexpr size_t kHandle = 48;
    static constexpr size_t kWriteOption = 56;
    static constexpr size_t kPath = 64;
    static constexpr size_t kPathBytes = 128;
    static constexpr size_t kCommitPath = 336;
};

static_assert(ScratchLayout::kFd + 8 <= ScratchLayout::kPacket);
static_assert(ScratchLayout::kPacket + ScratchLayout::kPacketBytes <= ScratchLayout::kHandle);
static_assert(ScratchLayout::kHandle + 8 <= ScratchLayout::kWriteOption);
static_assert(ScratchLayout::kWriteOption + 8 <= ScratchLayout::kPath);
static_assert(ScratchLayout::kPath + ScratchLayout::kPathBytes <= ScratchLayout::kCommitPath);
static_assert(ScratchLayout::kCommitPath + ScratchLayout::kPathBytes <= SCRATCH_SIZE);

inline constexpr size_t CHUNK_MAX = 1 << 20;
inline constexpr size_t MAX_PAYLOAD_BYTES = 16 * 1024 * 1024 - 520;
inline constexpr size_t kMaxReportCount = 128;

enum class Phase : uint16_t {
    Prepare = 1,
    FullZip = 2,
    SaveCommit = 4,
};

enum class Call : uint16_t {
    CreateDirectory = 1,
    CreateFile = 2,
    OpenFile = 3,
    WriteFile = 4,
    FlushFile = 5,
    CloseFile = 6,
    Commit = 7,
    DeleteFile = 9,
};

struct CallStep {
    Phase phase;
    Call call;
    uint16_t ordinal;
};

struct PayloadFile {
    std::string path;
    size_t offset;
    size_t size;
};

struct Inputs {
    uint64_t main_base;
    uint64_t frame_pointer;
    uint64_t payload_pointer;
    uint64_t scratch_pointer;
    size_t payload_size;
    std::span<const std::string> directories;
    std::span<const PayloadFile> files;
    SocketAddress report;
    std::array<uint8_t, 16> run_id;
};

struct Image {
    std::vector<uint8_t> source;
    std::array<uint8_t, SCRATCH_SIZE> scratch{};
    std::vector<CallStep> plan;
    size_t chunk_count = 0;
};

bool scratch_template(const std::string& path,
                      std::array<uint8_t, SCRATCH_SIZE>& scratch, std::string& error);
bool build_image(const Inputs& inputs, Image& image, std::string& error);
struct ImageMeasure {
    size_t source_bytes = 0;
    size_t report_count = 0;
};
// Build the same address-independent frame layout before staging to measure its exact
// source length and reject oversized or invalid plans without transferring the payload.
bool measure_image(std::span<const std::string> directories,
                   std::span<const PayloadFile> files, size_t payload_size,
                   ImageMeasure& measure, std::string& error);
std::array<uint8_t, 32> report_header(const std::array<uint8_t, 16>& run_id,
                                      CallStep step, uint32_t sequence);

}
