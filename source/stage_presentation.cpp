#include "stage_presentation.hpp"
#include "run_state.hpp"
#include "stage_progress.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace quickrop {

std::vector<StepLine> share_steps() {
    return {
        {"On the target, highlight Minecraft, press +, and choose {Software Update}."},
        {"Select {Match Version with Local Users}, then {Next}, then {Create Group}."},
        {"Wait for {QuickROP Updater} to join the group."},
        {"On the target, press {Start Session}."},
        {"Wait for the update to finish."},
    };
}

std::vector<StepLine> exploit_steps() {
    return {
        {"Start Minecraft 1.18.12."},
        {"Press Y, choose {Local Network}, then select {Play}."},
        {"Create a new world or start an existing one with {Cheats} and "
         "{GameTest Framework} enabled. This hosts it over LDN."},
        {"Run [/script debugger listen 19144] in chat."},
        {"When asked, run [/gametest runset] once."},
        {"Wait for the exploit to complete."},
    };
}

namespace {

struct PhaseCopy {
    std::string_view pending;
    std::string_view active;
    std::string_view done;
};

std::string phase_label(const PhaseCopy& copy, bool done, bool current,
                        bool stopped, bool failed) {
    if (done) return std::string(copy.done);
    if (!current && !stopped) return std::string(copy.pending);
    if (!stopped) return std::string(copy.active);
    std::string active(copy.active);
    for (size_t pos = active.find("..."); pos != std::string::npos;
         pos = active.find("...", pos)) {
        const size_t start = pos > 0 && active[pos - 1] == ' ' ? pos - 1 : pos;
        active.erase(start, pos + 3 - start);
        pos = start;
    }
    if (!active.empty() && active[0] >= 'A' && active[0] <= 'Z') active[0] += 'a' - 'A';
    return std::string(failed ? "Failed while " : "Stopped while ") + active + ".";
}

std::string transfer_phase_label(const TransferSnapshot& transfer) {
    std::string label = "Transferring ...";
    if (transfer.sent == 0 && transfer.total == 0) return label;
    label += " (" + progress::amount_text(transfer.sent, transfer.total);
    const std::string rate = progress::rate_text(transfer.sent, transfer.elapsed_ms);
    if (!rate.empty()) label += ", " + rate;
    return label + ")";
}

} // namespace

StagePresentation share_presentation(const ShareStageSnapshot& snapshot, StageKind kind,
                                     bool version_unknown) {
    StagePresentation view;
    const std::string version = kind == StageKind::Share11812 ? "1.18.12" : "1.26.62";
    const std::array<PhaseCopy, 5> copy{{
        {"Find the Minecraft update group", "Waiting for the Minecraft update group...",
         "Found the selected Minecraft update group."},
        {"Check the target version", "Checking the target's Minecraft version...", ""},
        {"Await session start", "Joining the group; waiting for the session to start...",
         "Selected as the update sender."},
        {"Transfer the update", "", ""},
        {"Await the host response", "Waiting for the host's completion response...",
         "Host reported transfer complete."},
    }};
    const bool stopped = snapshot.state == ShareStageState::Failed ||
                         snapshot.state == ShareStageState::Stopped;
    const bool failed = snapshot.state == ShareStageState::Failed;
    const bool active = operation_active(snapshot.state);
    const int step = snapshot.step;
    const int completed = snapshot.state == ShareStageState::Complete ?
        static_cast<int>(copy.size()) : step;
    for (int i = 0; i < static_cast<int>(copy.size()); ++i) {
        const bool done = i < completed;
        const bool current = active && i == step;
        const bool interrupted = stopped && i == step;
        std::string label;
        if (i == 1 && done) {
            label = "Confirmed target advertises Minecraft below " + version + ".";
        } else if (i == 3 && done) {
            label = "NIM transfer finished (" + progress::mebibytes(snapshot.transfer.sent) +
                    " MiB sent).";
        } else if (i == 3 && (current || interrupted)) {
            label = phase_label({copy[i].pending, transfer_phase_label(snapshot.transfer), {}},
                                false, current, interrupted, failed);
        } else {
            label = phase_label(copy[i], done, current, interrupted, failed);
        }
        view.phases.push_back({std::move(label), done, current, interrupted});
    }
    if (version_unknown) {
        view.caution = "Important: You can never downgrade, only upgrade!";
    }
    return view;
}

StagePresentation exploit_presentation(const ExploitStageSnapshot& snapshot,
                                       const std::string& seen_version, bool mismatched_host) {
    StagePresentation view;
    if (mismatched_host) {
        view.caution = "Selected host advertises Minecraft " +
            (seen_version.empty() ? "unknown" : seen_version) + "; version 1.18.12 is required.";
    }
    const std::array<PhaseCopy, exploit::kRunPhaseCount> copy{{
        {"Find Minecraft's game group", "Waiting for Minecraft's game group...",
         "Found the selected Minecraft game group."},
        {"Check Minecraft version", "Reading the selected game host's version...",
         "Confirmed game host advertises Minecraft 1.18.12."},
        {"Connect to the script debugger", "Waiting for [/script debugger listen 19144]...",
         "Connected to the script debugger."},
        {"Receive the GameTest frame", "Waiting for [/gametest runset]...",
         "GameTest frame received."},
        {"Stage the payload", "Staging the payload...", "Payload and native chain staged."},
        {"Send the native-chain trigger", "Sending the native-chain trigger...",
         "Native-chain trigger queued."},
        {"Verify the save write and Commit", "Verifying the save write and Commit...",
         "Native save write and Commit reported successfully."},
        {"Minecraft will crash after successful exploitation",
         "Waiting for Minecraft to crash after exploitation...",
         "Debugger connection closed; Minecraft crashing is the expected outcome."},
    }};
    const bool running = snapshot.state == ExploitStageState::Running;
    const bool searching = snapshot.state == ExploitStageState::Searching;
    const bool stopped = snapshot.state == ExploitStageState::Stopped ||
                         snapshot.state == ExploitStageState::Failed;
    const bool failed = snapshot.state == ExploitStageState::Failed;
    const int completed = snapshot.state == ExploitStageState::Ready || mismatched_host ?
        std::max(snapshot.completed_phases, 1) : snapshot.completed_phases;
    for (int i = 0; i < exploit::kRunPhaseCount; ++i) {
        const bool done = i < completed;
        const bool current = i == completed && (running || searching);
        const bool interrupted = i == completed && stopped;
        if (i == 4 && snapshot.payload_bytes > 0 && (current || interrupted)) {
            const std::string active = snapshot.staged_bytes == snapshot.payload_bytes ?
                "Verifying payload and preparing native chain..." :
                "Staging the payload (" +
                std::to_string(progress::staging_parts(snapshot.staged_bytes,
                                                       snapshot.payload_bytes)) + "/" +
                std::to_string(progress::kStagingParts) + ")...";
            view.phases.push_back({phase_label({copy[i].pending, active, copy[i].done},
                                               done, current, interrupted, failed),
                                   done, current, interrupted});
        } else {
            view.phases.push_back({phase_label(copy[i], done, current, interrupted, failed),
                                   done, current, interrupted});
        }
    }
    return view;
}

StageButtons stage_buttons(Screen screen, StageState state, bool running,
                           bool available, bool success) {
    const bool active = active_stage(screen, running, state);
    const bool retry = state == StageState::Failed || state == StageState::Stopped;
    // Every stage auto-starts (a share on entry, the exploit when the host is verified),
    // so the center button only ever offers Retry after a failure or stop.
    const bool can_retry = available && retry;
    const bool complete = state == StageState::Complete && !active &&
                          (screen != Screen::Exploit || success);
    StageControls controls = stage_controls(screen, active, retry, can_retry);
    if (screen == Screen::Exploit && state == StageState::Complete && !success)
        controls.advance_enabled = false;
    return {controls, stage_advance(complete)};
}

} // namespace quickrop
