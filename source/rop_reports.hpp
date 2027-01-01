#pragma once

#include "rop_image.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>

namespace quickrop::rop {

struct Report {
    std::array<uint8_t, 16> run_id{};
    Phase phase{};
    Call call{};
    uint16_t ordinal = 0;
    uint32_t sequence = 0;
    uint64_t raw_x0 = 0;
};

class ReportStory {
public:
    ReportStory(std::span<const std::string> directories, std::span<const PayloadFile> files,
                size_t total_writes)
        : directories_(directories), files_(files), total_writes_(total_writes) {}
    std::string describe(const Report& report);

private:
    std::string path_for(const Report& report);
    std::string describe_file(const Report& report, const std::string& path);

    std::span<const std::string> directories_;
    std::span<const PayloadFile> files_;
    size_t total_writes_;
    size_t write_index_ = 0;
    std::optional<size_t> active_file_;
    bool created_ok_ = false;
    bool flush_ok_ = false;
};

bool decode_report(std::span<const uint8_t> bytes, Report& report, std::string& error);
bool validate_report(const Report& report, CallStep expected,
                     const std::array<uint8_t, 16>& run_id, uint32_t sequence,
                     std::string& error);

}
