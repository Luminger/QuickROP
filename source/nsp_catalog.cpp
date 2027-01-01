#include "nsp_catalog.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <string_view>
#include <thread>

namespace quickrop::update {
namespace {

constexpr size_t kEntryMax = 32;
constexpr size_t kStringTableMax = 4096;

struct Entry {
    std::string_view name;
    std::uint64_t offset = 0;
    std::uint64_t size = 0;
};

struct Table {
    std::array<Entry, kEntryMax> entries{};
    size_t count = 0;
};

std::uint32_t word32(std::span<const std::uint8_t> bytes, size_t offset) {
    std::uint32_t value = 0;
    for (size_t i = 0; i < 4; ++i) value |= std::uint32_t(bytes[offset + i]) << (8 * i);
    return value;
}

std::uint64_t word64(std::span<const std::uint8_t> bytes, size_t offset) {
    std::uint64_t value = 0;
    for (size_t i = 0; i < 8; ++i) value |= std::uint64_t(bytes[offset + i]) << (8 * i);
    return value;
}

bool parse_entry(std::span<const std::uint8_t> bytes, size_t index, size_t names_start,
                 size_t strings_size, std::uint64_t file_size, Table& table,
                 std::string& reason) {
    const size_t at = 16 + index * 24;
    const std::uint64_t relative = word64(bytes, at);
    const std::uint64_t length = word64(bytes, at + 8);
    const size_t name_offset = word32(bytes, at + 16);
    const std::uint64_t data_start = names_start + strings_size;
    if (word32(bytes, at + 20) != 0 || name_offset >= strings_size ||
        relative > file_size - data_start || length > file_size - data_start - relative) {
        reason = "PFS0 entry has an invalid name or range";
        return false;
    }
    const char* first = reinterpret_cast<const char*>(bytes.data() + names_start + name_offset);
    const char* end = reinterpret_cast<const char*>(bytes.data() + data_start);
    const char* terminated = std::find(first, end, '\0');
    if (terminated == end || terminated == first || terminated - first > 255) {
        reason = "PFS0 entry name is missing or unterminated";
        return false;
    }
    const Entry next{{first, static_cast<size_t>(terminated - first)},
                     data_start + relative, length};
    for (size_t i = 0; i < table.count; ++i) {
        const Entry& other = table.entries[i];
        if (other.name == next.name ||
            (next.offset < other.offset + other.size &&
             other.offset < next.offset + next.size)) {
            reason = "PFS0 has duplicate or overlapping entries";
            return false;
        }
    }
    table.entries[table.count++] = next;
    return true;
}

bool parse_table(std::span<const std::uint8_t> bytes, std::uint64_t file_size,
                 Table& table, std::string& reason) {
    if (bytes.size() < 16 || std::memcmp(bytes.data(), "PFS0", 4) != 0) {
        reason = "not a PFS0 update archive";
        return false;
    }
    const size_t count = word32(bytes, 4);
    const size_t strings_size = word32(bytes, 8);
    const size_t names_start = 16 + count * 24;
    if (count == 0 || count > kEntryMax || strings_size == 0 ||
        strings_size > kStringTableMax || word32(bytes, 12) != 0 ||
        names_start + strings_size > bytes.size() ||
        names_start + strings_size > file_size) {
        reason = "PFS0 metadata is truncated or exceeds its bound";
        return false;
    }
    for (size_t i = 0; i < count; ++i) {
        if (!parse_entry(bytes, i, names_start, strings_size, file_size, table, reason)) {
            return false;
        }
    }
    return true;
}

std::optional<Entry> find_entry(const Table& table, std::string_view name) {
    for (size_t i = 0; i < table.count; ++i) {
        if (table.entries[i].name == name) return table.entries[i];
    }
    return std::nullopt;
}

bool matches(const Table& table, const PackageSpec& spec) {
    for (size_t i = 0; i < spec.content.size(); ++i) {
        const std::string name = std::string(spec.content[i].id) +
                                 (i == 0 ? ".cnmt.nca" : ".nca");
        const auto entry = find_entry(table, name);
        if (!entry || entry->offset != spec.content[i].offset ||
            entry->size != spec.content[i].size) return false;
    }
    constexpr std::string_view rights = "0100d710046948000000000000000004";
    const auto ticket = find_entry(table, std::string(rights) + ".tik");
    const auto certificate = find_entry(table, std::string(rights) + ".cert");
    return ticket && ticket->offset == spec.ticket.offset && ticket->size == spec.ticket.size &&
           certificate && certificate->offset == spec.certificate.offset &&
           certificate->size == spec.certificate.size;
}

} // namespace

bool has_nsp_extension(std::string_view filename) {
    constexpr std::string_view suffix = ".nsp";
    if (filename.size() <= suffix.size()) return false;
    const auto tail = filename.substr(filename.size() - suffix.size());
    for (size_t i = 0; i < suffix.size(); ++i) {
        char actual = tail[i];
        if (actual >= 'A' && actual <= 'Z') actual += 'a' - 'A';
        if (actual != suffix[i]) return false;
    }
    return true;
}

std::vector<std::string> candidate_names(const std::vector<std::string>& names) {
    std::vector<std::string> candidates;
    for (const std::string& name : names) {
        if (has_nsp_extension(name)) candidates.push_back(name);
    }
    std::sort(candidates.begin(), candidates.end(), [](const std::string& left,
                                                        const std::string& right) {
        const size_t common = std::min(left.size(), right.size());
        for (size_t i = 0; i < common; ++i) {
            char a = left[i];
            char b = right[i];
            if (a >= 'A' && a <= 'Z') a += 'a' - 'A';
            if (b >= 'A' && b <= 'Z') b += 'a' - 'A';
            if (a != b) return a < b;
        }
        return left.size() == right.size() ? left < right : left.size() < right.size();
    });
    return candidates;
}

std::string printable_log_text(std::string_view input) {
    std::string text;
    const size_t count = std::min<size_t>(input.size(), 180);
    for (size_t i = 0; i < count; ++i) {
        const unsigned char byte = static_cast<unsigned char>(input[i]);
        text.push_back(byte < 0x20 || byte == 0x7f ? '?' : static_cast<char>(byte));
    }
    if (input.size() > count) text += "...";
    return text;
}

void run_update_checks(const std::function<void(size_t index)>& check) {
    std::jthread first([&] { check(0); });
    std::jthread second([&] { check(1); });
    first.join();
    second.join();
}

std::optional<size_t> identify_nsp(std::span<const std::uint8_t> header,
                                   std::uint64_t file_size, std::string& reason) {
    reason.clear();
    std::optional<size_t> candidate;
    for (size_t i = 0; i < kPackages.size(); ++i) {
        if (kPackages[i].file_size == file_size) candidate = i;
    }
    if (!candidate) {
        reason = "size does not match either supported Minecraft update";
        return std::nullopt;
    }
    Table table;
    if (!parse_table(header, file_size, table, reason)) return std::nullopt;
    if (!matches(table, kPackages[*candidate])) {
        reason = "content IDs, sizes, or positions differ from the supported update";
        return std::nullopt;
    }
    return candidate;
}

} // namespace quickrop::update
