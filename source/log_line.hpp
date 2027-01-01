#pragma once

#include <algorithm>
#include <cstddef>
#include <ctime>
#include <string>
#include <string_view>

namespace quickrop {

enum class LogTone {
    Info,
    Warn,
    Error,
};

struct LogLine {
    std::string text;
    LogTone tone = LogTone::Info;
    std::time_t at = 0;  // wall clock, rendered in UTC

    bool operator==(const LogLine&) const = default;
};

inline std::size_t log_utf8_end(std::string_view text, std::size_t pos, std::size_t end) {
    while (end > pos && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) --end;
    if (end > pos) return end;
    ++end;
    while (end < text.size() && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) ++end;
    return end;
}

template <typename Emit>
std::size_t for_each_log_row(std::string_view text, std::size_t columns, Emit emit) {
    columns = std::max<std::size_t>(columns, 1);
    if (text.empty()) {
        emit(std::string_view{});
        return 1;
    }
    std::size_t rows = 0;
    std::size_t pos = 0;
    while (pos < text.size()) {
        std::size_t end = pos + std::min(columns, text.size() - pos);
        const std::size_t newline = text.find('\n', pos);
        const bool forced = newline != text.npos && newline <= end;
        if (forced) {
            end = newline;
        } else if (end < text.size()) {
            const std::size_t space = text.rfind(' ', end);
            if (space != text.npos && space > pos) {
                end = space;
            } else {
                end = log_utf8_end(text, pos, end);
            }
        }
        std::size_t visible_end = end;
        while (visible_end > pos && text[visible_end - 1] == ' ') --visible_end;
        emit(text.substr(pos, visible_end - pos));
        ++rows;
        pos = forced || (end < text.size() && text[end] == ' ') ? end + 1 : end;
        if (!forced && end < text.size() && text[end] == ' ') {
            while (pos < text.size() && text[pos] == ' ') ++pos;
        }
    }
    if (text.back() == '\n') {
        emit(std::string_view{});
        ++rows;
    }
    return rows;
}

} // namespace quickrop
