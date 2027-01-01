#include "step_views.hpp"
#include "app_layout.hpp"

namespace quickrop {

void ConfirmationView::draw(const ConfirmationModel& model) {
    const ui::Palette& colors = renderer_.colors();
    renderer_.fill_rounded(SDL_Rect{0, 0, SCREEN_WIDTH, SCREEN_HEIGHT}, colors.overlay, 0);
    const SDL_Rect card = kConfirmCardRect;
    renderer_.fill_rounded(card, colors.surface, 14);
    renderer_.stroke_rounded(card, colors.border, 14, 2);
    renderer_.text(SCREEN_WIDTH / 2, card.y + 38, model.title, 28, colors.text,
              ui::Align::Center, true);
    renderer_.text(SCREEN_WIDTH / 2, card.y + 84, model.detail, TEXT_BODY, colors.muted,
              ui::Align::Center);
    renderer_.fill_rounded(SDL_Rect{card.x + 2, kConfirmNoRect.y, card.w - 4, 1}, colors.border, 0);
    renderer_.fill_rounded(SDL_Rect{kConfirmYesRect.x, kConfirmNoRect.y + 1, 1,
                               kConfirmNoRect.h - 3}, colors.border, 0);
    const auto draw_choice = [&](const SDL_Rect& rect, const char* label, bool focused) {
        if (focused) {
            const SDL_Rect highlight{rect.x + 7, rect.y + 7, rect.w - 14, rect.h - 14};
            renderer_.fill_rounded(highlight, colors.select, 10);
            renderer_.stroke_rounded(highlight, colors.focus, 10, 3);
        }
        const int text_y = rect.y + (rect.h - renderer_.font_height(TEXT_LEAD, true)) / 2 - 2;
        renderer_.text(rect.x + rect.w / 2, text_y, label, TEXT_LEAD,
                  focused ? colors.accent_text : colors.text, ui::Align::Center, true);
    };
    draw_choice(kConfirmNoRect, "No", !model.yes_focused);
    draw_choice(kConfirmYesRect, "Yes", model.yes_focused);
}

} // namespace quickrop
