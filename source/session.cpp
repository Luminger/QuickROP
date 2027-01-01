#include "session.hpp"
#include "debugger_session.hpp"
#include "sd_path.hpp"

#include <algorithm>
#include <iterator>
#include <string_view>
#include <utility>

namespace quickrop {
namespace {

constexpr bool can_share_11812(backend::MinecraftSupport version) {
    return version == backend::MinecraftSupport::OlderThan11812;
}

constexpr bool can_scan_for_exploit(backend::MinecraftSupport version) {
    return version == backend::MinecraftSupport::Unknown ||
           version == backend::MinecraftSupport::OlderThan11812 ||
           version == backend::MinecraftSupport::Exact11812;
}

constexpr bool can_share_12662(backend::MinecraftSupport version) {
    return version == backend::MinecraftSupport::OlderThan11812 ||
           version == backend::MinecraftSupport::Exact11812 ||
           version == backend::MinecraftSupport::Between;
}

backend::PeerSummary summarize(const backend::LdnPeer& peer) {
    return {peer.mac, peer.ip, peer.display_name, peer.minecraft_version,
            peer.minecraft_support, peer.kind};
}

constexpr std::string_view stage_name(StageKind kind) {
    switch (kind) {
        case StageKind::Share11812: return "share-11812";
        case StageKind::Exploit11812: return "exploit-11812";
        case StageKind::Share12662: return "share-12662";
    }
    return "unknown";
}

} // namespace

Session::~Session() {
    cancel_worker(std::nullopt);
    cancel_checklist_scan();
    cancel_target_scan();
}

void Session::initialize_prerequisites() {
    prereqs_ = pending_prerequisites();
    scan_live_ = prereqs_;
}

void Session::begin_checklist_scan() {
    {
        std::lock_guard<std::mutex> lock(checklist_mutex_);
        item_logged_ = {};
        prereqs_ = pending_prerequisites();
        scan_live_ = prereqs_;
        ++checklist_revision_;
        scan_worker_.request(ChecklistTask::Prerequisites);
    }
    log_.append("Checking prerequisites...", false);
}

void Session::run_checklist(ChecklistTask task, const std::atomic<bool>& cancel) {
    if (task == ChecklistTask::Prerequisites) run_prerequisites(cancel);
    else run_payload_scan(cancel);
}

void Session::run_prerequisites(const std::atomic<bool>& cancel) {
    const ScanProgress progress = [this, &cancel](int item_index,
                                                  const PrereqScanUpdate& update) {
        if (item_index < 0 || cancel.load()) return;
        std::string title;
        bool announce_start = false;
        {
            std::lock_guard<std::mutex> lock(checklist_mutex_);
            if (cancel.load() || item_index >= static_cast<int>(scan_live_.items.size())) return;
            auto& item = scan_live_.items[item_index];
            apply_scan_update(item, update);
            title = item.title;
            ++checklist_revision_;
            if (item.pending && item_index < static_cast<int>(item_logged_.size()) &&
                !item_logged_[item_index]) {
                item_logged_[item_index] = true;
                announce_start = true;
            }
        }
        if (cancel.load()) return;
        if (announce_start) log_.append(title + ": started", false);
        if (update.state != ScanState::Pending &&
            !(item_index == 2 && update.state == ScanState::Passed)) {
            log_.append(title + ": " + status_log(update.status),
                        update.state == ScanState::Failed);
        }
    };
    const ScanFound found = [this, &cancel](int item_index, const std::string& path) {
        if (item_index < 0 || item_index > 1 || cancel.load()) return;
        std::lock_guard<std::mutex> lock(checklist_mutex_);
        if (cancel.load() || scan_live_.items.size() <= static_cast<size_t>(item_index)) return;
        scan_live_.items[item_index].description = path.empty() ?
            "Official .nsp under sdmc:/QuickROP" : "Found: " + path;
        ++checklist_revision_;
    };
    PrereqResult result = scan_prerequisites(
        {progress, [this](const std::string& message) { log_.append(message, false); }, found},
        cancel, firmware_signer_);
    std::lock_guard<std::mutex> lock(checklist_mutex_);
    if (!cancel.load()) {
        scan_live_ = std::move(result);
        ++checklist_revision_;
    }
}

void Session::run_payload_scan(const std::atomic<bool>& cancel) {
    const PayloadScan scan = scan_payload_zips([this, &cancel](const std::string& message) {
        if (!cancel.load()) log_.append(message, false);
    });
    if (cancel.load()) return;
    {
        std::lock_guard<std::mutex> lock(checklist_mutex_);
        if (cancel.load() || scan_live_.items.size() <= 2) return;
        scan_live_.payload_zip_paths = scan.paths;
        scan_live_.payload_zip_infos = scan.infos;
        auto& item = scan_live_.items[2];
        item.ok = scan.ok;
        item.pending = false;
        item.status_is_error = !scan.ok;
        item.status = scan.status;
        item.description = scan.description;
        const bool kept = std::find(scan.paths.begin(), scan.paths.end(),
                                    scan_live_.payload_zip_path) != scan.paths.end();
        if (!kept) scan_live_.payload_zip_path = scan.selected_path;
        ++checklist_revision_;
    }
    log_.append(scan.ok ? "Payload ZIP scan complete." :
                "Payload ZIP scan: " + status_log(scan.status), !scan.ok);
}

void Session::cancel_checklist_scan() {
    scan_worker_.stop();
}

void Session::sync_checklist() {
    std::unique_lock<std::mutex> lock(checklist_mutex_, std::try_to_lock);
    if (!lock.owns_lock() || checklist_seen_revision_ == checklist_revision_) return;
    prereqs_ = scan_live_;
    checklist_seen_revision_ = checklist_revision_;
}

void Session::refresh_payload_zips() {
    std::lock_guard<std::mutex> lock(checklist_mutex_);
    if (scan_live_.items.size() <= 2) return;
    scan_live_.items[2].pending = true;
    scan_live_.items[2].status = "Checking ZIP archive...";
    ++checklist_revision_;
    scan_worker_.request(ChecklistTask::Payloads);
}

void Session::start_target_scan(ScanMode mode) {
    cancel_target_scan();
    target_cancel_.store(false);
    target_scanning_.store(true);
    {
        std::lock_guard<std::mutex> lock(target_mutex_);
        target_live_.clear();
        target_live_error_.clear();
    }
    target_peers_.clear();
    peer_summaries_.clear();
    peer_seen_.clear();
    target_error_.clear();
    if (mode == ScanMode::Exploit) operations_.set_exploit_searching();
    exploit_host_.reset();
    exploit_seen_version_.clear();
    exploit_host_matched_ = false;
    target_worker_ = std::jthread([this]() {
        std::string error;
        auto update = [this](const std::vector<backend::LdnPeer>& peers) {
            std::lock_guard<std::mutex> lock(target_mutex_);
            target_live_ = peers;
        };
        const bool scanned = backend::scan_ldn_peers(target_cancel_, update, error,
            [this](const std::string& message, bool failed) { log_.append(message, failed); });
        if (!scanned && !error.empty() && !target_cancel_.load()) {
            log_.append("Target scan: " + error, true);
        }
        {
            std::lock_guard<std::mutex> lock(target_mutex_);
            target_live_error_ = error;
        }
        target_scanning_.store(false);
    });
}

void Session::cancel_target_scan() {
    target_cancel_.store(true);
    if (target_worker_.joinable()) target_worker_.join();
    target_scanning_.store(false);
}

ScanUpdate Session::sync_target_scan(ScanMode mode, std::uint32_t now_ms) {
    if (mode == ScanMode::Exploit && operations_.running()) return {};
    std::vector<backend::LdnPeer> latest;
    {
        std::lock_guard<std::mutex> lock(target_mutex_);
        latest = target_live_;
        if (!target_live_error_.empty()) target_error_ = target_live_error_;
    }
    if (!target_scanning_.load() && target_worker_.joinable()) target_worker_.join();
    if (mode == ScanMode::Exploit) {
        if (!target_error_.empty() &&
            operations_.exploit().state == ExploitStageState::Searching) {
            operations_.fail(StageKind::Exploit11812);
        }
        sync_exploit_scan(latest);
        return {false, exploit_host_.has_value()};
    }
    constexpr std::uint32_t kPeerGraceMs = 30'000;
    for (const auto& peer : latest) peer_seen_[peer.mac] = now_ms;
    std::vector<backend::LdnPeer> ordered;
    for (const auto& old : target_peers_) {
        const auto it = std::find_if(latest.begin(), latest.end(), [&](const auto& peer) {
            return peer.mac == old.mac;
        });
        if (it != latest.end()) {
            ordered.push_back(*it);
        } else {
            const auto seen = peer_seen_.find(old.mac);
            if (seen != peer_seen_.end() && now_ms - seen->second < kPeerGraceMs)
                ordered.push_back(old);
        }
    }
    for (const auto& peer : latest) {
        const auto it = std::find_if(ordered.begin(), ordered.end(), [&](const auto& old) {
            return old.mac == peer.mac;
        });
        if (it == ordered.end()) ordered.push_back(peer);
    }
    for (auto it = peer_seen_.begin(); it != peer_seen_.end();) {
        it = now_ms - it->second >= kPeerGraceMs ? peer_seen_.erase(it) : std::next(it);
    }
    const bool first_results = target_peers_.empty() && !ordered.empty();
    target_peers_ = std::move(ordered);
    peer_summaries_.clear();
    peer_summaries_.reserve(target_peers_.size());
    for (const auto& peer : target_peers_) peer_summaries_.push_back(summarize(peer));
    const auto selected = std::find_if(target_peers_.begin(), target_peers_.end(),
        [&](const auto& peer) { return target_ && peer.mac == target_->mac; });
    if (selected != target_peers_.end()) {
        if (target_->minecraft_version != selected->minecraft_version ||
            target_->kind != selected->kind) operations_.reset_all();
        target_ = *selected;
        target_summary_ = summarize(*selected);
    }
    return {first_results, false};
}

void Session::sync_exploit_scan(const std::vector<backend::LdnPeer>& peers) {
    if (operations_.exploit().state != ExploitStageState::Searching) return;
    const bool previously_matched = exploit_host_matched_;
    const std::string previous_version = exploit_seen_version_;
    exploit_host_.reset();
    exploit_host_matched_ = false;
    exploit_seen_version_.clear();
    constexpr s64 kMinecraftId = 0x0100D71004694000LL;
    for (const auto& peer : peers) {
        if (peer.network.network_id.intent_id.local_communication_id != kMinecraftId ||
            !target_ || peer.mac != target_->mac) continue;
        exploit_host_matched_ = true;
        const size_t size = std::min<size_t>(peer.network.advertise_data_size,
                                              sizeof(peer.network.advertise_data));
        exploit_seen_version_ = backend::advertised_game_version(
            {peer.network.advertise_data, size});
        if (exploit_seen_version_.empty()) exploit_seen_version_ = "unavailable";
        if (!previously_matched || previous_version != exploit_seen_version_) {
            log_.append("Selected Minecraft LDN game host advertises " +
                        exploit_seen_version_ + ".", false);
        }
        if (!backend::verified_exploit_host(peer, target_->mac)) {
            target_error_ = "Selected Minecraft game host advertises " +
                exploit_seen_version_ + "; Minecraft 1.18.12 is required.";
            log_.append(target_error_, true);
            target_cancel_.store(true);
            operations_.fail(StageKind::Exploit11812);
            break;
        }
        if (target_scanning_.load()) exploit_host_ = peer;
        break;
    }
    operations_.set_exploit_host_found(exploit_host_.has_value());
}

bool Session::choose_payload_zip(const std::string& path) {
    std::lock_guard<std::mutex> lock(checklist_mutex_);
    if (!scan_live_.choose_payload_zip(path)) return false;
    prereqs_ = scan_live_;
    checklist_seen_revision_ = ++checklist_revision_;
    return true;
}

void Session::note_payload_selection(const std::string& destination) {
    std::string zip;
    {
        std::lock_guard<std::mutex> lock(checklist_mutex_);
        zip = prereqs_.payload_zip_path;
    }
    if (zip.empty()) return;
    log_.append("Selected ZIP: " + sd_display(zip) + "; save directory: " +
                destination + "/", false);
}

bool Session::choose_target(const std::string& mac) {
    const auto it = std::find_if(target_peers_.begin(), target_peers_.end(),
                                 [&](const auto& peer) { return peer.mac == mac; });
    if (it == target_peers_.end()) return false;
    const bool changed = target_ && (target_->mac != mac ||
        target_->minecraft_version != it->minecraft_version || target_->kind != it->kind);
    if (changed) {
        operations_.reset_all();
        exploit_host_.reset();
        exploit_host_matched_ = false;
        exploit_seen_version_.clear();
    }
    target_ = *it;
    target_summary_ = summarize(*it);
    return changed;
}

bool Session::refresh_selected_target() {
    if (!target_) return false;
    const auto it = std::find_if(target_peers_.begin(), target_peers_.end(),
        [&](const auto& peer) { return peer.mac == target_->mac; });
    if (it == target_peers_.end()) return false;
    if (target_->minecraft_version != it->minecraft_version || target_->kind != it->kind)
        operations_.reset_all();
    target_ = *it;
    target_summary_ = summarize(*it);
    return true;
}

BusinessSnapshot Session::snapshot() const {
    BusinessSnapshotFields snapshot;
    snapshot.prerequisites_ = prereqs_;
    snapshot.target_ = target_summary_;
    snapshot.peers_ = peer_summaries_;
    snapshot.target_error_ = target_error_;
    snapshot.exploit_version_ = exploit_seen_version_;
    snapshot.exploit_host_matched_ = exploit_host_matched_;
    snapshot.target_scanning_ = target_scanning_.load();
    snapshot.stages_ = operations_.snapshot();
    snapshot.flow_options_ = {
        target_ ? route_for_version(target_->minecraft_support) : EntryRoute::Share11812};
    return BusinessSnapshot{std::move(snapshot)};
}

bool Session::ready_to_start(StageKind kind) const {
    if (stage_block(target_summary_, kind) != StageBlock::None || operations_.running())
        return false;
    if (kind == StageKind::Exploit11812) {
        return operations_.stage_state(kind) == StageState::Ready && target_ && exploit_host_ &&
               backend::verified_exploit_host(*exploit_host_, target_->mac);
    }
    return operations_.stage_state(kind) == StageState::Idle;
}

void Session::start_worker(StageKind kind, const std::string& destination) {
    if (!ready_to_start(kind)) return;
    if (kind == StageKind::Exploit11812) {
        cancel_target_scan();
    }
    cancel_.store(false);
    if (kind == StageKind::Exploit11812 && !log_.healthy()) {
        operations_.fail(kind);
        log_.append("SD-card log is unavailable; the exploit needs it.", true);
        return;
    }
    const auto& target = kind == StageKind::Exploit11812 ? exploit_host_ : target_;
    log_.append(std::string("Stage ") + std::string(stage_name(kind)) + " to " +
                  (target ? target->mac : "unknown"), false);
    const OperationId operation = kind == StageKind::Exploit11812 ?
        operations_.begin_exploit() : operations_.begin_share(kind);
    if (operation == 0) return;
    PrereqResult files = prereqs_;
    std::optional<backend::LdnPeer> target_copy = target;
    if (kind == StageKind::Exploit11812) exploit_host_.reset();
    worker_ = std::jthread([this, kind, operation, files = std::move(files),
                           target = std::move(target_copy), destination] {
        run_stage(kind, operation, files, target, destination);
    });
}

void Session::run_stage(StageKind kind, OperationId operation, PrereqResult files,
                        std::optional<backend::LdnPeer> target, std::string destination) {
    auto log = [this](const std::string& message, bool error) {
        log_.append(message, error);
    };
    auto trace = [this](const std::string& message) {
        if (debugger::game_frame_trace_milestone(message)) {
            log_.append("Debugger: " + message, false);
        }
    };
    auto share_event = [this, kind, operation](backend::ShareEvent event) {
        switch (event) {
            case backend::ShareEvent::GroupFound:
                operations_.share_event(kind, operation, ShareStageState::CheckingVersion);
                break;
            case backend::ShareEvent::VersionChecked:
                operations_.share_event(kind, operation, ShareStageState::Waiting);
                break;
            case backend::ShareEvent::LobbyJoined:
                operations_.share_event(kind, operation, ShareStageState::Waiting);
                break;
            case backend::ShareEvent::TransferStarted:
                operations_.share_event(kind, operation, ShareStageState::Transferring);
                break;
            case backend::ShareEvent::AwaitingConfirmation:
                operations_.share_event(kind, operation, ShareStageState::Confirming);
                break;
            case backend::ShareEvent::Complete:
                operations_.share_event(kind, operation, ShareStageState::Complete);
                break;
        }
    };
    auto on_progress = [this, kind, operation](std::uint64_t sent, std::uint64_t total,
                                                std::uint64_t elapsed_ms) {
        operations_.share_progress(kind, operation, {sent, total, elapsed_ms});
    };
    auto on_phase = [this, operation](int completed) {
        operations_.exploit_phase(operation, completed);
    };
    auto on_payload_progress = [this, operation](size_t done, size_t total) {
        operations_.exploit_staging_progress(operation, done, total);
    };
    bool ok = false;
    if (kind == StageKind::Share11812) {
        ok = backend::share_update(files, firmware_signer_, "1.18.12", target,
                                   log, cancel_, share_event, on_progress);
    } else if (kind == StageKind::Share12662) {
        ok = backend::share_update(files, firmware_signer_, "1.26.62", target,
                                   log, cancel_, share_event, on_progress);
    } else if (kind == StageKind::Exploit11812) {
        ok = backend::run_exploit(files, target, destination, log, trace, {}, cancel_,
                                  on_phase, on_payload_progress);
    }
    const bool cancelled = cancel_.load();
    operations_.finish(kind, operation, ok, cancelled);
    log_.append(ok ? "Stage finished." :
                  cancelled ? "Stage stopped." : "Stage stopped with an error.", !ok);
}

void Session::cancel_worker(std::optional<StageKind> kind) {
    if (kind) operations_.stop(*kind);
    else {
        operations_.stop(StageKind::Share11812);
        operations_.stop(StageKind::Exploit11812);
        operations_.stop(StageKind::Share12662);
    }
    cancel_.store(true);
    if (worker_.joinable()) worker_.join();
}

bool Session::restart_stage(StageKind kind) {
    if (stage_block(target_summary_, kind) != StageBlock::None) return false;
    cancel_worker(kind);
    cancel_target_scan();
    operations_.reset(kind);
    if (kind == StageKind::Exploit11812) {
        exploit_host_.reset();
        start_target_scan(ScanMode::Exploit);
    }
    return true;
}

} // namespace quickrop
