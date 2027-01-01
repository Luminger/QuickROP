#pragma once

#include <array>
#include <chrono>
#include <cstdint>

namespace quickrop {

enum class StageState {
    Idle,
    Scanning,
    Waiting,
    Ready,
    Running,
    Transferring,
    Complete,
    Failed,
    Stopped,
};

enum class StageKind { Share11812, Exploit11812, Share12662 };
enum class ScanMode { Chooser, Exploit };
enum class StageBlock {
    None,
    NoTarget,
    Already11812,
    Unknown11812,
    TooNew11812,
    Needs11812,
    Already12662,
    Unknown12662,
    TooNew12662,
};

using OperationId = std::uint64_t;

struct WorkerDone {
    StageKind kind = StageKind::Share11812;
    OperationId operation = 0;
};

enum class ShareStageState {
    Idle, Scanning, CheckingVersion, Waiting, Transferring, Confirming, Complete, Failed, Stopped
};
enum class ExploitStageState { Idle, Searching, Ready, Running, Complete, Failed, Stopped };

struct TransferSnapshot {
    std::uint64_t sent = 0;
    std::uint64_t total = 0;
    std::uint64_t elapsed_ms = 0;
};

struct ShareStageSnapshot {
    OperationId operation = 0;
    ShareStageState state = ShareStageState::Idle;
    // Which of the five share phases is current; kept across the terminal
    // transition so a failure shows which phase stalled. See share_phase_index.
    int step = 0;
    TransferSnapshot transfer;
};

struct ExploitStageSnapshot {
    OperationId operation = 0;
    ExploitStageState state = ExploitStageState::Idle;
    int completed_phases = 0;
    bool host_found = false;
    bool succeeded = false;
    std::uint64_t staged_bytes = 0;
    std::uint64_t payload_bytes = 0;
};

struct StageOperationsSnapshot {
    std::array<ShareStageSnapshot, 3> shares{};
    ExploitStageSnapshot exploit{};
    bool running = false;
};

// The phase index (0..4) each active share state maps to. Terminal states keep
// the last active index in ShareStageSnapshot::step instead of deriving it here.
constexpr int share_phase_index(ShareStageState state) {
    switch (state) {
        case ShareStageState::Idle:
        case ShareStageState::Scanning: return 0;
        case ShareStageState::CheckingVersion: return 1;
        case ShareStageState::Waiting: return 2;
        case ShareStageState::Transferring: return 3;
        case ShareStageState::Confirming: return 4;
        case ShareStageState::Complete:
        case ShareStageState::Failed:
        case ShareStageState::Stopped: return 4;
    }
    return 0;
}

constexpr StageState presentation_state(ShareStageState state) {
    switch (state) {
        case ShareStageState::Idle: return StageState::Idle;
        case ShareStageState::Scanning: return StageState::Scanning;
        case ShareStageState::CheckingVersion: return StageState::Running;
        case ShareStageState::Waiting: return StageState::Waiting;
        case ShareStageState::Transferring: return StageState::Transferring;
        case ShareStageState::Confirming: return StageState::Running;
        case ShareStageState::Complete: return StageState::Complete;
        case ShareStageState::Failed: return StageState::Failed;
        case ShareStageState::Stopped: return StageState::Stopped;
    }
    return StageState::Idle;
}

constexpr StageState presentation_state(ExploitStageState state) {
    switch (state) {
        case ExploitStageState::Idle: return StageState::Idle;
        case ExploitStageState::Searching: return StageState::Scanning;
        case ExploitStageState::Ready: return StageState::Ready;
        case ExploitStageState::Running: return StageState::Running;
        case ExploitStageState::Complete: return StageState::Complete;
        case ExploitStageState::Failed: return StageState::Failed;
        case ExploitStageState::Stopped: return StageState::Stopped;
    }
    return StageState::Idle;
}

constexpr bool operation_active(ShareStageState state) {
    return state == ShareStageState::Scanning || state == ShareStageState::CheckingVersion ||
           state == ShareStageState::Waiting || state == ShareStageState::Transferring ||
           state == ShareStageState::Confirming;
}

constexpr bool operation_active(ExploitStageState state) {
    return state == ExploitStageState::Running;
}

constexpr bool operation_terminal(ShareStageState state) {
    return state == ShareStageState::Complete || state == ShareStageState::Failed ||
           state == ShareStageState::Stopped;
}

constexpr bool operation_terminal(ExploitStageState state) {
    return state == ExploitStageState::Complete || state == ExploitStageState::Failed ||
           state == ExploitStageState::Stopped;
}

inline std::uint32_t monotonic_ms() {
    return static_cast<std::uint32_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
}

constexpr int stage_index(StageKind stage) {
    switch (stage) {
        case StageKind::Share11812: return 0;
        case StageKind::Exploit11812: return 1;
        case StageKind::Share12662: return 2;
    }
    return -1;
}

}
