#pragma once

#include "backend.hpp"
#include "business.hpp"
#include "log_store.hpp"
#include "stage_operations.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace quickrop {

class Session final : public BusinessSession {
public:
    explicit Session(LogStore& log)
        : log_(log), scan_worker_([this](ChecklistTask task, const std::atomic<bool>& cancel) {
              run_checklist(task, cancel);
          }) {}
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    BusinessSnapshot snapshot() const override;
    std::optional<WorkerDone> consume_worker_done() override {
        return operations_.consume_worker_done();
    }
    void forget_worker_event() override { operations_.forget_worker_event(); }

    void initialize_prerequisites() override;
    void begin_checklist_scan() override;
    void cancel_checklist_scan() override;
    void sync_checklist() override;
    void refresh_payload_zips() override;
    bool choose_payload_zip(const std::string& path) override;
    void note_payload_selection(const std::string& destination) override;
    bool choose_target(const std::string& mac) override;
    bool refresh_selected_target() override;
    void start_target_scan(ScanMode mode) override;
    void cancel_target_scan() override;
    ScanUpdate sync_target_scan(ScanMode mode, std::uint32_t now_ms) override;
    bool ready_to_start(StageKind stage) const override;
    void start_worker(StageKind stage, const std::string& destination) override;
    void cancel_worker(std::optional<StageKind> stage) override;
    bool restart_stage(StageKind stage) override;
    void request_stop() override { cancel_.store(true); }

private:
    void run_checklist(ChecklistTask task, const std::atomic<bool>& cancel);
    void run_prerequisites(const std::atomic<bool>& cancel);
    void run_payload_scan(const std::atomic<bool>& cancel);
    void sync_exploit_scan(const std::vector<backend::LdnPeer>& peers);
    void run_stage(StageKind kind, OperationId operation, PrereqResult files,
                   std::optional<backend::LdnPeer> target, std::string destination);
    LogStore& log_;
    PrereqResult prereqs_;
    delivery::SigningMaterial firmware_signer_;
    std::optional<backend::LdnPeer> target_;
    std::optional<backend::PeerSummary> target_summary_;
    std::optional<backend::LdnPeer> exploit_host_;
    std::string exploit_seen_version_;
    bool exploit_host_matched_ = false;
    StageOperations operations_;
    std::mutex checklist_mutex_;
    PrereqResult scan_live_;
    std::size_t checklist_revision_ = 0;
    std::size_t checklist_seen_revision_ = 0;
    ChecklistWorker scan_worker_;
    std::array<bool, 8> item_logged_{};
    std::jthread worker_;
    std::atomic<bool> cancel_{false};
    std::jthread target_worker_;
    std::atomic<bool> target_cancel_{false};
    std::atomic<bool> target_scanning_{false};
    std::mutex target_mutex_;
    std::vector<backend::LdnPeer> target_live_;
    std::vector<backend::LdnPeer> target_peers_;
    std::vector<backend::PeerSummary> peer_summaries_;
    std::map<std::string, std::uint32_t> peer_seen_;
    std::string target_live_error_;
    std::string target_error_;
};

}
