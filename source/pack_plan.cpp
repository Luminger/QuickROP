#include "pack_plan.hpp"
#include "quickrop_json.hpp"
#include "scope_exit.hpp"
#include "sd_path.hpp"

#include <minizip/unzip.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <fstream>
#include <memory>
#include <set>
#include <string_view>
#include <sys/stat.h>
#include <utility>

namespace quickrop::pack {
namespace {

constexpr size_t kMaxFiles = 8;
constexpr size_t kMaxDirectories = 4;
constexpr size_t kMaxEntries = 2048;

bool ignored(const std::string& path) {
    size_t start = 0;
    while (start < path.size()) {
        const size_t end = path.find('/', start);
        const auto segment = path.substr(start, end - start);
        if (segment.starts_with('.') || segment == "__MACOSX") return true;
        if (end == std::string::npos) break;
        start = end + 1;
    }
    return false;
}

bool safe_name(const std::string& path, const std::string& destination) {
    if (path.empty() || path.size() + destination.size() + 1 > 127) return false;
    size_t start = 0;
    size_t components = 0;
    while (start < path.size()) {
        const size_t end = path.find('/', start);
        const size_t length = end == std::string::npos ? path.size() - start : end - start;
        if (length == 0 || length > 64 || ++components > 4 || path[start] == '.') return false;
        for (size_t i = start; i < start + length; ++i) {
            const unsigned char byte = path[i];
            if (!(byte >= 'a' && byte <= 'z') && !(byte >= 'A' && byte <= 'Z') &&
                !(byte >= '0' && byte <= '9') && byte != '.' && byte != '_' && byte != '-') {
                return false;
            }
        }
        if (end == std::string::npos) break;
        start = end + 1;
        if (start == path.size()) return false;
    }
    return true;
}

bool valid_manifest(const std::vector<uint8_t>& content) {
    if (content.size() > 65536) return false;
    bool parsed = false;
    const Json root = parse_json(
        std::string_view(reinterpret_cast<const char*>(content.data()), content.size()), parsed);
    if (!parsed || !root.is_object()) return false;
    const JsonRef uuid = json_field(json_field(root, "header"), "uuid");
    return uuid && uuid->get().is_string() &&
           !uuid->get().get_ref<const std::string&>().empty();
}

// The global_resource_packs.json entry requests activation by the pack's manifest UUID.
// Native write reports prove the file was written, not that Minecraft loaded the pack.
bool build_global_resource_packs(const std::vector<uint8_t>& manifest,
                                 std::vector<uint8_t>& out, std::string& error) {
    bool parsed = false;
    const Json root = parse_json(
        std::string_view(reinterpret_cast<const char*>(manifest.data()), manifest.size()),
        parsed);
    const JsonRef header = parsed ? json_field(root, "header") : JsonRef{};
    const JsonRef uuid = json_field(header, "uuid");
    const JsonRef version = json_field(header, "version");
    if (!uuid || !uuid->get().is_string() ||
        uuid->get().get_ref<const std::string&>().empty()) {
        error = "Resource manifest has no header UUID.";
        return false;
    }
    Json entry = Json::object();
    entry["pack_id"] = uuid->get().get_ref<const std::string&>();
    Json version_out = Json::array();
    const size_t count = version && version->get().is_array() ? version->get().size() : 0;
    for (size_t i = 0; i < 3; ++i) {
        std::int64_t part = 0;
        if (i < count) json_integer(JsonRef{std::cref(version->get()[i])}, part);
        version_out.push_back(part);
    }
    entry["version"] = version_out;
    Json array = Json::array();
    array.push_back(entry);
    const std::string text = dump_compact(array);
    out.assign(text.begin(), text.end());
    return true;
}
bool read_entry(unzFile archive, size_t length, const std::atomic<bool>& cancel,
                std::vector<uint8_t>& data) {
    if (unzOpenCurrentFile(archive) != UNZ_OK) return false;
    data.resize(length);
    size_t done = 0;
    while (done < length && !cancel.load()) {
        const unsigned int chunk = static_cast<unsigned int>(std::min<size_t>(length - done, 1 << 20));
        const int got = unzReadCurrentFile(archive, data.data() + done, chunk);
        if (got <= 0) break;
        done += static_cast<size_t>(got);
    }
    const int close = unzCloseCurrentFile(archive);
    return done == length && close == UNZ_OK && !cancel.load();
}

bool same_file(const struct stat& first, const struct stat& second) {
    return first.st_dev == second.st_dev && first.st_ino == second.st_ino &&
           first.st_size == second.st_size && first.st_mtime == second.st_mtime &&
           first.st_ctime == second.st_ctime;
}

std::string entry_name(unzFile archive) {
    unz_file_info64 info{};
    if (unzGetCurrentFileInfo64(archive, &info, nullptr, 0, nullptr, 0, nullptr, 0) != UNZ_OK ||
        info.size_filename == 0 || info.size_filename > 255) {
        return {};
    }
    std::string name(info.size_filename + 1, '\0');
    if (unzGetCurrentFileInfo64(archive, &info, name.data(), name.size(), nullptr, 0, nullptr, 0) !=
        UNZ_OK) {
        return {};
    }
    name.resize(info.size_filename);
    return name;
}

}

ArchivePrefix archive_payload_prefix(unzFile archive) {
    if (unzGoToFirstFile(archive) != UNZ_OK) return {};
    bool have_root_file = false;
    std::set<std::string> top_dirs;
    do {
        const std::string name = entry_name(archive);
        if (name.empty() || name.back() == '/' || ignored(name)) continue;
        const size_t slash = name.find('/');
        if (slash == std::string::npos) {
            have_root_file = true;
        } else {
            top_dirs.insert(name.substr(0, slash));
        }
    } while (unzGoToNextFile(archive) == UNZ_OK);
    if (have_root_file || top_dirs.empty()) return {};
    if (top_dirs.size() == 1) return {*top_dirs.begin() + "/", false};
    return {{}, true};
}

bool inspect_resource_pack_zip(const std::string& path, std::string& error,
                               const std::function<void(const std::string&)>& stage) {
    error.clear();
    if (!stage) {
        error = "ZIP inspection needs a progress callback. Pass one.";
        return false;
    }
    stage("Checking regular file and ZIP signature.");
    struct stat file{};
    std::array<char, 4> magic{};
    std::ifstream input(path, std::ios::binary);
    if (stat(path.c_str(), &file) != 0 || !S_ISREG(file.st_mode) || file.st_size < 22 ||
        !input.read(magic.data(), magic.size()) || magic != std::array<char, 4>{'P', 'K', 3, 4}) {
        error = "Not a Resource Pack ZIP\n" + sd_display(path) +
                " is not a ZIP archive (bad header). Export the pack as a .zip.";
        return false;
    }
    unzFile archive = unzOpen(path.c_str());
    if (!archive) {
        error = "Cannot open the ZIP\n" + sd_display(path) + " could not be opened as a ZIP.";
        return false;
    }
    ScopeExit archive_scope{[archive] { unzClose(archive); }};
    stage("ZIP opened; checking archive directory.");
    unz_global_info info{};
    if (unzGetGlobalInfo(archive, &info) != UNZ_OK || info.number_entry < 3) {
        error = "Not a resource pack\n" + sd_display(path) +
                " has too few files to be a resource pack.";
        return false;
    }
    stage("Archive directory readable; checking pack layout.");
    const ArchivePrefix prefix = archive_payload_prefix(archive);
    if (prefix.too_many) {
        error = "Pack is nested in extra folders\n" + sd_display(path) +
                " nests the pack under multiple folders; put manifest.json and hbui/ at "
                "the ZIP root, or inside one folder.";
        return false;
    }
    stage("Pack layout accepted; checking required files.");
    for (const char* required : {"manifest.json", "content.zipe", "hbui/index.html"}) {
        if (unzLocateFile(archive, (prefix.prefix + required).c_str(), 0) != UNZ_OK) {
            error = std::string("Missing ") + required + "\n" + sd_display(path) +
                    " has no " + required + "; it does not look like a Minecraft resource pack.";
            return false;
        }
    }
    stage("Verifying ZIP entries and the native save-write plan.");
    std::atomic<bool> cancel{false};
    Plan plan;
    if (!read_resource_pack(path, payload_destination(kPayloadDefaultDir), cancel, plan, error)) {
        return false;
    }
    rop::ImageMeasure image;
    if (!rop::measure_image(plan.directories, plan.files, plan.blob.size(), image, error)) {
        error = "ZIP cannot be staged by QuickROP\n" + error;
        return false;
    }
    return true;
}

bool read_resource_pack(const std::string& path, const std::string& destination,
                        const std::atomic<bool>& cancel, Plan& plan, std::string& error) {
    plan = {};
    error.clear();
    const std::string dest = valid_payload_dir(
        destination.substr(destination.find_last_of('/') + 1)) ? destination :
        payload_destination(kPayloadDefaultDir);
    struct stat before{};
    if (stat(path.c_str(), &before) != 0 || !S_ISREG(before.st_mode)) {
        error = "Payload ZIP is not a regular file.";
        return false;
    }
    unzFile archive = unzOpen(path.c_str());
    if (!archive) {
        error = "Cannot open the selected payload ZIP.";
        return false;
    }
    ScopeExit archive_scope{[archive] { unzClose(archive); }};
    unz_global_info64 info{};
    if (unzGetGlobalInfo64(archive, &info) != UNZ_OK || info.number_entry > kMaxEntries) {
        error = "Resource ZIP entry count is invalid.";
        return false;
    }
    // macOS re-zips a folder, nesting the pack one level down and adding __MACOSX and
    // ._ sidecars. Strip a single wrapper folder; refuse more than one.
    const ArchivePrefix archive_prefix = archive_payload_prefix(archive);
    if (archive_prefix.too_many) {
        error = "Payload ZIP has multiple top-level folders; put the pack's files "
                "(manifest.json, hbui/, ...) at the ZIP root or in one folder.";
        return false;
    }
    plan.wrapper = archive_prefix.prefix;
    std::set<std::string> seen;
    std::vector<std::pair<std::string, std::vector<uint8_t>>> files;
    if (info.number_entry > 0 && unzGoToFirstFile(archive) != UNZ_OK) {
        error = "Cannot read resource ZIP directory.";
        return false;
    }
    for (size_t i = 0; i < info.number_entry && !cancel.load(); ++i) {
        unz_file_info64 entry{};
        if (unzGetCurrentFileInfo64(archive, &entry, nullptr, 0, nullptr, 0, nullptr, 0) != UNZ_OK ||
            entry.size_filename > 255) {
            error = "Resource ZIP has an invalid filename.";
            return false;
        }
        std::string name(entry.size_filename + 1, '\0');
        if (unzGetCurrentFileInfo64(archive, &entry, name.data(), name.size(), nullptr, 0,
                                    nullptr, 0) != UNZ_OK) {
            error = "Cannot read resource ZIP filename.";
            return false;
        }
        name.resize(entry.size_filename);
        if (name.empty() || name.back() == '/') {
            // directory entry; nothing to extract
        } else if (ignored(name)) {
            ++plan.ignored_entries;  // hidden / __MACOSX / ._ sidecar
        } else {
            std::string relative = name;
            if (!archive_prefix.prefix.empty() &&
                relative.starts_with(archive_prefix.prefix)) {
                relative = relative.substr(archive_prefix.prefix.size());
            }
            if (files.size() >= kMaxFiles) {
                error = "Too many files in ZIP\nQuickROP can write at most " +
                        std::to_string(kMaxFiles) + " files from one Resource Pack.";
                return false;
            }
            if (!safe_name(relative, dest) || !seen.insert(relative).second ||
                entry.uncompressed_size > rop::MAX_PAYLOAD_BYTES) {
                error = "Resource ZIP has unsafe, duplicate, or oversized entries.";
                return false;
            }
            std::vector<uint8_t> data;
            if (!read_entry(archive, static_cast<size_t>(entry.uncompressed_size), cancel, data)) {
                error = "Cannot extract and verify a resource ZIP entry.";
                return false;
            }
            files.emplace_back(relative, std::move(data));
        }
        if (i + 1 < info.number_entry && unzGoToNextFile(archive) != UNZ_OK) {
            error = "Resource ZIP directory ended early.";
            return false;
        }
    }
    if (cancel.load()) {
        error = "Payload ZIP extraction stopped.";
        return false;
    }
    struct stat after{};
    if (stat(path.c_str(), &after) != 0 || !same_file(before, after)) {
        error = "Payload ZIP changed during extraction.";
        return false;
    }
    for (const char* required : {"manifest.json", "content.zipe", "hbui/index.html"}) {
        if (!seen.contains(required)) {
            error = std::string("Resource ZIP is missing ") + required + ".";
            return false;
        }
    }
    const auto manifest = std::find_if(files.begin(), files.end(), [](const auto& file) {
        return file.first == "manifest.json";
    });
    if (manifest == files.end() || !valid_manifest(manifest->second)) {
        error = "Resource manifest has no header UUID.";
        return false;
    }
    // Build the global-enable record now, while the manifest iterator is still valid
    // (the sort below invalidates it).
    std::vector<uint8_t> global_json;
    if (!build_global_resource_packs(manifest->second, global_json, error)) return false;
    std::sort(files.begin(), files.end(), [](const auto& left, const auto& right) {
        return left.first < right.first;
    });
    std::set<std::string> directories{dest};
    for (const auto& [relative, data] : files) {
        const std::string save_path = dest + "/" + relative;
        std::string prefix = dest;
        size_t start = 0;
        for (size_t end = relative.find('/'); end != std::string::npos;
             end = relative.find('/', start)) {
            prefix += "/" + relative.substr(start, end - start);
            directories.insert(prefix);
            start = end + 1;
        }
        if (directories.size() > kMaxDirectories || data.size() > rop::MAX_PAYLOAD_BYTES - plan.blob.size()) {
            error = "Resource Pack exceeds its directory or payload bound.";
            return false;
        }
        const size_t offset = plan.blob.size();
        plan.blob.insert(plan.blob.end(), data.begin(), data.end());
        while (plan.blob.size() % 8 != 0) plan.blob.push_back(0);
        if (plan.blob.size() > rop::MAX_PAYLOAD_BYTES) {
            error = "Resource Pack exceeds the rooted payload bound.";
            return false;
        }
        plan.files.push_back({save_path, offset, data.size()});
    }
    // Request global activation without requiring a world-settings toggle.
    // minecraftpe/ already exists (Minecraft creates it), so this needs no new
    // directory, only the one extra file.
    const size_t global_offset = plan.blob.size();
    if (global_json.size() > rop::MAX_PAYLOAD_BYTES - plan.blob.size()) {
        error = "Resource Pack exceeds the rooted payload bound.";
        return false;
    }
    plan.blob.insert(plan.blob.end(), global_json.begin(), global_json.end());
    while (plan.blob.size() % 8 != 0) plan.blob.push_back(0);
    plan.files.push_back({"user0:/minecraftpe/global_resource_packs.json", global_offset,
                          global_json.size()});
    plan.directories.assign(directories.begin(), directories.end());
    return true;
}

}
