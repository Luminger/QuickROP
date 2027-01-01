#include "run_state.hpp"
#include "stage_operations.hpp"
#include "stage_presentation.hpp"
#include "ui_controller.hpp"

#include <gtest/gtest.h>
#include <array>
#include <iostream>
#include <string>
#include <vector>

namespace {
using namespace quickrop;

bool modal_and_navigation() {
    UiController ui;
    constexpr FlowOptions options{EntryRoute::Share11812};
    if (ui.screen() != Screen::Home || ui.modal().active()) return false;
    ui.modal().open_log();
    ui.modal().open_confirmation(ConfirmationAction::Exit);
    if (ui.modal().kind() != ModalKind::Log || ui.modal().confirmation()) return false;
    ui.modal().update_log(50, 20);
    if (ui.advance(options) || ui.screen() != Screen::Home) return false;
    if (ui.modal().log_top() != 30) return false;
    ui.modal().input(ModalInput::ScrollUp, 3);
    if (ui.modal().log_top() != 27) return false;
    ui.modal().update_log(52, 20);
    if (ui.modal().log_top() != 27) return false;
    ui.modal().input(ModalInput::ScrollDown, 5);
    if (ui.modal().log_top() != 32) return false;
    if (ui.modal().input(ModalInput::Confirm).accepted || ui.modal().active()) return false;
    if (!ui.advance(options) || ui.screen() != Screen::SelectZip) return false;
    ui.modal().open_confirmation(ConfirmationAction::Back);
    ui.modal().open_log();
    if (ui.modal().kind() != ModalKind::Confirmation || ui.modal().log_top() != 0)
        return false;
    if (ui.back(options)) return false;
    if (ui.modal().input(ModalInput::Confirm).accepted || ui.modal().active()) return false;
    ui.modal().open_confirmation(ConfirmationAction::Back);
    ui.modal().input(ModalInput::Right);
    const ModalResult result = ui.modal().input(ModalInput::Confirm);
    if (result.accepted != ConfirmationAction::Back || ui.modal().active()) return false;
    return ui.back(options) && ui.screen() == Screen::Home;
}

bool focus_and_buttons() {
    UiController ui;
    constexpr FlowOptions options{EntryRoute::Share11812};
    if (!ui.enter(Screen::SelectZip, options)) return false;
    if (ui.enter(Screen::Done, options)) return false;
    const std::vector<FocusTarget> buttons{{"zip:a", true}, {"zip:b", true},
        {"zip:c", true}, {"zip:d", true}, {"zip:e", true}, {"folder", true},
        {"back", true}, {"next", false}};
    ui.focus_id(buttons, "zip:e", 5, 0);
    if (ui.focus() != 4 || ui.zip_top() != 4) return false;
    ui.move(buttons, 1, true, 5, 0);
    if (ui.focus() != 5) return false;
    ui.modal().open_log();
    ui.move(buttons, 1, true, 5, 0);
    ui.focus_id(buttons, "back", 5, 0);
    if (ui.focus() != 5) return false;
    ui.modal().close();
    ui.normalize(buttons);
    if (ui.focus() != 6) return false;
    ui.clamp_page(2, 0);
    return ui.zip_top() == 0;
}

bool screen_local_state() {
    UiController ui;
    constexpr FlowOptions options{EntryRoute::Share11812};
    if (!ui.enter(Screen::SelectZip, options)) return false;
    const std::vector<FocusTarget> zips{{"zip:a", true}, {"zip:b", true}, {"zip:c", true},
        {"zip:d", true}, {"zip:e", true}, {"folder", true}, {"back", true}, {"next", true}};
    ui.focus_id(zips, "zip:e", 5, 0);
    if (ui.focus() != 4 || ui.zip_top() != 4) return false;
    if (!ui.advance(options) || ui.screen() != Screen::SelectTarget) return false;
    if (ui.focus() != 0 || ui.target_top() != 0 || ui.zip_top() != 4) return false;
    const std::vector<FocusTarget> peers{{"peer:a", true}, {"peer:b", true},
        {"peer:c", true}, {"peer:d", true}, {"peer:e", true}, {"peer:f", true},
        {"back", true}, {"next", true}};
    ui.focus_id(peers, "peer:f", 0, 6);
    if (ui.focus() != 5 || ui.target_top() != 5 || ui.zip_top() != 4) return false;
    if (!ui.back(options) || ui.screen() != Screen::SelectZip) return false;
    return ui.focus() == 0 && ui.zip_top() == 0 && ui.target_top() == 5;
}

bool share_progress() {
    constexpr std::uint64_t kMiB = 1024ull * 1024ull;
    StageOperations ops;
    const OperationId op = ops.begin_share(StageKind::Share11812);
    if (op == 0) return false;
    const auto scanning = share_presentation(
        ops.share(StageKind::Share11812), StageKind::Share11812, false).phases;
    if (scanning.size() != 5 || !scanning[0].current || scanning[0].done ||
        scanning[1].current || !ops.running()) return false;
    ops.share_event(StageKind::Share11812, op, ShareStageState::CheckingVersion);
    const auto checking = share_presentation(
        ops.share(StageKind::Share11812), StageKind::Share11812, false).phases;
    if (!checking[0].done || !checking[1].current || checking[2].current) return false;
    ops.share_event(StageKind::Share11812, op, ShareStageState::Waiting);
    const auto waiting = share_presentation(
        ops.share(StageKind::Share11812), StageKind::Share11812, false).phases;
    if (!waiting[1].done || !waiting[2].current || waiting[3].current) return false;
    ops.share_event(StageKind::Share11812, op, ShareStageState::Transferring);
    ops.share_progress(StageKind::Share11812, op, {431 * kMiB, 1024 * kMiB, 2000});
    const ShareStageSnapshot transferring = ops.share(StageKind::Share11812);
    const auto moving = share_presentation(transferring, StageKind::Share11812, false).phases;
    if (!moving[2].done || !moving[3].current ||
        moving[3].text.find("431 of 1,024 MiB") == std::string::npos ||
        moving[3].text.find("MiB/s") == std::string::npos ||
        transferring.transfer.total != 1024 * kMiB) return false;
    ops.share_event(StageKind::Share11812, op, ShareStageState::Confirming);
    const auto confirming = share_presentation(
        ops.share(StageKind::Share11812), StageKind::Share11812, false).phases;
    if (!confirming[3].done || !confirming[4].current) return false;
    const StageState state = ops.stage_state(StageKind::Share11812);
    const StageButtons active = stage_buttons(Screen::Share11812, state, ops.running(),
                                              true, false);
    if (active.controls.back_enabled || active.controls.advance_enabled ||
        std::string(active.controls.center_id) != "stop") return false;
    ops.finish(StageKind::Share11812, op, true, false);
    if (!share_presentation(ops.share(StageKind::Share11812),
                            StageKind::Share11812, false).phases[4].done) return false;
    const StageState complete = ops.stage_state(StageKind::Share11812);
    if (!stage_buttons(Screen::Share11812, complete, ops.running(), true, false)
             .advance.primary) return false;
    const std::optional<WorkerDone> done = ops.consume_worker_done();
    if (!done || done->kind != StageKind::Share11812 || done->operation != op) return false;
    // A failed share offers Retry; an idle share has no center button at all, because
    // entering the screen auto-starts it.
    ops.fail(StageKind::Share11812);
    const StageButtons failed = stage_buttons(Screen::Share11812,
        ops.stage_state(StageKind::Share11812), ops.running(), true, false);
    if (std::string(failed.controls.center_id) != "retry" || !failed.controls.center_enabled)
        return false;
    ops.reset(StageKind::Share11812);
    const StageButtons idle = stage_buttons(Screen::Share11812,
        ops.stage_state(StageKind::Share11812), ops.running(), true, false);
    return ops.stage_state(StageKind::Share11812) == StageState::Idle &&
        idle.controls.center_id.empty() && !idle.controls.center_enabled;
}

bool exploit_progress() {
    StageOperations ops;
    ops.set_exploit_searching();
    const ExploitStageSnapshot searching_snapshot = ops.exploit();
    const StagePresentation searching = exploit_presentation(searching_snapshot, "", false);
    if (searching.phases.size() != 8 || !searching.phases[0].current ||
        searching.phases[0].done) return false;
    if (exploit_steps().size() != 6) return false;
    ops.set_exploit_host_found(true);
    const StagePresentation ready = exploit_presentation(ops.exploit(), "1.18.12", false);
    if (!ready.phases[0].done || ready.phases[1].current) return false;
    // The exploit has no Run button; a verified host starts it automatically, so the
    // ready state shows no center button.
    const StageButtons ready_buttons = stage_buttons(Screen::Exploit,
        ops.stage_state(StageKind::Exploit11812), ops.running(), true, false);
    if (!ready_buttons.controls.center_id.empty() || ready_buttons.controls.center_enabled)
        return false;
    const OperationId op = ops.begin_exploit();
    if (op == 0 || !ops.running()) return false;
    if (!exploit_presentation(ops.exploit(), "", false).phases[1].current) return false;
    ops.exploit_phase(op, 2);
    const StagePresentation debugger = exploit_presentation(ops.exploit(), "", false);
    if (!debugger.phases[2].current ||
        debugger.phases[2].text.find("sec left") != std::string::npos) return false;
    ops.exploit_phase(op, 3);
    const StagePresentation runset = exploit_presentation(ops.exploit(), "", false);
    if (!runset.phases[2].done || !runset.phases[3].current) return false;
    ops.exploit_phase(op, 4);
    if (!exploit_presentation(ops.exploit(), "", false).phases[4].current) return false;
    ops.exploit_phase(op, exploit::kRunPhaseCount - 1);
    const StagePresentation watching = exploit_presentation(ops.exploit(), "", false);
    if (!watching.phases[7].current ||
        watching.phases[7].text != "Waiting for Minecraft to crash after exploitation...")
        return false;
    ops.exploit_phase(op, exploit::kRunPhaseCount);
    ops.finish(StageKind::Exploit11812, op, true, false);
    const StagePresentation complete = exploit_presentation(ops.exploit(), "", false);
    if (!complete.phases[7].done ||
        complete.phases[7].text != "Debugger connection closed; "
                                   "Minecraft crashing is the expected outcome." ||
        !ops.exploit().succeeded) return false;
    const StageButtons buttons = stage_buttons(Screen::Exploit,
        ops.stage_state(StageKind::Exploit11812), ops.running(), true,
        ops.exploit().succeeded);
    return buttons.advance.primary;
}

}

TEST(UiController, ModalAndNavigation) {
    EXPECT_TRUE(modal_and_navigation());
}

TEST(UiController, FocusAndButtons) {
    EXPECT_TRUE(focus_and_buttons());
}

TEST(UiController, ScreenLocalState) {
    EXPECT_TRUE(screen_local_state());
}

TEST(UiController, ShareProgress) {
    EXPECT_TRUE(share_progress());
}

TEST(UiController, ExploitProgress) {
    EXPECT_TRUE(exploit_progress());
}

TEST(UiController, ExploitSearchOffersStopWithoutAStageWorker) {
    StageOperations operations;
    operations.set_exploit_searching();
    const StageButtons searching = stage_buttons(Screen::Exploit,
        operations.stage_state(StageKind::Exploit11812), operations.running(), true, false);
    EXPECT_EQ(searching.controls.center_id, "stop");
    EXPECT_TRUE(searching.controls.center_enabled);
    EXPECT_FALSE(searching.controls.back_enabled);
    EXPECT_FALSE(searching.controls.advance_enabled);
    operations.stop(StageKind::Exploit11812);
    EXPECT_EQ(operations.exploit().state, ExploitStageState::Stopped);
    const StageButtons stopped = stage_buttons(Screen::Exploit,
        operations.stage_state(StageKind::Exploit11812), operations.running(), true, false);
    EXPECT_EQ(stopped.controls.center_id, "retry");
    EXPECT_TRUE(stopped.controls.back_enabled);
    EXPECT_TRUE(stopped.controls.advance_enabled);
}

TEST(UiController, ShareInstructionsNameTheTargetRatherThanHardware) {
    const auto steps = share_steps();
    ASSERT_EQ(steps.size(), size_t{5});
    EXPECT_EQ(steps.front().text,
              "On the target, highlight Minecraft, press +, and choose {Software Update}.");
    EXPECT_EQ(steps[3].text, "On the target, press {Start Session}.");
    EXPECT_EQ(share_presentation({}, StageKind::Share11812, true).caution,
              "Important: You can never downgrade, only upgrade!");
    EXPECT_TRUE(share_presentation({}, StageKind::Share12662, false).caution.empty());
}

TEST(UiController, SharePhasesUsePendingActiveAndCompletedCopy) {
    constexpr std::array<std::string_view, 5> pending{
        "Find the Minecraft update group", "Check the target version", "Await session start",
        "Transfer the update", "Await the host response"};
    constexpr std::array<std::string_view, 5> active{
        "Waiting for the Minecraft update group...",
        "Checking the target's Minecraft version...",
        "Joining the group; waiting for the session to start...",
        "Transferring ...", "Waiting for the host's completion response..."};
    constexpr std::array<std::string_view, 5> done{
        "Found the selected Minecraft update group.",
        "Confirmed target advertises Minecraft below 1.18.12.",
        "Selected as the update sender.", "NIM transfer finished (1 MiB sent).",
        "Host reported transfer complete."};
    StageOperations operations;
    const auto idle = share_presentation(
        operations.share(StageKind::Share11812), StageKind::Share11812, false);
    for (size_t i = 0; i < pending.size(); ++i) EXPECT_EQ(idle.phases[i].text, pending[i]);
    const OperationId id = operations.begin_share(StageKind::Share11812);
    const std::array states{ShareStageState::Scanning, ShareStageState::CheckingVersion,
                            ShareStageState::Waiting, ShareStageState::Transferring,
                            ShareStageState::Confirming};
    for (size_t phase = 0; phase < states.size(); ++phase) {
        operations.share_event(StageKind::Share11812, id, states[phase]);
        if (phase == 3) operations.share_progress(StageKind::Share11812, id,
                                                   {1024 * 1024, 2 * 1024 * 1024, 2000});
        const auto view = share_presentation(
            operations.share(StageKind::Share11812), StageKind::Share11812, false);
        EXPECT_TRUE(view.phases[phase].current);
        EXPECT_EQ(view.phases[phase].text.substr(0, active[phase].size()), active[phase]);
        for (size_t past = 0; past < phase; ++past) {
            EXPECT_TRUE(view.phases[past].done);
            EXPECT_EQ(view.phases[past].text, done[past]);
        }
        for (size_t future = phase + 1; future < pending.size(); ++future)
            EXPECT_EQ(view.phases[future].text, pending[future]);
    }
    operations.finish(StageKind::Share11812, id, true, false);
    const auto complete = share_presentation(
        operations.share(StageKind::Share11812), StageKind::Share11812, false);
    for (size_t i = 0; i < done.size(); ++i) EXPECT_EQ(complete.phases[i].text, done[i]);
    EXPECT_EQ(share_presentation(operations.share(StageKind::Share11812),
                                 StageKind::Share12662, false).phases[1].text,
              "Confirmed target advertises Minecraft below 1.26.62.");
}

TEST(UiController, MismatchedGameHostShowsVersionCheck) {
    StageOperations operations;
    operations.set_exploit_searching();
    const auto view = exploit_presentation(operations.exploit(), "1.19.20", true);
    ASSERT_EQ(view.phases.size(), size_t{exploit::kRunPhaseCount});
    EXPECT_TRUE(view.phases[0].done);
    EXPECT_TRUE(view.phases[1].current);
    EXPECT_EQ(view.phases[1].text, "Reading the selected game host's version...");
    EXPECT_NE(view.caution.find("1.19.20"), std::string::npos);
}

TEST(UiController, RejectedShareVersionDoesNotClaimSuccess) {
    StageOperations operations;
    const OperationId id = operations.begin_share(StageKind::Share12662);
    operations.share_event(StageKind::Share12662, id, ShareStageState::CheckingVersion);
    operations.finish(StageKind::Share12662, id, false, false);
    const auto view = share_presentation(
        operations.share(StageKind::Share12662), StageKind::Share12662, false);
    ASSERT_EQ(view.phases.size(), size_t{5});
    EXPECT_TRUE(view.phases[0].done);
    EXPECT_TRUE(view.phases[1].stopped);
    EXPECT_EQ(view.phases[1].text, "Failed while checking the target's Minecraft version.");
    EXPECT_FALSE(view.phases[2].done);
}

TEST(UiController, ExploitPhasesUsePendingActiveAndCompletedCopy) {
    constexpr std::array<std::string_view, 8> pending{
        "Find Minecraft's game group", "Check Minecraft version",
        "Connect to the script debugger", "Receive the GameTest frame", "Stage the payload",
        "Send the native-chain trigger", "Verify the save write and Commit",
        "Minecraft will crash after successful exploitation"};
    constexpr std::array<std::string_view, 8> active{
        "Waiting for Minecraft's game group...", "Reading the selected game host's version...",
        "Waiting for [/script debugger listen 19144]...",
        "Waiting for [/gametest runset]...", "Staging the payload...",
        "Sending the native-chain trigger...", "Verifying the save write and Commit...",
        "Waiting for Minecraft to crash after exploitation..."};
    constexpr std::array<std::string_view, 8> done{
        "Found the selected Minecraft game group.",
        "Confirmed game host advertises Minecraft 1.18.12.",
        "Connected to the script debugger.", "GameTest frame received.",
        "Payload and native chain staged.", "Native-chain trigger queued.",
        "Native save write and Commit reported successfully.",
        "Debugger connection closed; Minecraft crashing is the expected outcome."};
    StageOperations operations;
    const auto idle = exploit_presentation(operations.exploit(), "", false);
    for (size_t i = 0; i < pending.size(); ++i) EXPECT_EQ(idle.phases[i].text, pending[i]);
    const OperationId id = operations.begin_exploit();
    for (int phase = 0; phase < exploit::kRunPhaseCount; ++phase) {
        operations.exploit_phase(id, phase);
        const auto view = exploit_presentation(operations.exploit(), "", false);
        EXPECT_TRUE(view.phases[phase].current);
        EXPECT_EQ(view.phases[phase].text, active[phase]);
        for (int past = 0; past < phase; ++past) {
            EXPECT_TRUE(view.phases[past].done);
            EXPECT_EQ(view.phases[past].text, done[past]);
        }
        for (int future = phase + 1; future < exploit::kRunPhaseCount; ++future)
            EXPECT_EQ(view.phases[future].text, pending[future]);
    }
    operations.exploit_phase(id, exploit::kRunPhaseCount);
    operations.finish(StageKind::Exploit11812, id, true, false);
    const auto complete = exploit_presentation(operations.exploit(), "", false);
    for (size_t i = 0; i < done.size(); ++i) EXPECT_EQ(complete.phases[i].text, done[i]);
}

TEST(UiController, ExploitStepsExplainLocalHosting) {
    const auto steps = exploit_steps();
    ASSERT_EQ(steps.size(), size_t{6});
    EXPECT_EQ(steps[1].text, "Press Y, choose {Local Network}, then select {Play}.");
    EXPECT_EQ(steps[2].text,
              "Create a new world or start an existing one with {Cheats} and "
              "{GameTest Framework} enabled. This hosts it over LDN.");
}

TEST(UiController, PayloadStagingShowsEightPartProgress) {
    StageOperations operations;
    const OperationId id = operations.begin_exploit();
    operations.exploit_phase(id, 4);
    operations.exploit_staging_progress(id, 0, 800);
    EXPECT_EQ(exploit_presentation(operations.exploit(), "", false).phases[4].text,
              "Staging the payload (0/8)...");
    operations.exploit_staging_progress(id, 400, 800);
    EXPECT_EQ(exploit_presentation(operations.exploit(), "", false).phases[4].text,
              "Staging the payload (4/8)...");
    operations.exploit_staging_progress(id, 800, 800);
    EXPECT_EQ(exploit_presentation(operations.exploit(), "", false).phases[4].text,
              "Verifying payload and preparing native chain...");
    operations.stop(StageKind::Exploit11812);
    EXPECT_EQ(exploit_presentation(operations.exploit(), "", false).phases[4].text,
              "Stopped while verifying payload and preparing native chain.");
}

TEST(UiController, VerifiedSaveWithoutDebuggerCloseKeepsFinalPhasePending) {
    StageOperations operations;
    const OperationId id = operations.begin_exploit();
    operations.exploit_phase(id, exploit::kRunPhaseCount - 1);
    operations.finish(StageKind::Exploit11812, id, true, false);
    const auto view = exploit_presentation(operations.exploit(), "", false);
    EXPECT_TRUE(operations.exploit().succeeded);
    EXPECT_TRUE(view.phases[6].done);
    EXPECT_FALSE(view.phases[7].done);
    EXPECT_FALSE(view.phases[7].current);
    EXPECT_EQ(view.phases[7].text, "Minecraft will crash after successful exploitation");
}

TEST(UiController, InterruptedTransferDoesNotKeepAnEllipsis) {
    StageOperations operations;
    const OperationId id = operations.begin_share(StageKind::Share12662);
    operations.share_event(StageKind::Share12662, id, ShareStageState::Transferring);
    operations.share_progress(StageKind::Share12662, id,
                              {431ull * 1024 * 1024, 1024ull * 1024 * 1024, 176000});
    operations.finish(StageKind::Share12662, id, false, true);
    const auto stopped = share_presentation(
        operations.share(StageKind::Share12662), StageKind::Share12662, false);
    EXPECT_EQ(stopped.phases[3].text,
              "Stopped while transferring (431 of 1,024 MiB, 2.4 MiB/s).");
    EXPECT_TRUE(stopped.phases[3].stopped);
}

TEST(UiController, InterruptedPhasesDoNotReadAsActive) {
    StageOperations operations;
    const OperationId share = operations.begin_share(StageKind::Share11812);
    operations.share_event(StageKind::Share11812, share, ShareStageState::Waiting);
    operations.finish(StageKind::Share11812, share, false, false);
    const auto failed = share_presentation(
        operations.share(StageKind::Share11812), StageKind::Share11812, false);
    EXPECT_EQ(failed.phases[2].text,
              "Failed while joining the group; waiting for the session to start.");
    EXPECT_TRUE(failed.phases[2].stopped);
    const OperationId exploit = operations.begin_exploit();
    operations.exploit_phase(exploit, 3);
    operations.finish(StageKind::Exploit11812, exploit, false, true);
    const auto stopped = exploit_presentation(operations.exploit(), "", false);
    EXPECT_EQ(stopped.phases[3].text, "Stopped while waiting for [/gametest runset].");
    EXPECT_TRUE(stopped.phases[3].stopped);
}
