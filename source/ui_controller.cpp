#include "ui_controller.hpp"

#include <algorithm>
#include <cstdint>
#include <utility>

namespace quickrop {

ModalKind ModalMachine::kind() const {
    if (std::holds_alternative<LogState>(state_)) return ModalKind::Log;
    if (std::holds_alternative<ConfirmationState>(state_)) return ModalKind::Confirmation;
    return ModalKind::None;
}

bool ModalMachine::active() const { return kind() != ModalKind::None; }

std::optional<ConfirmationAction> ModalMachine::confirmation() const {
    const auto* confirm = std::get_if<ConfirmationState>(&state_);
    return confirm ? std::optional{confirm->action} : std::nullopt;
}

bool ModalMachine::yes_focused() const {
    const auto* confirm = std::get_if<ConfirmationState>(&state_);
    return confirm && confirm->yes_focused;
}

int ModalMachine::log_top() const {
    const auto* log = std::get_if<LogState>(&state_);
    return log ? log->top : 0;
}

void ModalMachine::update_log(int total_lines, int visible_lines) {
    auto* log = std::get_if<LogState>(&state_);
    if (!log) return;
    log->count = std::max(0, total_lines);
    log->visible = std::max(1, visible_lines);
    const int max_top = std::max(0, log->count - log->visible);
    log->top = log->follow ? max_top : std::clamp(log->top, 0, max_top);
}

void ModalMachine::discard_log_lines(int removed) {
    auto* log = std::get_if<LogState>(&state_);
    if (!log || removed <= 0) return;
    log->count = std::max(0, log->count - removed);
    log->top = std::max(0, log->top - removed);
}

void ModalMachine::open_log() {
    if (!active()) state_ = LogState{};
}

void ModalMachine::open_confirmation(ConfirmationAction action) {
    if (!active()) state_ = ConfirmationState{action, false};
}

ModalResult ModalMachine::input(ModalInput input, int lines) {
    ModalResult result{};
    if (auto* log = std::get_if<LogState>(&state_)) {
        switch (input) {
            case ModalInput::Dismiss:
            case ModalInput::Confirm: close(); break;
            case ModalInput::ScrollUp:
            case ModalInput::ScrollDown: {
                const int max_top = std::max(0, log->count - log->visible);
                const int delta = std::max(1, lines) *
                    (input == ModalInput::ScrollDown ? 1 : -1);
                log->top = std::clamp(log->top + delta, 0, max_top);
                log->follow = log->top >= max_top;
                break;
            }
            case ModalInput::Left:
            case ModalInput::Right: break;
        }
        return result;
    }
    auto* confirm = std::get_if<ConfirmationState>(&state_);
    if (!confirm) return result;
    switch (input) {
        case ModalInput::Dismiss: close(); break;
        case ModalInput::Confirm:
            if (confirm->yes_focused) result.accepted = confirm->action;
            close();
            break;
        case ModalInput::Left: confirm->yes_focused = false; break;
        case ModalInput::Right: confirm->yes_focused = true; break;
        case ModalInput::ScrollUp:
        case ModalInput::ScrollDown: break;
    }
    return result;
}

void ModalMachine::close() { state_ = Closed{}; }

bool UiController::can_enter(Screen screen, FlowOptions options) const {
    if (modal_.active()) return false;
    return forward_screen(screen_, options) == screen ||
           back_screen(screen_) == screen;
}

bool UiController::enter(Screen screen, FlowOptions options) {
    if (!can_enter(screen, options)) return false;
    screen_ = screen;
    active_state() = {};
    return true;
}

bool UiController::advance(FlowOptions options) {
    const auto next = forward_screen(screen_, options);
    return next && enter(*next, options);
}

bool UiController::back(FlowOptions options) {
    const auto previous = back_screen(screen_);
    return previous && enter(*previous, options);
}

void UiController::normalize(const std::vector<FocusTarget>& buttons) {
    if (modal_.active()) return;
    ScreenState& current = active_state();
    if (!current.pending_focus.empty()) {
        std::string pending = std::move(current.pending_focus);
        current.pending_focus.clear();
        const size_t zip_rows = screen_ == Screen::SelectZip && buttons.size() >= 3 ?
            buttons.size() - 3 : 0;
        const size_t target_rows = screen_ == Screen::SelectTarget && buttons.size() >= 2 ?
            buttons.size() - 2 : 0;
        focus_id(buttons, pending, zip_rows, target_rows);
    }
    if (current.focus >= 0 && current.focus < static_cast<int>(buttons.size()) &&
        buttons[current.focus].enabled) return;
    for (size_t i = 0; i < buttons.size(); ++i) {
        if (buttons[i].enabled) {
            current.focus = static_cast<int>(i);
            return;
        }
    }
    current.focus = 0;
}

void UiController::focus_id(const std::vector<FocusTarget>& buttons, const std::string& id,
                            size_t zip_rows, size_t target_rows) {
    ScreenState& current = active_state();
    if (modal_.active()) {
        current.pending_focus = id;
        return;
    }
    for (size_t i = 0; i < buttons.size(); ++i) {
        if (buttons[i].id != id || !buttons[i].enabled) continue;
        current.focus = static_cast<int>(i);
        if (screen_ == Screen::SelectZip && i < zip_rows)
            current.first_visible = page_for_row(i, kZipRows);
        if (screen_ == Screen::SelectTarget && i < target_rows)
            current.first_visible = page_for_row(i);
        return;
    }
    normalize(buttons);
}

void UiController::move(const std::vector<FocusTarget>& buttons, int delta, bool vertical,
                        size_t zip_rows, size_t target_rows) {
    if (modal_.active() || (delta != -1 && delta != 1) || buttons.empty()) return;
    ScreenState& current = active_state();
    if (screen_ == Screen::SelectZip || screen_ == Screen::SelectTarget) {
        std::vector<uint8_t> enabled;
        enabled.reserve(buttons.size());
        for (const FocusTarget& button : buttons) enabled.push_back(button.enabled ? 1 : 0);
        if (screen_ == Screen::SelectZip) {
            current.focus = zip_focus_index(current.focus, delta, vertical, enabled, zip_rows);
            if (current.focus >= 0 && static_cast<size_t>(current.focus) < zip_rows)
                current.first_visible = page_for_row(static_cast<size_t>(current.focus), kZipRows);
        } else {
            current.focus = selection_focus_index(current.focus, delta, vertical,
                                                   enabled, target_rows);
            if (current.focus >= 0 && static_cast<size_t>(current.focus) < target_rows)
                current.first_visible = page_for_row(static_cast<size_t>(current.focus));
        }
        return;
    }
    const int count = static_cast<int>(buttons.size());
    for (int step = 1; step <= count; ++step) {
        int index = (current.focus + delta * step) % count;
        if (index < 0) index += count;
        if (buttons[index].enabled) {
            current.focus = index;
            return;
        }
    }
}

void UiController::focus_index(const std::vector<FocusTarget>& buttons, size_t index) {
    if (modal_.active() || index >= buttons.size() || !buttons[index].enabled) return;
    ScreenState& current = active_state();
    current.focus = static_cast<int>(index);
    if (screen_ == Screen::SelectZip && index + 3 < buttons.size())
        current.first_visible = page_for_row(index, kZipRows);
    if (screen_ == Screen::SelectTarget && index + 2 < buttons.size())
        current.first_visible = page_for_row(index);
}

void UiController::clamp_page(size_t zip_rows, size_t target_rows) {
    size_t& zip_top = state(Screen::SelectZip).first_visible;
    size_t& target_top = state(Screen::SelectTarget).first_visible;
    zip_top = zip_rows == 0 ? 0 : std::min(zip_top, page_for_row(zip_rows - 1, kZipRows));
    target_top = target_rows == 0 ? 0 :
        std::min(target_top, page_for_row(target_rows - 1));
}

} // namespace quickrop
