#include "checklist.hpp"
#include "content_stream.hpp"
#include "ldn_mitm.hpp"
#include "owned_fd.hpp"
#include "nsp_catalog.hpp"
#include "pack_plan.hpp"
#include "quickrop_json.hpp"
#include "scope_exit.hpp"
#include "sd_path.hpp"
#include "update_package.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include <minizip/unzip.h>
#include <switch.h>

namespace quickrop {
namespace {

constexpr char kPayloadDescription[] =
    "At least one valid payload ZIP must be present in sdmc:/QuickROP/.";

bool verify_entry(const std::string& path, const update::EntryLocation& location,
                  std::uint64_t size, std::string_view expected_sha256,
                  const std::atomic<bool>& cancel,
                  const std::function<void(size_t)>& on_bytes, std::string& error) {
    update::ContentStream stream;
    if (!stream.open(path, location, size, error)) return false;
    std::unique_ptr<u8, decltype(&std::free)> buffer(
        static_cast<u8*>(std::aligned_alloc(0x1000, 1024 * 1024)), &std::free);
    if (!buffer) {
        error = "Could not allocate a page-aligned NSP hash buffer.";
        return false;
    }
    Sha256Context context;
    sha256ContextCreate(&context);
    std::uint64_t hashed = 0;
    while (hashed < size) {
        if (cancel.load()) return false;
        const size_t chunk = static_cast<size_t>(
            std::min<std::uint64_t>(size - hashed, 1024 * 1024));
        if (!stream.read({buffer.get(), chunk})) {
            error = stream.error().empty() ? "could not read the update content" : stream.error();
            return false;
        }
        sha256ContextUpdate(&context, buffer.get(), chunk);
        hashed += chunk;
        if (on_bytes) on_bytes(static_cast<size_t>(hashed));
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    if (cancel.load()) return false;
    if (!stream.finish(error)) return false;
    unsigned char digest[SHA256_HASH_SIZE];
    sha256ContextGetHash(&context, digest);
    static constexpr char digits[] = "0123456789abcdef";
    std::string hex;
    hex.reserve(SHA256_HASH_SIZE * 2);
    for (unsigned char byte : digest) {
        hex.push_back(digits[byte >> 4]);
        hex.push_back(digits[byte & 0x0f]);
    }
    if (hex != expected_sha256) {
        error = "SHA-256 does not match the pinned official content";
        return false;
    }
    return true;
}

std::vector<std::string> directory_entries(const std::string& path) {
    std::vector<std::string> names;
    std::unique_ptr<DIR, decltype(&closedir)> dir(opendir(path.c_str()), closedir);
    if (!dir) return names;
    while (struct dirent* entry = readdir(dir.get())) {
        if (std::strcmp(entry->d_name, ".") == 0 || std::strcmp(entry->d_name, "..") == 0) {
            continue;
        }
        names.emplace_back(entry->d_name);
    }
    std::sort(names.begin(), names.end());
    return names;
}

bool ends_with(const std::string& value, const std::string& suffix) {
    return value.size() >= suffix.size() &&
           value.compare(value.size() - suffix.size(), suffix.size(), suffix) == 0;
}

// Launched over a game (hold-R title override), QuickROP inherits that game's program
// id, so Horizon enforces the game's control.nacp on ldnConnect and rejects the LCS
// version-match id (qlaunch's 0100000000001000) with 2203-0097. Only applet mode,
// launched from the Album, has no application nacp to enforce. Refuse it up front
// instead of failing two screens later at the share stage.
bool running_as_title_override() {
    const AppletType type = appletGetAppletType();
    return type == AppletType_Application || type == AppletType_SystemApplication;
}

struct FileCheck {
    bool ok = false;
    std::string path;
    std::string error;
    FileIdentity identity{};
};

struct UpdateCandidate {
    std::string path;
    std::string label;
    FileIdentity identity;
    update::PackageLocation location;
};

struct NspProbe {
    std::vector<update::NspMatch> matches;
    FileIdentity identity;
    std::string reason;
    std::string summary;
};

NspProbe inspect_nsp(const std::string& path) {
    OwnedFd file{open(path.c_str(), O_RDONLY)};
    struct stat before{};
    if (!file || fstat(file.get(), &before) != 0 || !S_ISREG(before.st_mode) ||
        before.st_size <= 0) {
        return {{}, {}, "not a readable regular file", {}};
    }
    std::array<uint8_t, update::kPfs0MetadataMax> header{};
    const size_t wanted = std::min<size_t>(header.size(), before.st_size);
    size_t read_bytes = 0;
    while (read_bytes < wanted) {
        const ssize_t count = read(file.get(), header.data() + read_bytes,
                                   wanted - read_bytes);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return {{}, {}, "could not read PFS0 metadata", {}};
        read_bytes += static_cast<size_t>(count);
    }
    update::NspInspection inspection = update::identify_nsp(
        {header.data(), read_bytes}, static_cast<uint64_t>(before.st_size));
    struct stat after{};
    if (fstat(file.get(), &after) != 0 ||
        !same_verified_file(identity_of(before), identity_of(after))) {
        return {{}, {}, "file changed during metadata inspection", {}};
    }
    return {std::move(inspection.matches), identity_of(after), std::move(inspection.reason),
            std::move(inspection.summary)};
}

FileCheck check_update_container(const update::PackageSpec& spec,
                                 const UpdateCandidate& candidate,
                                 const std::atomic<bool>& cancel,
                                 const std::function<void(size_t, size_t)>& on_progress) {
    OwnedFd file{open(candidate.path.c_str(), O_RDONLY)};
    struct stat before{};
    if (!file || fstat(file.get(), &before) != 0 || !S_ISREG(before.st_mode) ||
        !same_verified_file(candidate.identity, identity_of(before))) {
        return {false, candidate.path,
                "Invalid: " + sd_display(candidate.path) + " - changed after inspection"};
    }
    const u64 total_bytes = static_cast<u64>(before.st_size);
    std::unique_ptr<u8, decltype(&std::free)> probe_buffer(
        static_cast<u8*>(std::aligned_alloc(0x1000, 1024 * 1024)), &std::free);
    if (!probe_buffer) {
        return {false, candidate.path, "Could not allocate a page-aligned NSP hash buffer."};
    }
    update::MappedNspProbe probe;
    std::string error;
    if (!probe.open(candidate.path, total_bytes, error) ||
        !probe.check(0, {probe_buffer.get(),
                         std::min<std::size_t>(total_bytes, 1024 * 1024)}, error)) {
        return {false, candidate.path, error};
    }
    const u64 check_total = spec.total_size + spec.ticket.size + spec.certificate.size;
    u64 completed = 0;
    for (size_t i = 0; i < spec.content.size(); ++i) {
        const update::EntrySpec& content = spec.content[i];
        const std::string label = update::content_entry_name(
            content, i == 0, candidate.location.content[i].kind);
        const u64 base = completed;
        const bool ok = verify_entry(
            candidate.path, candidate.location.content[i], content.size, content.sha256,
            cancel,
            [&](size_t done) {
                if (on_progress) on_progress(static_cast<size_t>(base + done),
                                             static_cast<size_t>(check_total));
            },
            error);
        if (!ok) {
            if (cancel.load()) return {false, {}, "Cancelled"};
            return {false, candidate.path,
                    "Invalid: " + sd_display(candidate.path) + " - " + label + ": " + error};
        }
        completed += content.size;
    }
    for (size_t i = 0; i < 2; ++i) {
        const update::ExtentSpec& blob = i == 0 ? spec.ticket : spec.certificate;
        const update::EntryLocation& location = i == 0 ? candidate.location.ticket
                                                       : candidate.location.certificate;
        const std::string label = i == 0 ? update::ticket_entry_name()
                                         : update::certificate_entry_name();
        const u64 base = completed;
        const bool ok = verify_entry(
            candidate.path, location, blob.size, blob.sha256, cancel,
            [&](size_t done) {
                if (on_progress) on_progress(static_cast<size_t>(base + done),
                                             static_cast<size_t>(check_total));
            },
            error);
        if (!ok) {
            if (cancel.load()) return {false, {}, "Cancelled"};
            return {false, candidate.path,
                    "Invalid: " + sd_display(candidate.path) + " - " + label + ": " + error};
        }
        completed += blob.size;
    }
    struct stat after{};
    struct stat path_status{};
    if (fstat(file.get(), &after) != 0 ||
        !same_verified_file(candidate.identity, identity_of(after)) ||
        stat(candidate.path.c_str(), &path_status) != 0 ||
        !same_verified_file(candidate.identity, identity_of(path_status))) {
        return {false, candidate.path,
                "Invalid: " + sd_display(candidate.path) + " - changed while verifying"};
    }
    if (on_progress) on_progress(static_cast<size_t>(check_total),
                                 static_cast<size_t>(check_total));
    return {true, candidate.path, {}, candidate.identity};
}

PayloadInfo read_payload_info(const std::string& path) {
    PayloadInfo info;
    unzFile archive = unzOpen(path.c_str());
    if (!archive) return info;
    ScopeExit archive_scope{[archive] { unzClose(archive); }};
    const pack::ArchivePrefix manifest_prefix = pack::archive_payload_prefix(archive);
    if (!manifest_prefix.too_many &&
        unzLocateFile(archive, (manifest_prefix.prefix + "manifest.json").c_str(), 0) == UNZ_OK) {
        unz_file_info manifest{};
        if (unzGetCurrentFileInfo(archive, &manifest, nullptr, 0, nullptr, 0, nullptr, 0) ==
                UNZ_OK && manifest.uncompressed_size > 0 &&
            manifest.uncompressed_size <= 65536 && unzOpenCurrentFile(archive) == UNZ_OK) {
            std::string body(static_cast<size_t>(manifest.uncompressed_size), '\0');
            const int got = unzReadCurrentFile(archive, body.data(),
                                               static_cast<unsigned>(body.size()));
            unzCloseCurrentFile(archive);
            if (got == static_cast<int>(body.size())) {
                bool parsed = false;
                const Json root = parse_json(std::string_view(body), parsed);
                const JsonRef header = parsed ? json_field(root, "header") : JsonRef{};
                const JsonRef name_value = json_field(header, "name");
                if (name_value && name_value->get().is_string()) {
                    info.name = name_value->get().get_ref<const std::string&>();
                }
                info.version = json_triplet_version(json_field(header, "version"));
            }
        }
    }
    return info;
}

struct PayloadCheck {
    FileCheck selected;
    std::vector<std::string> paths;
    std::vector<PayloadInfo> infos;
};

PayloadCheck check_payload_zip(const ScanNotice& notice) {
    const std::vector<std::string> dirs = {"/QuickROP", "/switch/QuickROP"};
    PayloadCheck result;
    FileCheck first_error;
    std::vector<std::pair<std::string, PayloadInfo>> accepted;
    for (const auto& dir : dirs) {
        for (const auto& name : directory_entries(dir)) {
            // Skip hidden files and macOS AppleDouble sidecars (._foo.zip): they are
            // metadata, not payloads, and only produce confusing "not a ZIP" errors.
            if (!name.empty() && name[0] == '.') continue;
            if (!ends_with(name, ".zip")) continue;
            const std::string path = dir + "/" + name;
            const std::string label = "ZIP " + update::printable_log_text(sd_display(path));
            const ScanNotice stage = [&](const std::string& text) {
                if (notice) notice(label + ": " + text);
            };
            stage("Discovered.");
            std::string error;
            if (!pack::inspect_resource_pack_zip(path, error, stage)) {
                if (first_error.error.empty()) first_error = {false, path, error};
                stage("Rejected: " + update::printable_log_text(status_log(error)));
                continue;
            }
            accepted.emplace_back(path, read_payload_info(path));
            stage("Accepted for selection: required Resource Pack files are present.");
        }
    }
    if (!accepted.empty()) {
        std::sort(accepted.begin(), accepted.end(), [](const auto& left, const auto& right) {
            return left.first < right.first;
        });
        for (auto& [path, info] : accepted) {
            result.paths.push_back(std::move(path));
            result.infos.push_back(std::move(info));
        }
        result.selected = {true, result.paths.front(), {}};
    } else if (!first_error.error.empty()) {
        result.selected = first_error;
    } else {
        result.selected = {false, {}, "No payload ZIP found\n"
                           "Put a Resource Pack .zip in sdmc:/QuickROP."};
    }
    return result;
}

struct UpdateChecks {
    FileCheck first;
    FileCheck second;
};

FileCheck verify_candidate(size_t index, const UpdateCandidate& candidate,
                           const ScanProgress& progress, const std::atomic<bool>& cancel) {
    if (progress) progress(static_cast<int>(index),
                           {ScanState::Pending, "Verifying update... 0%"});
    int last_percent = 0;
    return check_update_container(update::kPackages[index], candidate, cancel,
        [&](size_t done, size_t total) {
            if (!progress || total == 0) return;
            const int current = static_cast<int>(done * 100 / total);
            if (current <= last_percent) return;
            last_percent = current;
            progress(static_cast<int>(index),
                     {ScanState::Pending, "Verifying update... " + std::to_string(current) + "%"});
        });
}

std::array<std::vector<UpdateCandidate>, 2> collect_update_candidates(
    const std::vector<std::string>& names, const ScanNotice& notice,
    const std::atomic<bool>& cancel) {
    std::array<std::vector<UpdateCandidate>, 2> candidates;
    for (const std::string& name : names) {
        if (cancel.load()) break;
        const std::string path = "/QuickROP/" + name;
        const std::string label = "sdmc:/QuickROP/" + update::printable_log_text(name);
        if (notice) notice("NSP " + label + ": examining container metadata.");
        const NspProbe probe = inspect_nsp(path);
        if (probe.matches.empty()) {
            if (notice) {
                std::string message = "NSP " + label + ": discarded - " +
                                      update::printable_log_text(probe.reason);
                if (!probe.summary.empty()) {
                    message += " [" + update::printable_log_text(probe.summary) + "]";
                }
                notice(message + ".");
            }
            continue;
        }
        for (const update::NspMatch& match : probe.matches) {
            const size_t index = match.profile;
            candidates[index].push_back({path, label, probe.identity, match.location});
            if (notice) notice("NSP " + label + ": matches Minecraft " +
                               std::string(update::kPackages[index].version) + " content (" +
                               (match.location.compressed() ? "compressed" : "uncompressed") +
                               ").");
        }
    }
    for (auto& group : candidates) {
        update::prefer_uncompressed(group, [](const UpdateCandidate& candidate)
                                               -> const update::PackageLocation& {
            return candidate.location;
        });
    }
    return candidates;
}

void verify_update_group(size_t index, const std::vector<UpdateCandidate>& candidates,
                         FileCheck& selected, const ScanEvents& events,
                         const std::atomic<bool>& cancel) {
    for (size_t i = 0; i < candidates.size() && !cancel.load(); ++i) {
        const UpdateCandidate& candidate = candidates[i];
        if (events.found) events.found(static_cast<int>(index), candidate.label);
        if (events.notice) events.notice("NSP " + candidate.label +
            ": checking pinned Minecraft " +
            std::string(update::kPackages[index].version) + " content.");
        const FileCheck attempt = verify_candidate(index, candidate, events.progress, cancel);
        if (cancel.load()) return;
        if (attempt.ok) {
            selected = attempt;
            if (events.notice) events.notice("NSP " + candidate.label +
                ": verified Minecraft " +
                std::string(update::kPackages[index].version) + " update.");
            if (events.progress) events.progress(static_cast<int>(index),
                                                 {ScanState::Passed, "Verified update"});
            for (size_t skipped = i + 1; skipped < candidates.size(); ++skipped) {
                if (events.notice) events.notice("NSP " + candidates[skipped].label +
                                                ": skipped - update already selected.");
            }
            return;
        }
        if (events.notice) events.notice("NSP " + candidate.label + ": discarded - " +
            update::printable_log_text(attempt.error));
        if (events.found) events.found(static_cast<int>(index), {});
        selected.error = "No verified " + std::string(update::kPackages[index].version) +
            " update found\nCheck the NSP log for discarded files.";
    }
    if (events.progress && !cancel.load()) {
        events.progress(static_cast<int>(index), {ScanState::Failed, selected.error});
    }
}

UpdateChecks check_updates(const ScanEvents& events, const std::atomic<bool>& cancel) {
    UpdateChecks checks;
    checks.first.error =
        "No 1.18.12 update found\nPut an official .nsp or .nsz in sdmc:/QuickROP.";
    checks.second.error =
        "No 1.26.62 update found\nPut an official .nsp or .nsz in sdmc:/QuickROP.";
    if (events.progress) {
        events.progress(0, {ScanState::Pending, "Searching sdmc:/QuickROP for updates..."});
        events.progress(1, {ScanState::Pending, "Searching sdmc:/QuickROP for updates..."});
    }
    const auto names = update::candidate_names(directory_entries("/QuickROP"));
    if (names.empty() && events.notice) {
        events.notice("NSP scan: no .nsp or .nsz files in sdmc:/QuickROP.");
    }
    if (names.size() > 256) {
        checks.first.error = checks.second.error =
            "Too many updates\nKeep at most 256 .nsp or .nsz files in sdmc:/QuickROP.";
        if (events.progress && !cancel.load()) {
            events.progress(0, {ScanState::Failed, checks.first.error});
            events.progress(1, {ScanState::Failed, checks.second.error});
        }
        return checks;
    }
    const auto candidates = collect_update_candidates(names, events.notice, cancel);
    update::run_update_checks([&](size_t index) {
        FileCheck& selected = index == 0 ? checks.first : checks.second;
        verify_update_group(index, candidates[index], selected, events, cancel);
    });
    return checks;
}

struct SystemCheck {
    bool ready = false;
    std::string status;
};

ScanState finish_system_check(SystemCheck& result, const std::string& error) {
    result.status = result.ready ? "Checks passed" : error;
    return result.ready ? ScanState::Passed : ScanState::Failed;
}

SystemCheck check_system(const ScanProgress& publish, const std::atomic<bool>& cancel,
                         delivery::SigningMaterial& signer) {
    SystemCheck result;
    if (cancel.load()) return result;
    publish(3, {ScanState::Pending, "Checking system..."});
    if (running_as_title_override()) {
        result.status = "Can't run as title override - launch from the Album";
        publish(3, {ScanState::Failed, result.status});
        return result;
    }
    std::string error;
    bool mitm_registered = false;
    if (!read_ldn_mitm_registration(mitm_registered, error)) {
        result.status = error;
        publish(3, {ScanState::Failed, result.status});
        return result;
    }
    if (mitm_registered) {
        result.status = std::string(kLdnMitmMustDisable);
        publish(3, {ScanState::Failed, result.status});
        return result;
    }
    result.ready = delivery::load_running_firmware(signer, cancel,
        [&](const std::string& status) { publish(3, {ScanState::Pending, status}); }, error);
    const ScanState state = finish_system_check(result, error);
    if (!cancel.load()) publish(3, {state, result.status});
    return result;
}

PrereqResult completed_prerequisites(const UpdateChecks& checks, const PayloadCheck& payload,
                                     const SystemCheck& system) {
    PrereqResult result = pending_prerequisites();
    const FileCheck updates[] = {checks.first, checks.second};
    for (int i = 0; i < 2; ++i) {
        const FileCheck& checked = updates[i];
        result.items[i].ok = checked.ok;
        result.items[i].pending = false;
        result.items[i].status_is_error = !checked.ok;
        result.items[i].status = checked.ok ? "Verified update" : status_ui(checked.error);
        if (checked.ok) result.items[i].description = "Found: " +
            update::printable_log_text(sd_display(checked.path));
    }
    result.update_11812_path = checks.first.ok ? checks.first.path : std::string{};
    result.update_12662_path = checks.second.ok ? checks.second.path : std::string{};
    result.update_11812_identity = checks.first.ok ? checks.first.identity : FileIdentity{};
    result.update_12662_identity = checks.second.ok ? checks.second.identity : FileIdentity{};
    result.payload_zip_paths = payload.paths;
    result.payload_zip_infos = payload.infos;
    result.payload_zip_path = payload.paths.empty() ? std::string{} : payload.paths.front();
    result.items[2].ok = payload.selected.ok;
    result.items[2].pending = false;
    result.items[2].status_is_error = !payload.selected.ok;
    result.items[2].status = payload_zip_status(payload.paths.size());
    result.firmware_ready = system.ready;
    result.items[3].ok = system.ready;
    result.items[3].pending = false;
    result.items[3].status_is_error = !system.ready;
    result.items[3].status = system.status;
    return result;
}

} // namespace

PayloadScan scan_payload_zips(const ScanNotice& notice) {
    const PayloadCheck payload = check_payload_zip(notice);
    PayloadScan scan;
    scan.paths = payload.paths;
    scan.infos = payload.infos;
    scan.ok = payload.selected.ok;
    scan.status = payload_zip_status(payload.paths.size());
    scan.description = kPayloadDescription;
    scan.selected_path = payload.paths.empty() ? std::string{} : payload.paths.front();
    return scan;
}

PrereqResult pending_prerequisites() {
    PrereqResult result;
    result.items = {
        {"Minecraft 1.18.12 update", "Official .nsp or .nsz under sdmc:/QuickROP", false,
         true, "Checking...", false},
        {"Minecraft 1.26.62 update", "Official .nsp or .nsz under sdmc:/QuickROP", false,
         true, "Checking...", false},
        {"QuickROP payload ZIP", kPayloadDescription, false, true, "Checking...", false},
        {"System check", "Firmware signing, applet mode, and unmodified game LDN",
         false, true, "Checking...", false},
    };
    return result;
}

PrereqResult scan_prerequisites(const ScanEvents& events, const std::atomic<bool>& cancel,
                                delivery::SigningMaterial& signer) {
    if (cancel.load()) return pending_prerequisites();
    std::mutex progress_mutex;
    const ScanProgress publish = [&](int index, const PrereqScanUpdate& update) {
        if (!events.progress || cancel.load()) return;
        std::lock_guard<std::mutex> lock(progress_mutex);
        if (!cancel.load()) events.progress(index, update);
    };
    const ScanNotice notice = [&](const std::string& message) {
        if (!events.notice || cancel.load()) return;
        std::lock_guard<std::mutex> lock(progress_mutex);
        if (!cancel.load()) events.notice(message);
    };
    const ScanFound found = [&](int index, const std::string& path) {
        if (!events.found || cancel.load()) return;
        std::lock_guard<std::mutex> lock(progress_mutex);
        if (!cancel.load()) events.found(index, path);
    };
    UpdateChecks updates;
    PayloadCheck payload;
    SystemCheck system;
    std::jthread update_worker([&]() {
        updates = check_updates({publish, notice, found}, cancel);
    });
    std::jthread zip_worker([&]() {
        if (cancel.load()) return;
        publish(2, {ScanState::Pending, "Checking ZIP archive..."});
        payload = check_payload_zip(notice);
        if (!cancel.load()) {
            const ScanState state = payload.selected.ok ? ScanState::Passed : ScanState::Failed;
            publish(2, {state, payload_zip_status(payload.paths.size())});
        }
    });
    std::jthread firmware_worker([&]() {
        system = check_system(publish, cancel, signer);
    });
    update_worker.join();
    zip_worker.join();
    firmware_worker.join();
    return cancel.load() ? pending_prerequisites() :
                           completed_prerequisites(updates, payload, system);
}

} // namespace quickrop
