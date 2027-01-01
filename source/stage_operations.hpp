#pragma once

#include "stage_state.hpp"

#include <array>
#include <cstdint>
#include <mutex>
#include <optional>

namespace quickrop {

class StageOperations {
public:
    StageOperationsSnapshot snapshot() const;
    ShareStageSnapshot share(StageKind kind) const;
    ExploitStageSnapshot exploit() const;
    StageState stage_state(StageKind kind) const;
    bool running() const;
    std::optional<WorkerDone> consume_worker_done();
    void forget_worker_event();

    OperationId begin_share(StageKind kind);
    OperationId begin_exploit();
    void set_exploit_searching();
    void set_exploit_host_found(bool found);
    void share_event(StageKind kind, OperationId operation, ShareStageState state);
    void share_progress(StageKind kind, OperationId operation, TransferSnapshot transfer);
    void exploit_phase(OperationId operation, int completed);
    void exploit_staging_progress(OperationId operation, std::uint64_t done,
                                  std::uint64_t total);
    void finish(StageKind kind, OperationId operation, bool ok, bool cancelled);
    void fail(StageKind kind);
    void stop(StageKind kind);
    void reset(StageKind kind);
    void reset_all();

private:
    bool running_locked() const;
    mutable std::mutex mutex_;
    std::array<ShareStageSnapshot, 3> share_{};
    ExploitStageSnapshot exploit_{};
    OperationId next_operation_ = 0;
    std::optional<WorkerDone> worker_done_;
};

} // namespace quickrop
