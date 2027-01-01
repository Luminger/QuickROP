#include "business.hpp"
#include "ldn_mitm.hpp"
#include "screen_controller.hpp"
#include "stage_operations.hpp"
#include "workflow.hpp"

#include <gtest/gtest.h>
#include <array>
#include <optional>
#include <type_traits>
#include <utility>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace {
using namespace quickrop;

struct FakeBusiness final : BusinessSession {
    PrereqResult prereqs;
    std::optional<backend::PeerSummary> selected;
    std::vector<backend::PeerSummary> listed;
    std::string error;
    std::string seen_version;
    bool matched = false;
    bool target_scan_running = false;
    bool host_ready = false;
    bool first_results = false;
    StageOperations operations;

    int scans = 0;
    int refreshes = 0;
    int cancels = 0;
    int starts = 0;
    int restarts = 0;
    std::string destination;
    std::vector<std::pair<std::string, std::string>> payload_selections;
    OperationId last_share = 0;
    OperationId last_exploit = 0;

    FakeBusiness() {
        prereqs.items = {
            {"a", "a", true, false, "ok", false},
            {"b", "b", true, false, "ok", false},
            {"c", "c", true, false, "ok", false},
            {"d", "d", true, false, "ok", false},
        };
        prereqs.payload_zip_paths = {"/QuickROP/a.zip", "/QuickROP/b.zip"};
        prereqs.payload_zip_infos.resize(2);
        prereqs.payload_zip_path = "/QuickROP/a.zip";
        prereqs.items[2].status = "sdmc:/QuickROP/a.zip";
    }

    BusinessSnapshot snapshot() const override {
        BusinessSnapshotFields snapshot;
        snapshot.prerequisites_ = prereqs;
        snapshot.target_ = selected;
        snapshot.peers_ = listed;
        snapshot.target_error_ = error;
        snapshot.exploit_version_ = seen_version;
        snapshot.exploit_host_matched_ = matched;
        snapshot.target_scanning_ = target_scan_running;
        snapshot.stages_ = operations.snapshot();
        snapshot.flow_options_ = {
            selected ? route_for_version(selected->minecraft_support) : EntryRoute::Share11812};
        return BusinessSnapshot{std::move(snapshot)};
    }
    std::optional<WorkerDone> consume_worker_done() override {
        return operations.consume_worker_done();
    }
    void forget_worker_event() override { operations.forget_worker_event(); }
    bool running() const { return operations.running(); }
    void initialize_prerequisites() override {}
    void begin_checklist_scan() override { ++scans; }
    void cancel_checklist_scan() override {}
    void sync_checklist() override {}
    void refresh_payload_zips() override { ++refreshes; }
    bool choose_payload_zip(const std::string& path) override {
        return prereqs.choose_payload_zip(path);
    }
    void note_payload_selection(const std::string& directory) override {
        payload_selections.emplace_back(prereqs.payload_zip_path, directory);
    }
    bool choose_target(const std::string& mac) override {
        for (const auto& peer : listed) {
            if (peer.mac != mac) continue;
            const bool changed = selected && (selected->mac != mac ||
                selected->minecraft_support != peer.minecraft_support);
            if (changed) operations.reset_all();
            selected = peer;
            return changed;
        }
        return false;
    }
    bool refresh_selected_target() override {
        if (!selected) return false;
        for (const auto& peer : listed) {
            if (peer.mac == selected->mac) {
                selected = peer;
                return true;
            }
        }
        return false;
    }
    void start_target_scan(ScanMode mode) override {
        if (mode == ScanMode::Exploit) {
            operations.set_exploit_searching();
            first_results = false;
        } else {
            first_results = !listed.empty();
        }
        target_scan_running = true;
    }
    void cancel_target_scan() override { target_scan_running = false; }
    ScanUpdate sync_target_scan(ScanMode mode, std::uint32_t) override {
        target_scan_running = false;
        if (mode == ScanMode::Exploit) {
            operations.set_exploit_host_found(host_ready);
            return {false, host_ready};
        }
        const bool first = first_results;
        first_results = false;
        return {first, false};
    }
    bool ready_to_start(StageKind kind) const override {
        if (stage_block(selected, kind) != StageBlock::None || operations.running()) return false;
        if (kind == StageKind::Exploit11812)
            return operations.stage_state(kind) == StageState::Ready &&
                   operations.exploit().host_found;
        return operations.stage_state(kind) == StageState::Idle;
    }
    void start_worker(StageKind kind, const std::string& destination_path) override {
        destination = destination_path;
        ++starts;
        if (kind == StageKind::Exploit11812) last_exploit = operations.begin_exploit();
        else last_share = operations.begin_share(kind);
    }
    void cancel_worker(std::optional<StageKind> kind) override {
        ++cancels;
        if (kind) operations.stop(*kind);
        else {
            operations.stop(StageKind::Share11812);
            operations.stop(StageKind::Exploit11812);
            operations.stop(StageKind::Share12662);
        }
    }
    bool restart_stage(StageKind kind) override {
        if (stage_block(selected, kind) != StageBlock::None) return false;
        operations.reset(kind);
        ++restarts;
        if (kind == StageKind::Exploit11812) start_target_scan(ScanMode::Exploit);
        return true;
    }
    void request_stop() override {}

    void finish(StageKind kind, bool ok, bool cancelled) {
        const OperationId op = kind == StageKind::Exploit11812 ?
            operations.exploit().operation : operations.share(kind).operation;
        operations.finish(kind, op, ok, cancelled);
    }
    void set_target(backend::MinecraftSupport support) {
        backend::PeerSummary peer;
        peer.mac = "02:11:22:33:44:55";
        peer.ip = "169.254.1.1";
        peer.minecraft_version = support == backend::MinecraftSupport::OlderThan11812 ?
            "1.2.12" : support == backend::MinecraftSupport::Between ? "1.19.20" :
            support == backend::MinecraftSupport::Exact12662 ? "1.26.62" :
            support == backend::MinecraftSupport::NewerThan12662 ? "1.26.63" :
            support == backend::MinecraftSupport::Exact11812 ? "1.18.12" : "";
        peer.minecraft_support = support;
        listed = {peer};
        operations.reset_all();
    }
    ExploitModel exploit_model(const ScreenContext& context) const {
        return std::get<ExploitModel>(controller_for(Screen::Exploit).model(context));
    }
};
}

TEST(Workflow, EndToEndLifecycle) {
    FakeBusiness fake;
    fake.set_target(backend::MinecraftSupport::OlderThan11812);
    int folder_edits = 0;
    Workflow flow(fake, "payload", WorkflowHooks{
        [&]() -> std::optional<std::string> { ++folder_edits; return std::nullopt; }});
    const std::string& payload_dir = flow.payload_dir();
    flow.initialize();
    EXPECT_EQ(flow.focused_id(), "start");
    EXPECT_EQ(flow.ui().focus(), 0);

    flow.act("start");
    flow.poll(1);
    ASSERT_EQ(flow.ui().screen(), Screen::SelectZip);
    flow.act("folder");
    EXPECT_EQ(folder_edits, 1);
    flow.act("next");
    flow.poll(1);
    ASSERT_EQ(flow.ui().screen(), Screen::SelectTarget);
    ASSERT_FALSE(fake.listed.empty());
    EXPECT_EQ(flow.focused_id(), "peer:" + fake.listed.front().mac);
    ASSERT_TRUE(fake.selected.has_value());
    EXPECT_EQ(fake.selected->mac, fake.listed.front().mac);
    flow.act("next");
    flow.poll(1);
    ASSERT_EQ(flow.ui().screen(), Screen::Share11812);

    // The share has no Start button: entering the screen auto-starts the transfer.
    ASSERT_TRUE(fake.running());
    EXPECT_NE(fake.destination.find("resource_packs/payload"), std::string::npos);
    EXPECT_EQ(flow.focused_id(), "stop");
    fake.finish(StageKind::Share11812, true, false);
    flow.poll(1);
    EXPECT_EQ(flow.focused_id(), "next");
    flow.act("next");
    flow.poll(1);
    ASSERT_EQ(flow.ui().screen(), Screen::Exploit);
    // The exploit scans for the host with Stop focused before its worker starts.
    EXPECT_EQ(flow.focused_id(), "stop");
    EXPECT_FALSE(fake.running());

    fake.host_ready = true;
    flow.poll(2);
    // A verified host starts the exploit on its own.
    ASSERT_TRUE(fake.running());
    EXPECT_EQ(flow.focused_id(), "stop");
    const OperationId first_exploit = fake.last_exploit;
    flow.act("stop");
    ASSERT_EQ(flow.ui().modal().confirmation(), ConfirmationAction::Stop);
    flow.modal_input(ModalInput::Right);
    EXPECT_FALSE(flow.apply_modal(flow.modal_input(ModalInput::Confirm)));
    flow.poll(3);
    EXPECT_FALSE(fake.running());
    EXPECT_EQ(flow.focused_id(), "retry");
    fake.operations.finish(StageKind::Exploit11812, first_exploit, true, false);
    flow.poll(3);
    EXPECT_EQ(flow.focused_id(), "retry");
    EXPECT_FALSE(fake.operations.exploit().succeeded);

    flow.act("retry");
    EXPECT_EQ(fake.restarts, 1);
    flow.poll(4);
    EXPECT_EQ(flow.ui().screen(), Screen::Exploit);
    // Retry re-scans and the verified host starts the run again without a button.
    ASSERT_TRUE(fake.running());
    EXPECT_EQ(flow.focused_id(), "stop");
    flow.poll(5);
    const BusinessSnapshot running_snapshot = fake.snapshot();
    const ScreenContext running_context{running_snapshot, flow.ui(), payload_dir};
    const ExploitModel running = std::get<ExploitModel>(
        controller_for(Screen::Exploit).model(running_context));
    EXPECT_TRUE(running.phases[0].done);
    EXPECT_TRUE(running.phases[1].current);
    fake.finish(StageKind::Exploit11812, true, false);
    flow.poll(6);
    EXPECT_EQ(flow.focused_id(), "next");
    EXPECT_TRUE(fake.operations.exploit().succeeded);
    flow.act("next");
    flow.poll(7);
    ASSERT_EQ(flow.ui().screen(), Screen::Share12662);
    // The second share also auto-starts; finish it to reach the summary.
    ASSERT_TRUE(fake.running());
    fake.finish(StageKind::Share12662, true, false);
    flow.poll(7);
    EXPECT_EQ(flow.focused_id(), "next");
    flow.act("next");
    EXPECT_EQ(flow.ui().screen(), Screen::Done);
    const BusinessSnapshot done_snapshot = fake.snapshot();
    const ScreenContext done_context{done_snapshot, flow.ui(), payload_dir};
    const DoneModel summary = std::get<DoneModel>(controller_for(Screen::Done).model(done_context));
    EXPECT_EQ(summary.share_11812.detail, "Host reported update transfer complete.");
    EXPECT_EQ(summary.share_12662.detail, "Host reported update transfer complete.");

    flow.toggle_log();
    ASSERT_EQ(flow.ui().modal().kind(), ModalKind::Log);
    flow.sync_log_view(50, 0, 20);
    flow.modal_input(ModalInput::ScrollUp, 3);
    EXPECT_EQ(flow.ui().modal().log_top(), 27);
    flow.open_confirmation(ConfirmationAction::Exit);
    EXPECT_EQ(flow.ui().modal().kind(), ModalKind::Log);
    flow.toggle_log();
    flow.open_confirmation(ConfirmationAction::Exit);
    flow.modal_input(ModalInput::Right);
    EXPECT_TRUE(flow.apply_modal(flow.modal_input(ModalInput::Confirm)));
}

TEST(Workflow, MinecraftVersionSelectsFirstRelevantStage) {
    using backend::MinecraftSupport;
    struct Case { MinecraftSupport version; Screen expected; };
    constexpr std::array cases{
        Case{MinecraftSupport::OlderThan11812, Screen::Share11812},
        Case{MinecraftSupport::Exact11812, Screen::Exploit},
        Case{MinecraftSupport::Between, Screen::Share12662},
        Case{MinecraftSupport::Exact12662, Screen::Done},
        Case{MinecraftSupport::NewerThan12662, Screen::Done},
        Case{MinecraftSupport::Unknown, Screen::Done},
    };
    for (const Case sample : cases) {
        FakeBusiness fake;
        fake.set_target(sample.version);
        Workflow flow(fake, "payload", {});
        flow.initialize();
        flow.act("start");
        flow.act("next");
        flow.poll(1);
        ASSERT_EQ(flow.ui().screen(), Screen::SelectTarget);
        flow.act("next");
        EXPECT_EQ(flow.ui().screen(), sample.expected);
        if (sample.expected == Screen::Done) {
            EXPECT_EQ(fake.starts, 0);
            for (const Screen expected : {Screen::Share12662, Screen::Exploit,
                                          Screen::Share11812, Screen::SelectTarget}) {
                EXPECT_TRUE(flow.go_back());
                EXPECT_EQ(flow.ui().screen(), expected);
                EXPECT_EQ(fake.starts, 0);
                EXPECT_FALSE(fake.running());
                if (expected == Screen::Exploit) {
                    EXPECT_EQ(fake.target_scan_running,
                              sample.version == MinecraftSupport::Unknown);
                }
            }
        } else if (sample.expected == Screen::Share11812 ||
                   sample.expected == Screen::Share12662) {
            EXPECT_TRUE(fake.running());
        }
    }
}

TEST(Workflow, ExploitHostSearchStopsThroughConfirmationAndRetries) {
    FakeBusiness fake;
    fake.set_target(backend::MinecraftSupport::Exact11812);
    fake.selected = fake.listed.front();
    Workflow flow(fake, "payload", {});
    flow.initialize();
    flow.act("start");
    flow.act("next");
    flow.poll(1);
    flow.act("next");
    ASSERT_EQ(flow.ui().screen(), Screen::Exploit);
    EXPECT_EQ(fake.operations.exploit().state, ExploitStageState::Searching);
    EXPECT_FALSE(fake.running());
    EXPECT_EQ(flow.focused_id(), "stop");
    const auto controls = controller_for(Screen::Exploit).buttons(
        {fake.snapshot(), flow.ui(), flow.payload_dir()});
    ASSERT_EQ(controls.size(), size_t{3});
    EXPECT_FALSE(controls[0].enabled);
    EXPECT_EQ(controls[1].id, "stop");
    EXPECT_TRUE(controls[1].enabled);
    EXPECT_FALSE(controls[2].enabled);
    flow.act("back");
    flow.act("skip");
    EXPECT_EQ(flow.ui().screen(), Screen::Exploit);
    flow.act("stop");
    EXPECT_EQ(flow.ui().modal().confirmation(), ConfirmationAction::Stop);
    EXPECT_FALSE(flow.apply_modal(flow.modal_input(ModalInput::Confirm)));
    EXPECT_EQ(fake.operations.exploit().state, ExploitStageState::Searching);
    flow.act("stop");
    flow.modal_input(ModalInput::Right);
    EXPECT_FALSE(flow.apply_modal(flow.modal_input(ModalInput::Confirm)));
    flow.poll(2);
    EXPECT_FALSE(fake.target_scan_running);
    EXPECT_EQ(fake.operations.exploit().state, ExploitStageState::Stopped);
    EXPECT_EQ(flow.focused_id(), "retry");
    flow.act("retry");
    EXPECT_TRUE(fake.target_scan_running);
    EXPECT_EQ(fake.operations.exploit().state, ExploitStageState::Searching);
    EXPECT_EQ(flow.focused_id(), "stop");
}

TEST(Workflow, ExploitVersionMismatchShowsObservedVersion) {
    FakeBusiness fake;
    fake.set_target(backend::MinecraftSupport::Exact11812);
    fake.selected = fake.listed.front();
    fake.operations.set_exploit_searching();
    fake.operations.fail(StageKind::Exploit11812);
    fake.error = "Selected Minecraft game host advertises 1.19.20; "
                 "Minecraft 1.18.12 is required.";
    UiController ui;
    const BusinessSnapshot snapshot = fake.snapshot();
    const ExploitModel model = fake.exploit_model({snapshot, ui, "payload"});
    EXPECT_EQ(model.caution, fake.error);
}

TEST(Workflow, SingleZipStillShowsDestinationAndAllowsEditing) {
    FakeBusiness fake;
    fake.prereqs.payload_zip_paths.resize(1);
    fake.prereqs.payload_zip_infos.resize(1);
    Workflow flow(fake, "payload", {[]() -> std::optional<std::string> { return "custom"; }});
    flow.initialize();
    flow.act("start");
    ASSERT_EQ(flow.ui().screen(), Screen::SelectZip);
    flow.act("folder");
    EXPECT_EQ(flow.payload_dir(), "custom");
    flow.act("next");
    EXPECT_EQ(flow.ui().screen(), Screen::SelectTarget);
    EXPECT_EQ(fake.starts, 0);
    EXPECT_TRUE(flow.go_back());
    EXPECT_EQ(flow.ui().screen(), Screen::SelectZip);
}

TEST(Workflow, LogsFinalZipAndSaveDirectoryBeforeTargetScan) {
    FakeBusiness fake;
    Workflow flow(fake, "payload", {[]() -> std::optional<std::string> { return "custom"; }});
    flow.initialize();
    flow.act("start");
    ASSERT_EQ(flow.ui().screen(), Screen::SelectZip);
    flow.act("zip:/QuickROP/b.zip");
    flow.act("folder");
    EXPECT_TRUE(fake.payload_selections.empty());
    flow.act("next");
    EXPECT_EQ(flow.ui().screen(), Screen::SelectTarget);
    EXPECT_TRUE(fake.target_scan_running);
    EXPECT_EQ(fake.payload_selections,
              (std::vector<std::pair<std::string, std::string>>{{
                  "/QuickROP/b.zip", "user0:/games/com.mojang/resource_packs/custom"}}));
}

TEST(Workflow, FirstPayloadZipIsSelectedWhenChooserOpens) {
    FakeBusiness fake;
    fake.prereqs.payload_zip_path.clear();
    fake.prereqs.payload_zip_paths[1] = "/switch/QuickROP/b.zip";
    fake.prereqs.payload_zip_infos[1].name = "bedropFS-kaihen";
    fake.prereqs.payload_zip_infos[1].version = "0.1.3";
    Workflow flow(fake, "payload", {});
    flow.initialize();
    flow.act("start");
    ASSERT_EQ(flow.ui().screen(), Screen::SelectZip);
    ASSERT_FALSE(fake.prereqs.payload_zip_paths.empty());
    EXPECT_EQ(fake.prereqs.payload_zip_path, fake.prereqs.payload_zip_paths.front());
    EXPECT_EQ(flow.focused_id(), "zip:" + fake.prereqs.payload_zip_paths.front());
    const BusinessSnapshot snapshot = fake.snapshot();
    const ScreenContext context{snapshot, flow.ui(), flow.payload_dir()};
    const ZipModel model = std::get<ZipModel>(controller_for(Screen::SelectZip).model(context));
    ASSERT_FALSE(model.rows.empty());
    EXPECT_TRUE(model.rows.front().selected);
    EXPECT_TRUE(model.rows.front().focused);
    EXPECT_EQ(model.rows.front().path, "sdmc:/QuickROP/a.zip");
    EXPECT_EQ(model.rows.front().title, "a.zip");
    EXPECT_FALSE(model.rows.front().named);
    ASSERT_EQ(model.rows.size(), 2u);
    EXPECT_EQ(model.rows[1].title, "bedropFS-kaihen - v0.1.3");
    EXPECT_EQ(model.rows[1].path, "sdmc:/switch/QuickROP/b.zip");
    EXPECT_TRUE(model.rows[1].named);
    EXPECT_EQ(model.destination, "user0:/games/com.mojang/resource_packs/payload/");
    EXPECT_EQ(flow.payload_dir(), "payload");
}

TEST(Workflow, SummaryExplainsVersionBasedSkips) {
    using backend::MinecraftSupport;
    FakeBusiness fake;
    UiController ui;
    const auto summary = [&] {
        const BusinessSnapshot snapshot = fake.snapshot();
        return std::get<DoneModel>(controller_for(Screen::Done).model(
            {snapshot, ui, "payload"}));
    };
    fake.set_target(MinecraftSupport::Exact11812);
    fake.selected = fake.listed.front();
    EXPECT_EQ(summary().share_11812.detail,
              "Skipped: target already advertises Minecraft 1.18.12.");
    fake.set_target(MinecraftSupport::Between);
    fake.selected = fake.listed.front();
    EXPECT_EQ(summary().share_11812.detail,
              "Skipped: target advertises Minecraft 1.19.20, beyond 1.18.12.");
    EXPECT_EQ(summary().save_write.detail,
              "Skipped: target advertises Minecraft 1.19.20, beyond 1.18.12.");
    const OperationId op = fake.operations.begin_share(StageKind::Share12662);
    fake.operations.finish(StageKind::Share12662, op, true, false);
    EXPECT_EQ(summary().share_12662.detail, "Host reported update transfer complete.");
    fake.set_target(MinecraftSupport::Exact12662);
    fake.selected = fake.listed.front();
    EXPECT_EQ(summary().share_11812.detail,
              "Skipped: target advertises Minecraft 1.26.62, beyond 1.18.12.");
    EXPECT_EQ(summary().save_write.detail,
              "Skipped: target advertises Minecraft 1.26.62, beyond 1.18.12.");
    EXPECT_EQ(summary().share_12662.detail,
              "Skipped: target already advertises Minecraft 1.26.62.");
    fake.set_target(MinecraftSupport::NewerThan12662);
    fake.selected = fake.listed.front();
    const DoneModel too_new = summary();
    for (const DoneResult* item : {&too_new.share_11812, &too_new.save_write,
                                   &too_new.share_12662}) {
        EXPECT_EQ(item->detail,
                  "Skipped: target advertises Minecraft 1.26.63, too new for QuickROP stages.");
        EXPECT_FALSE(item->ok);
        EXPECT_FALSE(item->bad);
    }
    fake.set_target(MinecraftSupport::Unknown);
    fake.selected = fake.listed.front();
    const DoneModel unknown = summary();
    for (const DoneResult* item : {&unknown.share_11812, &unknown.save_write,
                                   &unknown.share_12662}) {
        EXPECT_EQ(item->detail, "Skipped: target's Minecraft version is unavailable.");
    }
}

TEST(Workflow, ChooserSelectsFirstPeerAndKeepsLaterChoice) {
    FakeBusiness fake;
    backend::PeerSummary completed;
    completed.mac = "02:11:22:33:44:01";
    completed.minecraft_support = backend::MinecraftSupport::Exact12662;
    backend::PeerSummary first;
    first.mac = "02:11:22:33:44:02";
    first.minecraft_support = backend::MinecraftSupport::OlderThan11812;
    backend::PeerSummary other = first;
    other.mac = "02:11:22:33:44:03";
    fake.listed = {completed, first, other};
    Workflow flow(fake, "payload", {});
    flow.initialize();
    flow.act("start");
    flow.act("next");
    ASSERT_EQ(flow.ui().screen(), Screen::SelectTarget);
    flow.poll(1);
    ASSERT_TRUE(fake.selected.has_value());
    EXPECT_EQ(fake.selected->mac, completed.mac);
    EXPECT_EQ(flow.focused_id(), "peer:" + completed.mac);
    flow.act("peer:" + other.mac);
    flow.poll(2);
    ASSERT_TRUE(fake.selected.has_value());
    EXPECT_EQ(fake.selected->mac, other.mac);
}

TEST(Workflow, TargetScanIndicatorFollowsLDNWorkerWithOrWithoutRows) {
    FakeBusiness fake;
    UiController ui;
    const auto model = [&] {
        const BusinessSnapshot snapshot = fake.snapshot();
        const ScreenContext context{snapshot, ui, "payload"};
        return std::get<TargetModel>(controller_for(Screen::SelectTarget).model(context));
    };
    fake.target_scan_running = true;
    const TargetModel empty = model();
    EXPECT_TRUE(empty.scanning);
    EXPECT_TRUE(empty.rows.empty());
    backend::PeerSummary peer;
    peer.mac = "02:11:22:33:44:55";
    peer.display_name = "Alex's Switch";
    peer.kind = backend::GroupKind::Update;
    peer.minecraft_version = "1.2.12";
    peer.minecraft_support = backend::MinecraftSupport::OlderThan11812;
    fake.listed.push_back(peer);
    backend::PeerSummary game = peer;
    game.mac = "02:11:22:33:44:56";
    game.display_name = "Alex's World";
    game.kind = backend::GroupKind::Game;
    game.minecraft_version = "1.18.12";
    game.minecraft_support = backend::MinecraftSupport::Exact11812;
    fake.listed.push_back(game);
    const TargetModel listed = model();
    EXPECT_TRUE(listed.scanning);
    ASSERT_EQ(listed.rows.size(), size_t{2});
    EXPECT_EQ(listed.rows[0].title, "Alex's Switch");
    EXPECT_EQ(listed.rows[0].kind, "Update group");
    EXPECT_EQ(listed.rows[0].detail, "Minecraft 1.2.12");
    EXPECT_EQ(listed.rows[1].title, "Alex's World");
    EXPECT_EQ(listed.rows[1].kind, "Game group");
    EXPECT_EQ(listed.rows[1].detail, "Minecraft 1.18.12");
    fake.target_scan_running = false;
    const TargetModel stopped = model();
    EXPECT_FALSE(stopped.scanning);
    ASSERT_EQ(stopped.rows.size(), size_t{2});
}

TEST(Workflow, LogModalOpensWhileStageProgressChanges) {
    FakeBusiness fake;
    Workflow flow(fake, "payload", {});
    flow.initialize();
    const OperationId id = fake.operations.begin_share(StageKind::Share12662);
    flow.toggle_log();
    EXPECT_EQ(flow.ui().modal().kind(), ModalKind::Log);
    fake.operations.share_progress(StageKind::Share12662, id, {128, 256, 1000});
    flow.sync_log_view(60, 0, 16);
    flow.poll(1);
    EXPECT_EQ(flow.ui().modal().kind(), ModalKind::Log);
    EXPECT_EQ(flow.ui().modal().log_top(), 44);
    flow.toggle_log();
    EXPECT_EQ(flow.ui().modal().kind(), ModalKind::None);
    fake.operations.finish(StageKind::Share12662, id, false, true);
}

TEST(Workflow, LogModalBlocksConfirmationAndKeepsScroll) {
    FakeBusiness fake;
    Workflow flow(fake, "payload", {});
    flow.initialize();
    flow.toggle_log();
    ASSERT_EQ(flow.ui().modal().kind(), ModalKind::Log);
    flow.sync_log_view(50, 0, 20);
    flow.modal_input(ModalInput::ScrollUp, 3);
    EXPECT_EQ(flow.ui().modal().log_top(), 27);
    flow.open_confirmation(ConfirmationAction::Exit);
    EXPECT_EQ(flow.ui().modal().kind(), ModalKind::Log);
    flow.modal_input(ModalInput::Dismiss);
    EXPECT_EQ(flow.ui().modal().kind(), ModalKind::None);
    flow.open_confirmation(ConfirmationAction::Exit);
    flow.modal_input(ModalInput::Right);
    const ModalResult result = flow.modal_input(ModalInput::Confirm);
    ASSERT_EQ(result.accepted, ConfirmationAction::Exit);
    EXPECT_TRUE(flow.apply_modal(result));
}

TEST(Workflow, BusinessSnapshotsHaveNoDefaultMutableState) {
    static_assert(!std::is_default_constructible_v<BusinessSnapshot>);
    static_assert(!std::is_aggregate_v<BusinessSnapshot>);
}

TEST(Workflow, ScreenLabelsReturnViews) {
    static_assert(std::is_same_v<decltype(std::declval<const ScreenController&>().title()),
                                 std::string_view>);
    static_assert(std::is_same_v<decltype(std::declval<const ScreenController&>().note()),
                                 std::string_view>);
    EXPECT_EQ(controller_for(Screen::SelectZip).note(),
              "Select the Resource Pack to write to the target's Minecraft save.");
    EXPECT_EQ(controller_for(Screen::SelectTarget).title(), "Choose target");
    EXPECT_EQ(controller_for(Screen::SelectTarget).note(),
              "Select the target console from nearby groups.");
    EXPECT_EQ(controller_for(Screen::Share11812).note(),
              "Shares the Minecraft 1.18.12 update with the selected target.");
    EXPECT_EQ(controller_for(Screen::Share12662).note(),
              "Shares the Minecraft 1.26.62 update with the selected target.");
    EXPECT_EQ(controller_for(Screen::Exploit).note(),
              "Writes the selected ZIP as a Resource Pack into the Minecraft save on the target.");
    EXPECT_EQ(controller_for(Screen::Done).note(),
              "Review what QuickROP observed before continuing in Minecraft.");
}

TEST(Workflow, SystemCheckPassesWhenSigningCompletes) {
    FakeBusiness fake;
    auto& system = fake.prereqs.items[3];
    Workflow flow(fake, "payload", {});
    flow.initialize();
    const auto row = [&] {
        const BusinessSnapshot snapshot = fake.snapshot();
        const ChecklistModel model = std::get<ChecklistModel>(
            controller_for(Screen::Home).model({snapshot, flow.ui(), flow.payload_dir()}));
        EXPECT_EQ(model.rows.size(), size_t{4});
        return model.rows.size() == 4 ? model.rows[3] : ChecklistRow{};
    };
    apply_scan_update(system, {ScanState::Pending, "Validating signed records..."});
    EXPECT_EQ(row().icon, CheckIcon::Pending);
    EXPECT_EQ(row().tone, ChecklistTone::Pending);
    EXPECT_FALSE(flow.buttons().front().enabled);
    apply_scan_update(system, {ScanState::Passed, "Checks passed"});
    EXPECT_EQ(row().icon, CheckIcon::Ok);
    EXPECT_EQ(row().tone, ChecklistTone::Success);
    EXPECT_EQ(row().status, "Checks passed");
    EXPECT_TRUE(flow.buttons().front().enabled);
}

TEST(Workflow, RegisteredLdnMitmBlocksChecklist) {
    FakeBusiness fake;
    apply_scan_update(fake.prereqs.items[3],
                      {ScanState::Failed, std::string(kLdnMitmMustDisable)});
    Workflow flow(fake, "payload", {});
    flow.initialize();
    const BusinessSnapshot snapshot = fake.snapshot();
    const ChecklistModel model = std::get<ChecklistModel>(
        controller_for(Screen::Home).model({snapshot, flow.ui(), flow.payload_dir()}));
    ASSERT_EQ(model.rows.size(), size_t{4});
    EXPECT_EQ(model.rows[3].icon, CheckIcon::Error);
    EXPECT_EQ(model.rows[3].tone, ChecklistTone::Error);
    EXPECT_EQ(model.rows[3].status, kLdnMitmMustDisable);
    EXPECT_FALSE(flow.buttons().front().enabled);
}

TEST(Workflow, ScreenStateIsReadOnlyOutsideWorkflow) {
    static_assert(std::is_same_v<decltype(std::declval<Workflow&>().ui()),
                                 const UiController&>);
}

TEST(Workflow, RejectsInconsistentBusinessSnapshot) {
    BusinessSnapshotFields fields;
    fields.flow_options_ = {EntryRoute::Exploit11812};
    EXPECT_DEATH((void)BusinessSnapshot{std::move(fields)}, "Business snapshot");

    BusinessSnapshotFields single_zip;
    single_zip.flow_options_ = {EntryRoute::Share11812};
    single_zip.prerequisites_.payload_zip_paths = {"/QuickROP/only.zip"};
    EXPECT_EQ(BusinessSnapshot{std::move(single_zip)}.flow_options().route,
              EntryRoute::Share11812);
}
