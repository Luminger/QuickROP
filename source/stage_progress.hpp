#pragma once

#include <algorithm>
#include <cstdint>
#include <string>

namespace quickrop::progress {

// Format the byte count and rate in the share transfer phase.
constexpr uint64_t kMebibyte = 1024ull * 1024ull;
constexpr unsigned kStagingParts = 8;

constexpr unsigned staging_parts(uint64_t done, uint64_t total) {
    if (total == 0) return 0;
    return static_cast<unsigned>(std::min(done, total) * kStagingParts / total);
}

// Group larger byte counts so the amount remains readable beside the transfer rate.
inline std::string grouped(uint64_t value) {
    std::string digits = std::to_string(value);
    std::string out;
    out.reserve(digits.size() + digits.size() / 3);
    const size_t lead = digits.size() % 3 == 0 ? 3 : digits.size() % 3;
    for (size_t i = 0; i < digits.size(); ++i) {
        if (i == lead || (i > lead && (i - lead) % 3 == 0)) out.push_back(',');
        out.push_back(digits[i]);
    }
    return out;
}

inline std::string mebibytes(uint64_t bytes) {
    return grouped((bytes + kMebibyte / 2) / kMebibyte);
}

inline std::string amount_text(uint64_t sent, uint64_t total) {
    if (total == 0) return mebibytes(sent) + " MiB sent";
    return mebibytes(sent) + " of " + mebibytes(total) + " MiB";
}

inline std::string rate_text(uint64_t sent, uint64_t milliseconds) {
    if (sent == 0 || milliseconds < 1000) return {};
    const uint64_t tenths = (sent * 10ull * 1000ull) / (milliseconds * kMebibyte);
    if (tenths == 0) return {};
    const std::string value = std::to_string(tenths / 10) + "." + std::to_string(tenths % 10);
    return value + " MiB/s";
}

} // namespace quickrop::progress
