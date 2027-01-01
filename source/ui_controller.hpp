#pragma once

#include "screen_flow.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

namespace quickrop {

enum class ConfirmationAction {
    Exit,
    Back,
    Skip,
    Restart,
    Stop,
};

enum class ModalKind { None, Log, Confirmation };
enum class ModalInput { Dismiss, Confirm, Left, Right, ScrollUp, ScrollDown };

struct ModalResult {
    std::optional<ConfirmationAction> accepted;
};

class ModalMachine {
public:
    ModalKind kind() const;
    bool active() const;
    std::optional<ConfirmationAction> confirmation() const;
    bool yes_focused() const;
    int log_top() const;
    void update_log(int total_lines, int visible_lines);
    void discard_log_lines(int removed);
    void open_log();
    void open_confirmation(ConfirmationAction action);
    ModalResult input(ModalInput input, int lines = 1);
    void close();

private:
    struct Closed {};
    struct LogState {
        int top = 0;
        int count = 0;
        int visible = 1;
        bool follow = true;
    };
    struct ConfirmationState {
        ConfirmationAction action;
        bool yes_focused = false;
    };
    std::variant<Closed, LogState, ConfirmationState> state_;
};

struct FocusTarget {
    std::string id;
    bool enabled;
};

struct ScreenState {
    int focus = 0;
    size_t first_visible = 0;
    std::string pending_focus;
};

class UiController {
public:
    Screen screen() const { return screen_; }
    int focus() const { return active_state().focus; }
    size_t zip_top() const { return state(Screen::SelectZip).first_visible; }
    size_t target_top() const { return state(Screen::SelectTarget).first_visible; }
    ModalMachine& modal() { return modal_; }
    const ModalMachine& modal() const { return modal_; }
    bool can_enter(Screen screen, FlowOptions options) const;
    bool enter(Screen screen, FlowOptions options);
    bool advance(FlowOptions options);
    bool back(FlowOptions options);
    void focus_id(const std::vector<FocusTarget>& buttons, const std::string& id,
                  size_t zip_rows, size_t target_rows);
    void normalize(const std::vector<FocusTarget>& buttons);
    void move(const std::vector<FocusTarget>& buttons, int delta, bool vertical,
              size_t zip_rows, size_t target_rows);
    void clamp_page(size_t zip_rows, size_t target_rows);
    void reset_zip_page() { state(Screen::SelectZip).first_visible = 0; }
    void focus_index(const std::vector<FocusTarget>& buttons, size_t index);

private:
    ScreenState& state(Screen screen) { return screens_.at(static_cast<size_t>(screen)); }
    const ScreenState& state(Screen screen) const {
        return screens_.at(static_cast<size_t>(screen));
    }
    ScreenState& active_state() { return state(screen_); }
    const ScreenState& active_state() const { return state(screen_); }

    Screen screen_ = Screen::Home;
    ModalMachine modal_;
    std::array<ScreenState, static_cast<size_t>(Screen::Done) + 1> screens_;
};

}
