#pragma once

#include "rop_image.hpp"

#include <minizip/unzip.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace quickrop::pack {

// Where the pack is written inside the Minecraft save. The folder name is the only
// editable part; the base path is fixed by Minecraft's save layout.
inline constexpr std::string_view kPayloadBase =
    "user0:/games/com.mojang/resource_packs/";
inline constexpr std::string_view kPayloadDefaultDir = "payload";
inline constexpr std::size_t kPayloadDirMax = 32;

// A folder name is valid if it is one path component of letters, digits, '_' or
// '-', not empty, and within the length cap. The keyboard result is checked here
// so the UI and the pack writer agree on what is allowed.
inline bool valid_payload_dir(std::string_view name) {
    if (name.empty() || name.size() > kPayloadDirMax) return false;
    for (unsigned char byte : name) {
        if (!(byte >= 'a' && byte <= 'z') && !(byte >= 'A' && byte <= 'Z') &&
            !(byte >= '0' && byte <= '9') && byte != '_' && byte != '-') {
            return false;
        }
    }
    return true;
}

inline std::string payload_destination(std::string_view dir) {
    std::string path(kPayloadBase);
    path += valid_payload_dir(dir) ? dir : kPayloadDefaultDir;
    return path;
}

struct Plan {
    std::vector<std::string> directories;
    std::vector<rop::PayloadFile> files;
    std::vector<uint8_t> blob;
    // What the reader had to clean up, for the log: a stripped wrapper folder (macOS
    // re-zips a folder, nesting the pack one level) and how many hidden/AppleDouble
    // entries were discarded.
    std::string wrapper;
    std::size_t ignored_entries = 0;
};

struct ArchivePrefix {
    std::string prefix;
    bool too_many = false;
};

ArchivePrefix archive_payload_prefix(unzFile archive);

bool inspect_resource_pack_zip(const std::string& path, std::string& error,
                               const std::function<void(const std::string&)>& stage);

bool read_resource_pack(const std::string& path, const std::string& destination,
                        const std::atomic<bool>& cancel, Plan& plan, std::string& error);

}
