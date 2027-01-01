#include "rop_reports.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace quickrop::rop {
namespace {

uint64_t word(std::span<const uint8_t> bytes, size_t offset, size_t width) {
    uint64_t value = 0;
    for (size_t i = 0; i < width; ++i) value |= static_cast<uint64_t>(bytes[offset + i]) << (8 * i);
    return value;
}

bool valid_phase(uint16_t value) {
    return value == static_cast<uint16_t>(Phase::Prepare) ||
           value == static_cast<uint16_t>(Phase::FullZip) ||
           value == static_cast<uint16_t>(Phase::SaveCommit);
}

bool valid_call(uint16_t value) {
    switch (static_cast<Call>(value)) {
        case Call::CreateDirectory:
        case Call::CreateFile:
        case Call::OpenFile:
        case Call::WriteFile:
        case Call::FlushFile:
        case Call::CloseFile:
        case Call::Commit:
        case Call::DeleteFile: return true;
    }
    return false;
}

std::string deletion_message(const std::string& path, uint64_t raw_x0) {
    if (raw_x0 == 0) return "Previous file removed: " + path + " (OK)";
    if (raw_x0 == 0x202) return "No previous file: " + path + " (FS::PathNotFound)";
    char result[32]{};
    std::snprintf(result, sizeof(result), "0x%llx",
                  static_cast<unsigned long long>(raw_x0));
    return "DeleteFile " + path + " returned " + result + "; continuing";
}

}

std::string ReportStory::path_for(const Report& report) {
    switch (report.call) {
        case Call::CreateDirectory:
            return report.ordinal < directories_.size() ? directories_[report.ordinal] :
                                                          "<unknown>";
        case Call::DeleteFile:
        case Call::CreateFile:
        case Call::OpenFile:
        case Call::WriteFile:
            active_file_ = report.ordinal;
            return report.ordinal < files_.size() ? files_[report.ordinal].path : "<unknown>";
        case Call::FlushFile:
        case Call::CloseFile:
            return active_file_ && *active_file_ < files_.size() ?
                   files_[*active_file_].path : "<unknown>";
        case Call::Commit: return "user0";
    }
    return "<unknown>";
}

std::string ReportStory::describe_file(const Report& report, const std::string& path) {
    switch (report.call) {
        case Call::CreateFile:
            created_ok_ = report.raw_x0 == 0;
            return {};
        case Call::OpenFile:
            return (created_ok_ ? "File created and opened: " : "File opened: ") +
                   path + " (OK)";
        case Call::WriteFile:
            ++write_index_;
            if (total_writes_ == 1) return "Payload written: " + path + " (OK)";
            return "Chunk " + std::to_string(write_index_) + "/" +
                   std::to_string(total_writes_) + " written: " + path + " (OK)";
        case Call::FlushFile:
            flush_ok_ = report.raw_x0 == 0;
            return {};
        case Call::CloseFile:
            return flush_ok_ ? "File flushed and closed: " + path +
                   " (flush OK, close void)" : std::string{};
        default: return {};
    }
}

std::string ReportStory::describe(const Report& report) {
    const std::string path = path_for(report);
    switch (report.call) {
        case Call::CreateDirectory:
            return "Save directory ready: " + path +
                (report.raw_x0 == 0x402 ? " (FS::PathAlreadyExists)" : " (OK)");
        case Call::DeleteFile: return deletion_message(path, report.raw_x0);
        case Call::CreateFile:
        case Call::OpenFile:
        case Call::WriteFile:
        case Call::FlushFile:
        case Call::CloseFile: return describe_file(report, path);
        case Call::Commit: return "Save committed: user0 (OK)";
    }
    return {};
}

bool decode_report(std::span<const uint8_t> bytes, Report& report, std::string& error) {
    report = {};
    error.clear();
    if (bytes.size() != 40 || std::memcmp(bytes.data(), "BRP2", 4) != 0 || bytes[4] != 2) {
        error = "Native report has no BRP2 header or an invalid size.";
        return false;
    }
    const uint16_t phase = static_cast<uint16_t>(word(bytes, 6, 2));
    const uint16_t call = static_cast<uint16_t>(word(bytes, 24, 2));
    if (!valid_phase(phase) || !valid_call(call) ||
        bytes[5] != static_cast<uint8_t>(call == static_cast<uint16_t>(Call::CloseFile)) ||
        word(bytes, 28, 4) == 0) {
        error = "Native report has an invalid phase, call, flag, or sequence.";
        return false;
    }
    std::copy_n(bytes.begin() + 8, report.run_id.size(), report.run_id.begin());
    report.phase = static_cast<Phase>(phase);
    report.call = static_cast<Call>(call);
    report.ordinal = static_cast<uint16_t>(word(bytes, 26, 2));
    report.sequence = static_cast<uint32_t>(word(bytes, 28, 4));
    report.raw_x0 = word(bytes, 32, 8);
    return true;
}

bool validate_report(const Report& report, CallStep expected,
                     const std::array<uint8_t, 16>& run_id, uint32_t sequence,
                     std::string& error) {
    if (report.run_id != run_id || report.sequence != sequence ||
        report.phase != expected.phase || report.call != expected.call ||
        report.ordinal != expected.ordinal) {
        error = "Native report does not match the ordered save-write plan.";
        return false;
    }
    bool allowed = false;
    switch (expected.call) {
        case Call::DeleteFile:
        case Call::CloseFile: allowed = true; break;
        case Call::CreateDirectory: allowed = report.raw_x0 == 0 || report.raw_x0 == 0x402; break;
        default: allowed = report.raw_x0 == 0; break;
    }
    if (!allowed) {
        error = "Native filesystem call returned a nonzero result.";
        return false;
    }
    return true;
}

}
