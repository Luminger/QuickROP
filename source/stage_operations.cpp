#include "stage_operations.hpp"
#include "run_state.hpp"

#include <algorithm>

namespace quickrop {

ShareStageSnapshot StageOperations::share(StageKind kind) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const int index = stage_index(kind);
    return index < 0 ? ShareStageSnapshot{} : share_[index];
}

ExploitStageSnapshot StageOperations::exploit() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return exploit_;
}

StageState StageOperations::stage_state(StageKind kind) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (kind == StageKind::Exploit11812) return presentation_state(exploit_.state);
    const int index = stage_index(kind);
    return index < 0 ? StageState::Idle : presentation_state(share_[index].state);
}

StageOperationsSnapshot StageOperations::snapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return {share_, exploit_, running_locked()};
}

bool StageOperations::running_locked() const {
    return share_[0].operation != 0 || share_[2].operation != 0 || exploit_.operation != 0;
}

bool StageOperations::running() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return running_locked();
}

std::optional<WorkerDone> StageOperations::consume_worker_done() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::optional<WorkerDone> done = worker_done_;
    worker_done_.reset();
    return done;
}

void StageOperations::forget_worker_event() {
    std::lock_guard<std::mutex> lock(mutex_);
    worker_done_.reset();
}

OperationId StageOperations::begin_share(StageKind kind) {
    std::lock_guard<std::mutex> lock(mutex_);
    const int index = stage_index(kind);
    if (index < 0 || kind == StageKind::Exploit11812) return 0;
    const OperationId operation = ++next_operation_;
    share_[index] = ShareStageSnapshot{operation, ShareStageState::Scanning, 0, {}};
    worker_done_.reset();
    return operation;
}

OperationId StageOperations::begin_exploit() {
    std::lock_guard<std::mutex> lock(mutex_);
    const OperationId operation = ++next_operation_;
    exploit_ = ExploitStageSnapshot{operation, ExploitStageState::Running,
                                    exploit_.host_found ? 1 : 0, exploit_.host_found, false};
    worker_done_.reset();
    return operation;
}

void StageOperations::set_exploit_searching() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (operation_active(exploit_.state) || operation_terminal(exploit_.state)) return;
    exploit_.host_found = false;
    exploit_.state = ExploitStageState::Searching;
    exploit_.completed_phases = 0;
    exploit_.succeeded = false;
    exploit_.staged_bytes = 0;
    exploit_.payload_bytes = 0;
    exploit_.operation = 0;
}

void StageOperations::set_exploit_host_found(bool found) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (operation_active(exploit_.state) || operation_terminal(exploit_.state)) return;
    exploit_.host_found = found;
    if (found) {
        exploit_.state = ExploitStageState::Ready;
    } else if (exploit_.state == ExploitStageState::Ready) {
        exploit_.state = ExploitStageState::Searching;
    }
}

void StageOperations::share_event(StageKind kind, OperationId operation, ShareStageState state) {
    std::lock_guard<std::mutex> lock(mutex_);
    const int index = stage_index(kind);
    if (index < 0 || operation == 0 || share_[index].operation != operation) return;
    if (operation_terminal(share_[index].state)) return;
    share_[index].state = state;
    share_[index].step = share_phase_index(state);
}

void StageOperations::share_progress(StageKind kind, OperationId operation,
                                     TransferSnapshot transfer) {
    std::lock_guard<std::mutex> lock(mutex_);
    const int index = stage_index(kind);
    if (index < 0 || operation == 0 || share_[index].operation != operation) return;
    share_[index].transfer = transfer;
}

void StageOperations::exploit_phase(OperationId operation, int completed) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (operation == 0 || exploit_.operation != operation ||
        !operation_active(exploit_.state)) return;
    exploit_.completed_phases = std::clamp(completed, 0, exploit::kRunPhaseCount);
}

void StageOperations::exploit_staging_progress(OperationId operation, std::uint64_t done,
                                                std::uint64_t total) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (operation == 0 || exploit_.operation != operation ||
        !operation_active(exploit_.state) || exploit_.completed_phases != 4 ||
        total == 0 || done > total ||
        (exploit_.payload_bytes != 0 && exploit_.payload_bytes != total) ||
        done < exploit_.staged_bytes) return;
    exploit_.staged_bytes = done;
    exploit_.payload_bytes = total;
}

void StageOperations::finish(StageKind kind, OperationId operation, bool ok, bool cancelled) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (kind == StageKind::Exploit11812) {
        if (operation == 0 || exploit_.operation != operation) return;
        const bool succeeded = ok && !cancelled;
        exploit_.state = succeeded ? ExploitStageState::Complete :
            cancelled ? ExploitStageState::Stopped : ExploitStageState::Failed;
        exploit_.succeeded = succeeded;
        exploit_.operation = 0;
        worker_done_ = WorkerDone{kind, operation};
        return;
    }
    const int index = stage_index(kind);
    if (index < 0 || operation == 0 || share_[index].operation != operation) return;
    share_[index].state = ok && !cancelled ? ShareStageState::Complete :
        cancelled ? ShareStageState::Stopped : ShareStageState::Failed;
    share_[index].operation = 0;
    worker_done_ = WorkerDone{kind, operation};
}

void StageOperations::fail(StageKind kind) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (kind == StageKind::Exploit11812) {
        exploit_.state = ExploitStageState::Failed;
        exploit_.succeeded = false;
        exploit_.operation = 0;
    } else {
        const int index = stage_index(kind);
        if (index >= 0) {
            share_[index].state = ShareStageState::Failed;
            share_[index].operation = 0;
        }
    }
    worker_done_ = WorkerDone{kind, 0};
}

void StageOperations::stop(StageKind kind) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (kind == StageKind::Exploit11812) {
        if (!operation_active(exploit_.state) &&
            exploit_.state != ExploitStageState::Searching) return;
        exploit_.state = ExploitStageState::Stopped;
        exploit_.operation = 0;
        exploit_.succeeded = false;
    } else {
        const int index = stage_index(kind);
        if (index < 0 || !operation_active(share_[index].state)) return;
        share_[index].state = ShareStageState::Stopped;
        share_[index].operation = 0;
    }
    worker_done_ = WorkerDone{kind, 0};
}

void StageOperations::reset(StageKind kind) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (kind == StageKind::Exploit11812) {
        exploit_ = ExploitStageSnapshot{};
        exploit_.host_found = false;
    } else {
        const int index = stage_index(kind);
        if (index >= 0) share_[index] = ShareStageSnapshot{};
    }
    worker_done_.reset();
}

void StageOperations::reset_all() {
    std::lock_guard<std::mutex> lock(mutex_);
    share_ = {};
    exploit_ = {};
    worker_done_.reset();
}

} // namespace quickrop
