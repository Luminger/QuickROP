#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace quickrop::backend {

enum class MinecraftSupport {
    Unknown,
    OlderThan11812,
    Exact11812,
    Between,
    Exact12662,
    NewerThan12662,
};

enum class GroupKind { Game, Update };
enum class UpdateVersion { Minecraft11812, Minecraft12662 };

constexpr bool below_update(MinecraftSupport version, UpdateVersion desired) {
    switch (version) {
        case MinecraftSupport::OlderThan11812: return true;
        case MinecraftSupport::Exact11812:
        case MinecraftSupport::Between: return desired == UpdateVersion::Minecraft12662;
        case MinecraftSupport::Exact12662:
        case MinecraftSupport::NewerThan12662:
        case MinecraftSupport::Unknown: return false;
    }
    return false;
}

constexpr bool parse_minecraft_version(std::string_view text, int& major, int& minor, int& patch) {
    if (text.size() < 5 || text.size() > 16) return false;
    int parts[4]{};
    int index = 0;
    bool digit = false;
    for (char ch : text) {
        if (ch == '.') {
            if (!digit || index == 3) return false;
            ++index;
            digit = false;
        } else {
            if (ch < '0' || ch > '9') return false;
            parts[index] = parts[index] * 10 + (ch - '0');
            if (parts[index] > 999) return false;
            digit = true;
        }
    }
    if (!digit || index < 2) return false;
    major = parts[0];
    minor = parts[1];
    patch = parts[2];
    return true;
}

constexpr MinecraftSupport classify_minecraft_version(std::string_view version) {
    int major = 0, minor = 0, patch = 0;
    if (!parse_minecraft_version(version, major, minor, patch) || major != 1)
        return MinecraftSupport::Unknown;
    const int value = major * 1'000'000 + minor * 1'000 + patch;
    if (value < 1'018'012) return MinecraftSupport::OlderThan11812;
    if (value == 1'018'012) return MinecraftSupport::Exact11812;
    if (value < 1'026'062) return MinecraftSupport::Between;
    if (value == 1'026'062) return MinecraftSupport::Exact12662;
    return MinecraftSupport::NewerThan12662;
}

inline std::string advertised_text(std::span<const uint8_t> data, size_t offset, size_t width) {
    if (offset > data.size() || width > data.size() - offset) return {};
    for (size_t length = 0; length < width; ++length) {
        const uint8_t ch = data[offset + length];
        if (ch == 0) {
            if (length == 0) return {};
            return {reinterpret_cast<const char*>(data.data() + offset), length};
        }
        if (ch < 0x20 || ch > 0x7e) return {};
    }
    return {};
}

inline std::string advertised_game_version(std::span<const uint8_t> data) {
    constexpr size_t offset = 0xa0;
    if (data.size() <= offset) return {};
    return advertised_text(data, offset, std::min<size_t>(0x0c, data.size() - offset));
}

struct AdvertisedGroup {
    std::string name;
    std::string minecraft_version;
    MinecraftSupport minecraft_support = MinecraftSupport::Unknown;
};

inline AdvertisedGroup parse_advertised_group(GroupKind kind, std::span<const uint8_t> data) {
    AdvertisedGroup group;
    if (kind == GroupKind::Update) {
        group.name = advertised_text(data, 0x17, 129);
        group.minecraft_version = advertised_text(data, 0xf0, 16);
    } else {
        group.name = advertised_text(data, 0x30, 0x40);
        if (group.name.empty()) group.name = advertised_text(data, 0x10, 0x20);
        group.minecraft_version = advertised_text(data, 0xa0, 0x0c);
    }
    group.minecraft_support = classify_minecraft_version(group.minecraft_version);
    if (group.minecraft_support == MinecraftSupport::Unknown) group.minecraft_version.clear();
    return group;
}

struct PeerSummary {
    std::string mac;
    std::string ip;
    std::string display_name;
    std::string minecraft_version;
    MinecraftSupport minecraft_support = MinecraftSupport::Unknown;
    GroupKind kind = GroupKind::Game;
};

} // namespace quickrop::backend
