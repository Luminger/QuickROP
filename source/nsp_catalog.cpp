#include "nsp_catalog.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <string_view>
#include <thread>

namespace quickrop::update {
namespace {

struct Entry {
    std::string_view name;
    std::uint64_t offset = 0;
    std::uint64_t size = 0;
};

struct Table {
    std::array<Entry, kPfs0EntryMax> entries{};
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
    if (count == 0 || count > kPfs0EntryMax || strings_size == 0 ||
        strings_size > kPfs0StringTableMax || word32(bytes, 12) != 0 ||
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

std::string summarize(const Table& table) {
    std::string summary = std::to_string(table.count) + " entries: ";
    for (size_t i = 0; i < table.count; ++i) {
        if (i != 0) summary += ", ";
        summary.append(table.entries[i].name);
        if (summary.size() >= 400) {
            summary += "...";
            break;
        }
    }
    return summary;
}

std::optional<PackageLocation> match_profile(const Table& table, const PackageSpec& spec,
                                             std::string& reason) {
    PackageLocation location;
    for (size_t i = 0; i < spec.content.size(); ++i) {
        const EntrySpec& content = spec.content[i];
        const bool meta = i == 0;
        const std::string plain_name = content_entry_name(content, meta, EntryKind::Nca);
        const std::string compressed_name = content_entry_name(content, meta, EntryKind::Ncz);
        const auto plain = find_entry(table, plain_name);
        const auto compressed = find_entry(table, compressed_name);
        if (plain && compressed) {
            reason = "has both " + plain_name + " and " + compressed_name;
            return std::nullopt;
        }
        if (plain) {
            if (plain->size != content.size) {
                reason = plain_name + " is " + std::to_string(plain->size) +
                         " bytes instead of " + std::to_string(content.size);
                return std::nullopt;
            }
            location.content[i] = {EntryKind::Nca, plain->offset, plain->size};
        } else if (compressed) {
            if (compressed->size < kNczMinStoredSize) {
                reason = compressed_name + " is too small to hold an NCZ header";
                return std::nullopt;
            }
            location.content[i] = {EntryKind::Ncz, compressed->offset, compressed->size};
        } else {
            reason = "missing " + plain_name;
            return std::nullopt;
        }
    }
    const std::string ticket = ticket_entry_name();
    const auto ticket_entry = find_entry(table, ticket);
    if (!ticket_entry) {
        reason = "missing " + ticket;
        return std::nullopt;
    }
    if (ticket_entry->size != spec.ticket.size) {
        reason = ticket + " is " + std::to_string(ticket_entry->size) +
                 " bytes instead of " + std::to_string(spec.ticket.size);
        return std::nullopt;
    }
    location.ticket = {EntryKind::Nca, ticket_entry->offset, ticket_entry->size};
    const std::string certificate = certificate_entry_name();
    const auto certificate_entry = find_entry(table, certificate);
    if (!certificate_entry) {
        reason = "missing " + certificate;
        return std::nullopt;
    }
    if (certificate_entry->size != spec.certificate.size) {
        reason = certificate + " is " + std::to_string(certificate_entry->size) +
                 " bytes instead of " + std::to_string(spec.certificate.size);
        return std::nullopt;
    }
    location.certificate = {EntryKind::Nca, certificate_entry->offset,
                            certificate_entry->size};
    return location;
}

} // namespace

namespace {

bool has_extension(std::string_view filename, std::string_view suffix) {
    if (filename.size() <= suffix.size()) return false;
    const auto tail = filename.substr(filename.size() - suffix.size());
    for (size_t i = 0; i < suffix.size(); ++i) {
        char actual = tail[i];
        if (actual >= 'A' && actual <= 'Z') actual += 'a' - 'A';
        if (actual != suffix[i]) return false;
    }
    return true;
}

} // namespace

std::string content_entry_name(const EntrySpec& entry, bool meta, EntryKind kind) {
    std::string name(entry.id);
    if (meta) name += ".cnmt";
    name += kind == EntryKind::Ncz ? ".ncz" : ".nca";
    return name;
}

std::string ticket_entry_name() { return std::string(kRightsId) + ".tik"; }

std::string certificate_entry_name() { return std::string(kRightsId) + ".cert"; }

bool has_update_container_extension(std::string_view filename) {
    return has_extension(filename, ".nsp") || has_extension(filename, ".nsz");
}

std::vector<std::string> candidate_names(const std::vector<std::string>& names) {
    std::vector<std::string> candidates;
    for (const std::string& name : names) {
        if (has_update_container_extension(name)) candidates.push_back(name);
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

NspInspection identify_nsp(std::span<const std::uint8_t> header, std::uint64_t file_size) {
    NspInspection result;
    Table table;
    std::string parse_error;
    if (!parse_table(header, file_size, table, parse_error)) {
        result.reason = std::move(parse_error);
        result.summary = "no PFS0 entries could be read";
        return result;
    }
    result.summary = summarize(table);
    std::array<std::string, kPackages.size()> reasons;
    for (size_t i = 0; i < kPackages.size(); ++i) {
        std::string reason;
        auto location = match_profile(table, kPackages[i], reason);
        if (location) {
            result.matches.push_back({i, std::move(*location)});
        } else {
            reasons[i] = std::string(kPackages[i].version) + ": " + reason;
        }
    }
    if (result.matches.empty()) {
        result.reason = "content does not match Minecraft 1.18.12 or 1.26.62 (" +
                        reasons[0] + "; " + reasons[1] + ")";
    }
    return result;
}

} // namespace quickrop::update
