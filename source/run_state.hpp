#pragma once

#include "state_machine.hpp"

#include <string_view>

namespace quickrop::exploit {

enum class RunStage {
    Connected,
    FrameReady,
    ChainArmed,
    Fired,
    ReportsVerified,
    Failed,
};

struct RunPolicy {
    static constexpr RunStage initial = RunStage::Connected;

    static constexpr bool allowed(RunStage from, RunStage to) {
        if (to == RunStage::Failed) {
            return from != RunStage::ReportsVerified && from != RunStage::Failed;
        }
        switch (from) {
            case RunStage::Connected: return to == RunStage::FrameReady;
            case RunStage::FrameReady: return to == RunStage::ChainArmed;
            case RunStage::ChainArmed: return to == RunStage::Fired;
            case RunStage::Fired: return to == RunStage::ReportsVerified;
            case RunStage::ReportsVerified:
            case RunStage::Failed: return false;
        }
        return false;
    }

    // What the progress card shows: how many of the five phases are behind us.
    static constexpr int completed_phases(RunStage stage) {
        switch (stage) {
            case RunStage::Connected: return 1;
            case RunStage::FrameReady: return 2;
            case RunStage::ChainArmed: return 3;
            case RunStage::Fired: return 4;
            case RunStage::ReportsVerified: return 5;
            case RunStage::Failed: return 0;
        }
        return 0;
    }

    static constexpr std::string_view name(RunStage stage) {
        switch (stage) {
            case RunStage::Connected: return "debugger connection";
            case RunStage::FrameReady: return "GameTest frame";
            case RunStage::ChainArmed: return "native chain preparation";
            case RunStage::Fired: return "chain fire request";
            case RunStage::ReportsVerified: return "native filesystem reports";
            case RunStage::Failed: return "failed";
        }
        return "unknown phase";
    }
};

// The first three phases happen before the RunGate. The debugger-command waits have
// no deadline; the post-Commit disconnect watch has its own bounded observation window.
inline constexpr int kRunPhaseCount = 8;

static_assert(RunPolicy::completed_phases(RunStage::Connected) == 1);
// The LDN and debugger checks precede the gate; the disconnect watch follows it.
static_assert(RunPolicy::completed_phases(RunStage::ReportsVerified) + 3 == kRunPhaseCount);
static_assert(RunPolicy::completed_phases(RunStage::Failed) == 0);

using RunMachine = StateMachine<RunStage, RunPolicy>;

}
