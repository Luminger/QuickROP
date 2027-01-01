#pragma once

#include "business.hpp"
#include "screen_controller.hpp"
#include "ui_controller.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace quickrop {

struct WorkflowHooks {
    std::function<std::optional<std::string>()> edit_folder;
};

class Workflow {
public:
    Workflow(BusinessSession& business, std::string payload_dir, WorkflowHooks hooks)
        : business_(business), payload_dir_(std::move(payload_dir)), hooks_(std::move(hooks)) {}

    const UiController& ui() const { return ui_; }
    const std::string& payload_dir() const { return payload_dir_; }

    void initialize();
    void poll(std::uint32_t now_ms);
    void begin_checklist_scan();
    bool enter(Screen screen);
    bool advance_screen();
    bool go_back();
    void act(const std::string& id);
    void move_focus(int delta, bool vertical);
    void focus_index(size_t index);
    void activate_focused();
    void handle_y();
    void refresh_payload_zips();
    void restart_stage();
    void cancel_worker();
    ModalResult modal_input(ModalInput input, int lines = 1);
    bool apply_modal(const ModalResult& result);
    void open_confirmation(ConfirmationAction action);
    void toggle_log();
    bool interrupting_stage() const;
    void set_focus_to(const std::string& id);
    void normalize_focus();
    std::string focused_id() const;
    std::vector<FocusTarget> focus_targets() const;
    std::vector<Button> buttons() const;
    std::vector<Button> buttons(const BusinessSnapshot& snapshot) const;
    void sync_log_view(int total_lines, int pruned_lines, int visible_lines);

private:
    void sync_target_scan(std::uint32_t now_ms);

    BusinessSession& business_;
    std::string payload_dir_;
    WorkflowHooks hooks_;
    UiController ui_;
    // The exploit has no Run button: once the host scan finds a verified 1.18.12 game
    // host, the run starts on its own. This marks a screen entry still waiting for that.
    bool exploit_auto_start_pending_ = false;
};

} // namespace quickrop
