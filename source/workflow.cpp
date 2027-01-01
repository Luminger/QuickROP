#include "workflow.hpp"

#include "pack_plan.hpp"
#include "screen_flow.hpp"
#include "stage_copy.hpp"

#include <algorithm>

namespace quickrop {

void Workflow::initialize() {
    business_.initialize_prerequisites();
    normalize_focus();
}

void Workflow::begin_checklist_scan() {
    business_.begin_checklist_scan();
}

void Workflow::open_confirmation(ConfirmationAction action) {
    ui_.modal().open_confirmation(action);
}

void Workflow::toggle_log() {
    if (ui_.modal().kind() == ModalKind::Log) {
        ui_.modal().close();
    } else if (!ui_.modal().active()) {
        ui_.modal().open_log();
    }
}

void Workflow::sync_log_view(int total_lines, int pruned_lines, int visible_lines) {
    ui_.modal().discard_log_lines(pruned_lines);
    ui_.modal().update_log(total_lines, visible_lines);
}

bool Workflow::interrupting_stage() const {
    const auto kind = stage_kind(ui_.screen());
    if (!kind) return false;
    const BusinessSnapshot snapshot = business_.snapshot();
    return confirms_interruption(ui_.screen(), snapshot.running(), snapshot.stage_state(*kind));
}

std::vector<FocusTarget> Workflow::focus_targets() const {
    std::vector<FocusTarget> targets;
    const auto all = buttons();
    targets.reserve(all.size());
    for (const Button& button : all) targets.push_back({button.id, button.enabled});
    return targets;
}

std::vector<Button> Workflow::buttons() const {
    return buttons(business_.snapshot());
}

std::vector<Button> Workflow::buttons(const BusinessSnapshot& snapshot) const {
    return controller_for(ui_.screen()).buttons({snapshot, ui_, payload_dir_});
}

std::string Workflow::focused_id() const {
    const auto all = buttons();
    if (ui_.focus() < 0 || ui_.focus() >= static_cast<int>(all.size())) return {};
    return all[ui_.focus()].id;
}

void Workflow::set_focus_to(const std::string& id) {
    const BusinessSnapshot snapshot = business_.snapshot();
    ui_.focus_id(focus_targets(), id, snapshot.prerequisites().payload_zip_paths.size(),
                 snapshot.peers().size());
}

void Workflow::normalize_focus() {
    ui_.normalize(focus_targets());
}

void Workflow::move_focus(int delta, bool vertical) {
    const BusinessSnapshot snapshot = business_.snapshot();
    ui_.move(focus_targets(), delta, vertical,
             snapshot.prerequisites().payload_zip_paths.size(), snapshot.peers().size());
}

void Workflow::focus_index(size_t index) {
    ui_.focus_index(focus_targets(), index);
}

void Workflow::activate_focused() {
    const auto all = buttons();
    if (ui_.focus() < 0 || ui_.focus() >= static_cast<int>(all.size())) return;
    if (!all[ui_.focus()].enabled) return;
    act(all[ui_.focus()].id);
}

bool Workflow::enter(Screen screen) {
    BusinessSnapshot snapshot = business_.snapshot();
    const FlowOptions options = snapshot.flow_options();
    if (!ui_.can_enter(screen, options)) return false;
    business_.cancel_worker(stage_kind(ui_.screen()));
    business_.cancel_target_scan();
    business_.forget_worker_event();
    ui_.enter(screen, options);
    exploit_auto_start_pending_ = false;
    const auto kind = stage_kind(screen);
    const StageState state = kind ? snapshot.stage_state(*kind) : StageState::Idle;
    if (screen == Screen::SelectTarget ||
        (screen == Screen::Exploit && stage_block_message(snapshot, *kind).empty() &&
         (state == StageState::Idle || state == StageState::Scanning ||
          state == StageState::Ready))) {
        exploit_auto_start_pending_ = screen == Screen::Exploit;
        business_.start_target_scan(screen == Screen::Exploit ? ScanMode::Exploit :
                                                               ScanMode::Chooser);
    }
    // Eligible shares start on entry unless they already completed.
    const bool is_share = screen == Screen::Share11812 || screen == Screen::Share12662;
    bool share_started = false;
    if (is_share && kind && stage_block_message(snapshot, *kind).empty() &&
        state != StageState::Complete &&
        (state == StageState::Idle || business_.restart_stage(*kind))) {
        business_.start_worker(*kind, pack::payload_destination(payload_dir_));
        share_started = business_.snapshot().running();
    }
    const bool exploit_searching = screen == Screen::Exploit &&
        business_.snapshot().stage_state(StageKind::Exploit11812) == StageState::Scanning;
    if (screen == Screen::SelectZip &&
        snapshot.prerequisites().payload_zip_path.empty() &&
        !snapshot.prerequisites().payload_zip_paths.empty()) {
        business_.choose_payload_zip(snapshot.prerequisites().payload_zip_paths.front());
        snapshot = business_.snapshot();
    }
    const PrereqResult& prerequisites = snapshot.prerequisites();
    if (screen == Screen::SelectZip && !prerequisites.payload_zip_paths.empty()) {
        set_focus_to("zip:" + prerequisites.payload_zip_path);
    } else if (share_started || exploit_searching) {
        set_focus_to("stop");
    } else if (kind && state == StageState::Complete && !snapshot.running() &&
               (screen != Screen::Exploit || snapshot.exploit_succeeded())) {
        set_focus_to("next");
    } else if (kind && (state == StageState::Stopped || state == StageState::Failed)) {
        set_focus_to("retry");
    } else {
        set_focus_to(std::string(focus_button(screen)));
    }
    normalize_focus();
    return true;
}

bool Workflow::advance_screen() {
    if (ui_.modal().active()) return false;
    const auto next = forward_screen(ui_.screen(), business_.snapshot().flow_options());
    if (!next) return false;
    return enter(*next);
}

bool Workflow::go_back() {
    if (ui_.modal().active()) return false;
    const auto previous = back_screen(ui_.screen());
    if (!previous) return false;
    return enter(*previous);
}

void Workflow::act(const std::string& id) {
    if (ui_.modal().active()) return;
    const BusinessSnapshot before = business_.snapshot();
    const auto all = buttons(before);
    const auto found = std::find_if(all.begin(), all.end(), [&](const Button& button) {
        return button.id == id && button.enabled;
    });
    if (found == all.end()) return;
    const ScreenIntent intent = controller_for(ui_.screen()).intent(id);
    switch (intent.action) {
        case ScreenAction::SelectZip:
            business_.choose_payload_zip(intent.value);
            break;
        case ScreenAction::SelectTarget:
            business_.choose_target(intent.value);
            break;
        case ScreenAction::ChangeFolder:
            if (hooks_.edit_folder) {
                if (const auto name = hooks_.edit_folder()) payload_dir_ = *name;
            }
            break;
        case ScreenAction::Advance: {
            const Screen screen = ui_.screen();
            if (screen == Screen::SelectTarget && !business_.refresh_selected_target()) return;
            if (screen == Screen::SelectZip &&
                before.prerequisites().payload_zip_path.empty()) return;
            const auto kind = stage_kind(screen);
            if (kind) {
                if (before.running() || before.stage_state(*kind) != StageState::Complete ||
                    (screen == Screen::Exploit && !before.exploit_succeeded())) return;
            }
            if (screen == Screen::SelectZip) {
                business_.note_payload_selection(pack::payload_destination(payload_dir_));
            }
            advance_screen();
            break;
        }
        case ScreenAction::Start:
            if (ui_.screen() == Screen::Home) advance_screen();
            break;
        case ScreenAction::Retry:
            if (!interrupting_stage()) restart_stage();
            break;
        case ScreenAction::Stop:
            if (interrupting_stage()) open_confirmation(ConfirmationAction::Stop);
            break;
        case ScreenAction::Back:
            if (!interrupting_stage()) go_back();
            break;
        case ScreenAction::Skip:
            if (!interrupting_stage()) advance_screen();
            break;
        case ScreenAction::Close:
            open_confirmation(ConfirmationAction::Exit);
            break;
        case ScreenAction::None: break;
    }
}

void Workflow::cancel_worker() {
    const auto kind = stage_kind(ui_.screen());
    if (!kind) return;
    if (ui_.screen() == Screen::Exploit &&
        business_.snapshot().stage_state(*kind) == StageState::Scanning) {
        exploit_auto_start_pending_ = false;
        business_.cancel_target_scan();
    }
    business_.cancel_worker(kind);
}

void Workflow::restart_stage() {
    const Screen screen = ui_.screen();
    const auto kind = stage_kind(screen);
    if (!kind || !business_.restart_stage(*kind)) return;
    if (screen == Screen::Exploit) {
        exploit_auto_start_pending_ = true;
        set_focus_to("stop");
    } else {
        business_.start_worker(*kind, pack::payload_destination(payload_dir_));
        set_focus_to("stop");
    }
    normalize_focus();
}

void Workflow::refresh_payload_zips() {
    business_.refresh_payload_zips();
    ui_.reset_zip_page();
    const BusinessSnapshot snapshot = business_.snapshot();
    const std::string& selected = snapshot.prerequisites().payload_zip_path;
    set_focus_to(selected.empty() ? "folder" : "zip:" + selected);
    normalize_focus();
}

void Workflow::handle_y() {
    if (ui_.screen() == Screen::Home) business_.begin_checklist_scan();
    else if (ui_.screen() == Screen::SelectZip) refresh_payload_zips();
}

ModalResult Workflow::modal_input(ModalInput input, int lines) {
    return ui_.modal().input(input, lines);
}

bool Workflow::apply_modal(const ModalResult& result) {
    if (!result.accepted) return false;
    switch (*result.accepted) {
        case ConfirmationAction::Exit: return true;
        case ConfirmationAction::Back: go_back(); break;
        case ConfirmationAction::Skip: advance_screen(); break;
        case ConfirmationAction::Restart: restart_stage(); break;
        case ConfirmationAction::Stop: cancel_worker(); break;
    }
    return false;
}

void Workflow::sync_target_scan(std::uint32_t now_ms) {
    const Screen screen = ui_.screen();
    if (screen != Screen::SelectTarget && screen != Screen::Exploit) return;
    const std::string old_focus = focused_id();
    const ScanUpdate update = business_.sync_target_scan(
        screen == Screen::Exploit ? ScanMode::Exploit : ScanMode::Chooser, now_ms);
    const BusinessSnapshot snapshot = business_.snapshot();
    ui_.clamp_page(snapshot.prerequisites().payload_zip_paths.size(), snapshot.peers().size());
    if (screen == Screen::Exploit) {
        // No Run button: start the exploit as soon as the host scan verifies a 1.18.12
        // game host, the same way a share begins on entry.
        if (update.host_ready && exploit_auto_start_pending_ && !ui_.modal().active() &&
            !snapshot.running()) {
            exploit_auto_start_pending_ = false;
            business_.start_worker(StageKind::Exploit11812,
                                   pack::payload_destination(payload_dir_));
            if (business_.snapshot().running()) set_focus_to("stop");
            normalize_focus();
        }
        return;
    }
    const auto& peers = snapshot.peers();
    const auto& selected = snapshot.target();
    const auto found = std::find_if(peers.begin(), peers.end(), [&](const auto& peer) {
        return selected && peer.mac == selected->mac;
    });
    const auto first = peers.begin();
    if (found == peers.end() && first != peers.end()) business_.choose_target(first->mac);
    if (update.first_results && old_focus == "back") {
        const auto focus = found != peers.end() ? found : first;
        if (focus != peers.end()) {
            set_focus_to("peer:" + focus->mac);
            return;
        }
    }
    if (focused_id() != old_focus) {
        const auto& peers = snapshot.peers();
        const bool present = old_focus == "next" ||
            std::any_of(peers.begin(), peers.end(), [&](const auto& peer) {
                return old_focus == "peer:" + peer.mac;
            });
        set_focus_to(present ? old_focus : "back");
    }
}

void Workflow::poll(std::uint32_t now_ms) {
    const std::string previous_zip_focus = ui_.screen() == Screen::SelectZip ? focused_id() : "";
    business_.sync_checklist();
    if (ui_.screen() == Screen::SelectZip) {
        const BusinessSnapshot snapshot = business_.snapshot();
        const auto& paths = snapshot.prerequisites().payload_zip_paths;
        ui_.clamp_page(paths.size(), snapshot.peers().size());
        if (previous_zip_focus.starts_with("zip:") &&
            std::find(paths.begin(), paths.end(), previous_zip_focus.substr(4)) == paths.end() &&
            !snapshot.prerequisites().payload_zip_path.empty()) {
            set_focus_to("zip:" + snapshot.prerequisites().payload_zip_path);
        }
    }
    sync_target_scan(now_ms);
    if (const auto done = business_.consume_worker_done()) {
        (void)done;
        const Screen screen = ui_.screen();
        const auto kind = stage_kind(screen);
        const BusinessSnapshot snapshot = business_.snapshot();
        const StageState state = kind ? snapshot.stage_state(*kind) : StageState::Idle;
        if (state == StageState::Complete) {
            if (screen != Screen::Exploit || snapshot.exploit_succeeded())
                set_focus_to("next");
        } else if (kind && (state == StageState::Failed || state == StageState::Stopped)) {
            set_focus_to("retry");
        }
        normalize_focus();
    }
    normalize_focus();
}

} // namespace quickrop
