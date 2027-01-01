#include "app.hpp"
#include "app_layout.hpp"
#include "step_views.hpp"

#include <algorithm>

namespace quickrop {

void App::draw() {
    const BusinessSnapshot snapshot = session_.snapshot();
    renderer_.begin_frame(renderer_.colors().background);
    draw_header(snapshot);
    draw_title();
    const ScreenModel model = controller_for(workflow_.ui().screen()).model(
        {snapshot, workflow_.ui(), workflow_.payload_dir()});
    draw_screen_model(renderer_, activity_view_, model);
    const auto buttons = workflow_.buttons(snapshot);
    const int focus = workflow_.ui().focus();
    for (size_t i = 0; i < buttons.size(); ++i) {
        draw_button(buttons[i], static_cast<int>(i) == focus);
    }
    draw_footer();
    if (workflow_.ui().modal().kind() == ModalKind::Log) draw_log_modal();
    if (workflow_.ui().modal().kind() == ModalKind::Confirmation) draw_confirmation();
}

void App::draw_header(const BusinessSnapshot& snapshot) {
    const ui::Palette& colors = renderer_.colors();
    renderer_.fill_rounded(SDL_Rect{0, 0, SCREEN_WIDTH, HEADER_HEIGHT}, colors.surface, 0);
    renderer_.image("romfs:/icons/logo.png", MARGIN + 22, 32, 44);
    renderer_.text(MARGIN + 60, 9, "QuickROP", 22, colors.text, ui::Align::Left, true);
    // The subtitle carries the version and where to get it, so the footer stays clean.
    const std::string version = "v" QUICKROP_VERSION " by Luminger";
    renderer_.text(MARGIN + 60, 38, version, TEXT_SMALL, colors.muted);
    renderer_.text(MARGIN + 60 + renderer_.text_width(version + "  ", TEXT_SMALL), 38,
              "https://github.com/Luminger/QuickROP", TEXT_SMALL, colors.accent_text);

    const FlowOptions options = snapshot.flow_options();
    const int step = screen_step(workflow_.ui().screen(), options);
    const std::string label = workflow_.ui().screen() == Screen::Done ? "Done!" :
        step == 0 && stage_index(workflow_.ui().screen()) >= 0 ? "Skipped for this target" :
        step == 0 ? "Optional step" :
        "Step " + std::to_string(step) + " of " + std::to_string(screen_step_count(options));
    const int step_y = (HEADER_HEIGHT - renderer_.font_height(TEXT_NOTE, true)) / 2 - 1;
    renderer_.text(SCREEN_WIDTH - MARGIN, step_y, label, TEXT_NOTE, colors.muted,
              ui::Align::Right, true);
    renderer_.fill_rounded(SDL_Rect{0, HEADER_HEIGHT - 1, SCREEN_WIDTH, 1}, colors.border, 0);
}

void App::draw_title() {
    const ui::Palette& colors = renderer_.colors();
    const ScreenController& screen = controller_for(workflow_.ui().screen());
    renderer_.text(MARGIN, TITLE_TOP, screen.title(), TEXT_TITLE, colors.text, ui::Align::Left, true);
    renderer_.text(MARGIN, NOTE_TOP, screen.note(), TEXT_NOTE, colors.muted);
}

void App::draw_footer() {
    // The log modal covers the screen and draws its own controls, so the host footer
    // is neither shown nor active while it is open.
    if ((workflow_.ui().modal().kind() == ModalKind::Log)) return;
    const ui::Palette& colors = renderer_.colors();
    const int y = SCREEN_HEIGHT - FOOTER_HEIGHT;
    renderer_.fill_rounded(SDL_Rect{0, y, SCREEN_WIDTH, FOOTER_HEIGHT}, colors.surface, 0);
    renderer_.fill_rounded(SDL_Rect{0, y, SCREEN_WIDTH, 1}, colors.border, 0);

    const int hint_y = y + (FOOTER_HEIGHT - renderer_.font_height(TEXT_NOTE)) / 2;
    int left = MARGIN;
    const auto hint_left = [&](const std::string& glyph, const std::string& label) {
        draw_glyph(left + 14, y + 24, glyph);
        renderer_.text(left + 36, hint_y, label, TEXT_NOTE, colors.muted);
        left += 36 + renderer_.text_width(label, TEXT_NOTE) + 24;
    };
    const auto hint_right = [&](const std::string& glyph, const std::string& label,
                                int right_x) -> int {
        const int start_x = right_x - (28 + 8 + renderer_.text_width(label, TEXT_NOTE));
        draw_glyph(start_x + 14, y + 24, glyph);
        renderer_.text(start_x + 36, hint_y, label, TEXT_NOTE, colors.muted);
        return start_x;
    };
    const int right_edge = SCREEN_WIDTH - MARGIN;
    if (workflow_.ui().modal().confirmation()) {
        hint_left("B", "Cancel");
        hint_right("A", "Select", right_edge);
        return;
    }
    hint_left("+", "Exit");
    hint_left("-", "Theme");
    hint_left("X", "View log");
    if (workflow_.ui().screen() == Screen::Home) {
        hint_right("Y", "Recheck", hint_right("A", "Select", right_edge) - 24);
    } else if (workflow_.ui().screen() == Screen::SelectZip) {
        // Y rescans the folder so a pack added in the background shows up.
        hint_right("Y", "Refresh", hint_right("A", "Select", right_edge) - 24);
    } else {
        // The target chooser scans continuously; other screens have no Y action.
        hint_right("A", "Select", right_edge);
    }
}

void App::draw_glyph(int cx, int cy, const std::string& label) {
    std::string path = "romfs:/icons/control_plus";
    if (label == "A") {
        path = "romfs:/icons/control_A";
    } else if (label == "R") {
        path = "romfs:/icons/control_stick_r";
    } else if (label == "B") {
        path = "romfs:/icons/control_B";
    } else if (label == "Y") {
        path = "romfs:/icons/control_Y";
    } else if (label == "X") {
        path = "romfs:/icons/control_X";
    } else if (label == "-") {
        path = "romfs:/icons/control_minus";
    }
    path += renderer_.colors().dark ? "_dark.png" : ".png";
    renderer_.image(path, cx, cy, 28);
}

void App::draw_confirmation() {
    if (!workflow_.ui().modal().confirmation()) return;
    ConfirmationModel model{};
    switch (*workflow_.ui().modal().confirmation()) {
        case ConfirmationAction::Exit:
            model.title = "Exit QuickROP?";
            model.detail = "Any running QuickROP stage will be stopped.";
            break;
        case ConfirmationAction::Back:
            model.title = "Stop and go back?";
            model.detail = "The active transfer or exploit will stop. Progress may be lost.";
            break;
        case ConfirmationAction::Skip:
            model.title = "Stop and skip?";
            model.detail = "The active transfer or exploit will stop. Progress may be lost.";
            break;
        case ConfirmationAction::Restart:
            model.title = "Stop and restart?";
            model.detail = "The active transfer or exploit will stop. Progress may be lost.";
            break;
        case ConfirmationAction::Stop:
            model.title = workflow_.ui().screen() == Screen::Exploit ? "Stop exploit?" : "Stop sharing?";
            model.detail = "This stage will stop. You can retry it here.";
            break;
    }
    model.yes_focused = workflow_.ui().modal().yes_focused();
    ConfirmationView(renderer_).draw(model);
}

void App::refresh_log_view() {
    if (workflow_.ui().modal().kind() != ModalKind::Log) return;
    const bool updated = log_store_.try_take_snapshot(log_snapshot_);
    LogView view(renderer_);
    workflow_.sync_log_view(static_cast<int>(log_snapshot_.lines.size()),
                            updated ? log_snapshot_.pruned : 0,
                            view.visible_lines(log_snapshot_.lines));
    if (updated) log_snapshot_.pruned = 0;
}

void App::draw_log_modal() {
    LogView(renderer_).draw({"Execution log", log_snapshot_.path, log_snapshot_.lines,
                             workflow_.ui().modal().log_top()});
}

void App::draw_button(const Button& button, bool focused) {
    // peer/zip rows and the folder button draw themselves inside their views.
    if (button.id.rfind("peer:", 0) == 0 || button.id.rfind("zip:", 0) == 0 ||
        button.id == "folder") return;
    const ui::Palette& colors = renderer_.colors();
    constexpr int kRadius = 12;
    if (!button.enabled) {
        renderer_.fill_rounded(button.rect, colors.disabled, kRadius);
        renderer_.stroke_rounded(button.rect, colors.disabled_border, kRadius, 2);
    } else if (button.id == "stop") {
        renderer_.fill_rounded(button.rect, colors.danger, kRadius);
        renderer_.stroke_rounded(button.rect, colors.danger_border, kRadius, 2);
    } else if (button.primary) {
        renderer_.fill_rounded(button.rect, colors.accent, kRadius);
        renderer_.stroke_rounded(button.rect, colors.accent_text, kRadius, 2);
    } else {
        renderer_.fill_rounded(button.rect, colors.surface, kRadius);
        renderer_.stroke_rounded(button.rect, colors.border, kRadius, 2);
    }
    if (focused && button.enabled) {
        SDL_Rect ring{button.rect.x - 5, button.rect.y - 5, button.rect.w + 10,
                      button.rect.h + 10};
        renderer_.stroke_rounded(ring, colors.focus, kRadius + 5, 3);
    }
    const int th = renderer_.font_height(TEXT_LEAD, true);
    const int ty = button.rect.y + (button.rect.h - th) / 2 - 2;
    ui::Color text_color = colors.text;
    if (!button.enabled) {
        text_color = colors.disabled_text;
    } else if (button.primary || button.id == "stop") {
        text_color = colors.on_accent;
    }
    renderer_.text(button.rect.x + button.rect.w / 2, ty, button.label, TEXT_LEAD, text_color,
              ui::Align::Center, true);
}

} // namespace quickrop
