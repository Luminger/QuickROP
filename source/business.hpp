#pragma once

#include "checklist.hpp"
#include "peer_summary.hpp"
#include "screen_flow.hpp"
#include "stage_state.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace quickrop {

struct ScanUpdate {
    bool first_results = false;
    bool host_ready = false;
};

inline StageBlock stage_block(const std::optional<backend::PeerSummary>& target, StageKind kind) {
    if (!target) return StageBlock::NoTarget;
    const auto support = target->minecraft_support;
    const bool version_match = target->kind == backend::GroupKind::Update;
    switch (kind) {
        case StageKind::Share11812:
            if (support == backend::MinecraftSupport::OlderThan11812 ||
                (version_match && support == backend::MinecraftSupport::Unknown))
                return StageBlock::None;
            if (support == backend::MinecraftSupport::Exact11812)
                return StageBlock::Already11812;
            if (support == backend::MinecraftSupport::Unknown)
                return StageBlock::Unknown11812;
            return StageBlock::TooNew11812;
        case StageKind::Exploit11812:
            return support == backend::MinecraftSupport::Unknown ||
                   support == backend::MinecraftSupport::OlderThan11812 ||
                   support == backend::MinecraftSupport::Exact11812 ?
                StageBlock::None : StageBlock::Needs11812;
        case StageKind::Share12662:
            if (support == backend::MinecraftSupport::OlderThan11812 ||
                support == backend::MinecraftSupport::Exact11812 ||
                support == backend::MinecraftSupport::Between ||
                (version_match && support == backend::MinecraftSupport::Unknown))
                return StageBlock::None;
            if (support == backend::MinecraftSupport::Exact12662)
                return StageBlock::Already12662;
            if (support == backend::MinecraftSupport::Unknown)
                return StageBlock::Unknown12662;
            return StageBlock::TooNew12662;
    }
    return StageBlock::NoTarget;
}

struct BusinessSnapshotFields {
    PrereqResult prerequisites_;
    std::optional<backend::PeerSummary> target_;
    std::vector<backend::PeerSummary> peers_;
    std::string target_error_;
    std::string exploit_version_;
    bool exploit_host_matched_ = false;
    bool target_scanning_ = false;
    StageOperationsSnapshot stages_{};
    FlowOptions flow_options_{};
};

class BusinessSnapshot {
public:
    explicit BusinessSnapshot(BusinessSnapshotFields fields) : fields_(std::move(fields)) {
        if (fields_.flow_options_.route != EntryRoute::Share11812 && !fields_.target_) {
            std::fputs("Business snapshot has flow options without the required selection.\n",
                       stderr);
            std::abort();
        }
    }
    const PrereqResult& prerequisites() const { return fields_.prerequisites_; }
    const std::optional<backend::PeerSummary>& target() const { return fields_.target_; }
    const std::vector<backend::PeerSummary>& peers() const { return fields_.peers_; }
    const std::string& target_error() const { return fields_.target_error_; }
    const std::string& exploit_version() const { return fields_.exploit_version_; }
    bool exploit_host_matched() const { return fields_.exploit_host_matched_; }
    bool target_scanning() const { return fields_.target_scanning_; }
    bool running() const { return fields_.stages_.running; }
    bool exploit_succeeded() const { return fields_.stages_.exploit.succeeded; }
    const ShareStageSnapshot& share_stage(StageKind kind) const {
        return fields_.stages_.shares[static_cast<std::size_t>(stage_index(kind))];
    }
    const ExploitStageSnapshot& exploit_stage() const { return fields_.stages_.exploit; }
    StageState stage_state(StageKind kind) const {
        if (kind == StageKind::Exploit11812)
            return presentation_state(fields_.stages_.exploit.state);
        return presentation_state(share_stage(kind).state);
    }
    StageBlock eligibility(StageKind kind) const { return stage_block(fields_.target_, kind); }
    FlowOptions flow_options() const { return fields_.flow_options_; }

private:
    BusinessSnapshotFields fields_;
};

class BusinessSession {
public:
    virtual ~BusinessSession() = default;

    virtual BusinessSnapshot snapshot() const = 0;
    virtual std::optional<WorkerDone> consume_worker_done() = 0;
    virtual void forget_worker_event() = 0;

    virtual void initialize_prerequisites() = 0;
    virtual void begin_checklist_scan() = 0;
    virtual void cancel_checklist_scan() = 0;
    virtual void sync_checklist() = 0;
    virtual void refresh_payload_zips() = 0;
    virtual bool choose_payload_zip(const std::string& path) = 0;
    virtual void note_payload_selection(const std::string& destination) = 0;
    virtual bool choose_target(const std::string& mac) = 0;
    virtual bool refresh_selected_target() = 0;
    virtual void start_target_scan(ScanMode mode) = 0;
    virtual void cancel_target_scan() = 0;
    virtual ScanUpdate sync_target_scan(ScanMode mode, std::uint32_t now_ms) = 0;
    virtual bool ready_to_start(StageKind stage) const = 0;
    virtual void start_worker(StageKind stage, const std::string& destination) = 0;
    virtual void cancel_worker(std::optional<StageKind> stage) = 0;
    virtual bool restart_stage(StageKind stage) = 0;
    virtual void request_stop() = 0;
};

} // namespace quickrop
