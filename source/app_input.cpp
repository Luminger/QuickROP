#include "app.hpp"
#include "app_layout.hpp"
#include "pack_plan.hpp"
#include "scope_exit.hpp"

#include <cmath>

namespace quickrop {

void App::open_confirmation(ConfirmationAction action) {
    workflow_.open_confirmation(action);
}

void App::apply_modal(const ModalResult& result) {
    if (workflow_.apply_modal(result)) quit_ = true;
}

void App::handle_tap(int x, int y) {
    const auto inside = [&](const SDL_Rect& rect) {
        return x >= rect.x && y >= rect.y && x < rect.x + rect.w && y < rect.y + rect.h;
    };
    if (workflow_.ui().modal().confirmation()) {
        if (inside(kConfirmNoRect)) {
            apply_modal(workflow_.modal_input(ModalInput::Dismiss));
        } else if (inside(kConfirmYesRect)) {
            apply_modal(workflow_.modal_input(ModalInput::Right));
            apply_modal(workflow_.modal_input(ModalInput::Confirm));
        }
        return;
    }
    const auto buttons = workflow_.buttons();
    for (size_t i = 0; i < buttons.size(); ++i) {
        const SDL_Rect& rect = buttons[i].rect;
        if (buttons[i].enabled && inside(rect)) {
            workflow_.focus_index(i);
            workflow_.act(buttons[i].id);
            return;
        }
    }
}

std::optional<std::string> App::prompt_payload_dir() {
    SwkbdConfig kbd;
    if (R_FAILED(swkbdCreate(&kbd, 0))) return std::nullopt;
    ScopeExit close{[&] { swkbdClose(&kbd); }};
    swkbdConfigMakePresetDefault(&kbd);
    swkbdConfigSetType(&kbd, SwkbdType_Normal);
    swkbdConfigSetHeaderText(&kbd, "Payload folder name");
    swkbdConfigSetGuideText(&kbd, "Letters, digits, _ and - (max 32)");
    swkbdConfigSetInitialText(&kbd, workflow_.payload_dir().c_str());
    swkbdConfigSetStringLenMax(&kbd, pack::kPayloadDirMax);
    char result[pack::kPayloadDirMax + 1] = {};
    if (R_FAILED(swkbdShow(&kbd, result, sizeof(result)))) return std::nullopt;
    const std::string name(result);
    return pack::valid_payload_dir(name) ? std::optional<std::string>(name) : std::nullopt;
}

void App::handle_touch(bool touching, int x, int y) {
    const ModalMachine& modal = workflow_.ui().modal();
    if (touching && !touch_down_) {
        if (modal.kind() == ModalKind::Log) {
            if (x >= kLogCloseRect.x && x < kLogCloseRect.x + kLogCloseRect.w &&
                y >= kLogCloseRect.y && y < kLogCloseRect.y + kLogCloseRect.h) {
                apply_modal(workflow_.modal_input(ModalInput::Confirm));
                log_dragging_ = false;
            } else {
                log_dragging_ = true;
                log_drag_accum_ = 0;
                touch_last_y_ = y;
            }
        } else {
            log_dragging_ = false;
            handle_tap(x, y);
        }
    } else if (touching && log_dragging_ && modal.kind() == ModalKind::Log) {
        log_drag_accum_ += touch_last_y_ - y;
        touch_last_y_ = y;
        while (log_drag_accum_ >= kLogLineHeight) {
            apply_modal(workflow_.modal_input(ModalInput::ScrollDown));
            log_drag_accum_ -= kLogLineHeight;
        }
        while (log_drag_accum_ <= -kLogLineHeight) {
            apply_modal(workflow_.modal_input(ModalInput::ScrollUp));
            log_drag_accum_ += kLogLineHeight;
        }
    } else if (!touching) {
        log_dragging_ = false;
        log_drag_accum_ = 0;
    }
    touch_down_ = touching;
}

void App::handle_modal_pad(u64 down) {
    const ModalMachine& modal = workflow_.ui().modal();
    if (modal.kind() == ModalKind::Confirmation) {
        if (down & HidNpadButton_B) apply_modal(workflow_.modal_input(ModalInput::Dismiss));
        else if (down & HidNpadButton_Left) apply_modal(workflow_.modal_input(ModalInput::Left));
        else if (down & HidNpadButton_Right) apply_modal(workflow_.modal_input(ModalInput::Right));
        else if (down & HidNpadButton_A) apply_modal(workflow_.modal_input(ModalInput::Confirm));
        if (modal.kind() != ModalKind::Confirmation) return;
        const HidAnalogStickState stick = padGetStickPos(&pad_, 0);
        const int direction = stick.x > 15000 ? 1 : stick.x < -15000 ? -1 : 0;
        if (direction != 0 && (direction != stick_dir_ ||
            armTicksToNs(armGetSystemTick()) >= stick_next_ns_)) {
            apply_modal(workflow_.modal_input(direction > 0 ? ModalInput::Right : ModalInput::Left));
            stick_next_ns_ = armTicksToNs(armGetSystemTick()) + 200'000'000ULL;
        }
        stick_dir_ = direction;
        return;
    }
    if (modal.kind() != ModalKind::Log) return;
    if (down & (HidNpadButton_A | HidNpadButton_B | HidNpadButton_Plus | HidNpadButton_X)) {
        apply_modal(workflow_.modal_input(ModalInput::Dismiss));
        return;
    }
    if (down & HidNpadButton_Up) apply_modal(workflow_.modal_input(ModalInput::ScrollUp));
    if (down & HidNpadButton_Down) apply_modal(workflow_.modal_input(ModalInput::ScrollDown));
    const int step = log_step_for_sticks_y(padGetStickPos(&pad_, 0).y,
                                          padGetStickPos(&pad_, 1).y);
    const int direction = (step > 0) - (step < 0);
    if (direction != 0) {
        const u64 now = armTicksToNs(armGetSystemTick());
        const bool fresh = direction != log_stick_dir_;
        if (fresh || now >= log_stick_next_ns_) {
            apply_modal(workflow_.modal_input(step > 0 ? ModalInput::ScrollDown : ModalInput::ScrollUp,
                                    std::abs(step)));
            log_stick_next_ns_ = now + (fresh ? 250'000'000ULL : 110'000'000ULL);
        }
    }
    log_stick_dir_ = direction;
}

void App::handle_host_pad(u64 down) {
    if (workflow_.ui().modal().active()) return;
    if (down & HidNpadButton_Plus) {
        open_confirmation(ConfirmationAction::Exit);
        return;
    }
    if (down & HidNpadButton_X) {
        workflow_.toggle_log();
        return;
    }
    if (down & HidNpadButton_Minus) toggle_theme();
    if (down & HidNpadButton_Y) workflow_.handle_y();
    const HidAnalogStickState stick = padGetStickPos(&pad_, 0);
    const bool vertical = std::abs(stick.y) > std::abs(stick.x);
    const int direction = vertical ? focus_step_for_stick_y(stick.y) :
        stick.x > 15000 ? 1 : stick.x < -15000 ? -1 : 0;
    if (direction != 0) {
        const u64 now = armTicksToNs(armGetSystemTick());
        const bool fresh = direction != stick_dir_ || vertical != stick_dir_vertical_;
        if ((fresh || now >= stick_next_ns_) &&
            !(down & (HidNpadButton_Left | HidNpadButton_Right |
                      HidNpadButton_Up | HidNpadButton_Down))) {
            workflow_.move_focus(direction, vertical);
            stick_next_ns_ = now + (fresh ? 350'000'000ULL : 120'000'000ULL);
        }
    }
    stick_dir_ = direction;
    stick_dir_vertical_ = vertical;
    if (down & HidNpadButton_Left) workflow_.move_focus(-1, false);
    if (down & HidNpadButton_Right) workflow_.move_focus(1, false);
    if (down & HidNpadButton_Up) workflow_.move_focus(-1, true);
    if (down & HidNpadButton_Down) workflow_.move_focus(1, true);
    if (down & HidNpadButton_A) workflow_.activate_focused();
}

void App::handle_modal_key(SDL_Keycode key, ModalKind route) {
    const ModalMachine& modal = workflow_.ui().modal();
    if (modal.kind() != route) return;
    if (route == ModalKind::Confirmation) {
        switch (key) {
            case SDLK_ESCAPE: apply_modal(workflow_.modal_input(ModalInput::Dismiss)); break;
            case SDLK_RETURN:
            case SDLK_SPACE: apply_modal(workflow_.modal_input(ModalInput::Confirm)); break;
            case SDLK_LEFT: apply_modal(workflow_.modal_input(ModalInput::Left)); break;
            case SDLK_RIGHT: apply_modal(workflow_.modal_input(ModalInput::Right)); break;
            default: break;
        }
        return;
    }
    if (route != ModalKind::Log) return;
    switch (key) {
        case SDLK_ESCAPE:
        case SDLK_x:
        case SDLK_RETURN:
        case SDLK_SPACE: apply_modal(workflow_.modal_input(ModalInput::Dismiss)); break;
        case SDLK_UP: apply_modal(workflow_.modal_input(ModalInput::ScrollUp)); break;
        case SDLK_DOWN: apply_modal(workflow_.modal_input(ModalInput::ScrollDown)); break;
        case SDLK_PAGEUP: apply_modal(workflow_.modal_input(ModalInput::ScrollUp, kLogVisibleLines)); break;
        case SDLK_PAGEDOWN: apply_modal(workflow_.modal_input(ModalInput::ScrollDown, kLogVisibleLines)); break;
        default: break;
    }
}

void App::handle_host_key(SDL_Keycode key) {
    if (workflow_.ui().modal().active()) return;
    switch (key) {
        case SDLK_ESCAPE:
            if (workflow_.ui().screen() == Screen::Home) {
                open_confirmation(ConfirmationAction::Exit);
            } else {
                workflow_.act("back");
            }
            break;
        case SDLK_RETURN:
        case SDLK_SPACE: workflow_.activate_focused(); break;
        case SDLK_LEFT: workflow_.move_focus(-1, false); break;
        case SDLK_RIGHT: workflow_.move_focus(1, false); break;
        case SDLK_UP: workflow_.move_focus(-1, true); break;
        case SDLK_DOWN: workflow_.move_focus(1, true); break;
        case SDLK_x: workflow_.toggle_log(); break;
        case SDLK_MINUS:
        case SDLK_KP_MINUS: toggle_theme(); break;
        case SDLK_y: workflow_.handle_y(); break;
        default: break;
    }
}

void App::handle_events() {
    padUpdate(&pad_);
    const u64 down = padGetButtonsDown(&pad_);
    HidTouchScreenState touch{};
    const bool touching = hidGetTouchScreenStates(&touch, 1) > 0 && touch.count > 0;
    const ModalKind route = workflow_.ui().modal().kind();
    handle_touch(touching, touching ? touch.touches[0].x : 0,
                 touching ? touch.touches[0].y : 0);
    if (route == ModalKind::None) handle_host_pad(down);
    else handle_modal_pad(down);
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        if (event.type == SDL_QUIT) {
            quit_ = true;
            continue;
        }
        if (event.type != SDL_KEYDOWN) continue;
        if (route == ModalKind::None) handle_host_key(event.key.keysym.sym);
        else handle_modal_key(event.key.keysym.sym, route);
    }
}

} // namespace quickrop
