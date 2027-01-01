#pragma once

#include "app_screen.hpp"
#include "screen_flow.hpp"
#include "stage_state.hpp"
#include "stage_text.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace quickrop {

// Only the progress phases and a one-line caution come from the state machine. The
// step checklist is static (share_steps / exploit_steps) and never tracks progress.
struct StagePresentation {
    std::vector<PhaseLine> phases;
    std::string caution;
};

struct StageButtons {
    StageControls controls;
    StageAdvance advance;
};

std::vector<StepLine> share_steps();
std::vector<StepLine> exploit_steps();
StagePresentation share_presentation(const ShareStageSnapshot& snapshot, StageKind kind,
                                     bool version_unknown);
StagePresentation exploit_presentation(const ExploitStageSnapshot& snapshot,
                                       const std::string& seen_version, bool mismatched_host);
StageButtons stage_buttons(Screen screen, StageState state, bool running,
                           bool available, bool success);

} // namespace quickrop
