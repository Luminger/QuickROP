#include "step_views.hpp"
#include "app_layout.hpp"
#include "view_primitives.hpp"

namespace quickrop {

using view_detail::draw_description;

namespace {
constexpr int kCardPadX = 32;

void draw_status(ui::Renderer& renderer, int right, int y, const std::string& status,
                 ui::Color color, ChecklistTone tone) {
    const std::string command = "ldn_mitm";
    const size_t at = tone == ChecklistTone::Error ? status.find(command) : std::string::npos;
    if (at == std::string::npos) {
        renderer.text(right, y, status, TEXT_NOTE, color, ui::Align::Right);
        return;
    }
    const std::string before = status.substr(0, at);
    const std::string after = status.substr(at + command.size());
    const int before_width = renderer.text_width(before, TEXT_NOTE);
    const int chip_width = renderer.text_width(command, TEXT_NOTE, true) + 20;
    const int x = right - before_width - chip_width - renderer.text_width(after, TEXT_NOTE);
    renderer.text(x, y, before, TEXT_NOTE, color);
    view_detail::draw_command_chip(renderer, x + before_width, y, TEXT_NOTE, command,
                                   chip_width, 26, view_detail::ChipStyle::Error);
    renderer.text(x + before_width + chip_width, y, after, TEXT_NOTE, color);
}
}

void ChecklistView::draw(const ChecklistModel& model) {
    const ui::Palette& colors = renderer_.colors();
    renderer_.fill_rounded(kContentRect, colors.surface, 12);
    renderer_.stroke_rounded(kContentRect, colors.border, 12, 2);
    const size_t count = model.rows.size();
    if (count == 0) return;
    // Fixed, comfortable rows from the top with a description line, rather than four
    // items stretched across the whole card with big gaps between them.
    constexpr int kRow = 92;
    const int top = kContentRect.y + (kContentRect.h - static_cast<int>(count) * kRow) / 2;
    for (size_t i = 0; i < count; ++i) {
        const auto& item = model.rows[i];
        const int row_y = top + static_cast<int>(i) * kRow;
        const int center_y = row_y + kRow / 2;
        activity_view_.check_icon(kContentRect.x + kCardPadX + 14, center_y, item.icon, 30);
        renderer_.text(kContentRect.x + kCardPadX + 52, center_y - 24, item.title, TEXT_LEAD,
                  colors.text, ui::Align::Left, true);
        // Any path in the description reads as a path: monospace and a touch brighter.
        draw_description(renderer_, kContentRect.x + kCardPadX + 52, center_y + 6, TEXT_SMALL,
                         item.description, colors.muted, colors.text);
        const SDL_Rect status_clip{kContentRect.x + 520, row_y,
                                   kContentRect.w - 520 - kCardPadX, kRow};
        renderer_.clip(status_clip);
        // Centre the status on the row, like the icon on the left, rather than aligning
        // it to the heading.
        const ui::Color status_color = item.tone == ChecklistTone::Pending ? colors.accent_text :
            item.tone == ChecklistTone::Error ? colors.error :
            item.tone == ChecklistTone::Success ? colors.success : colors.muted;
        draw_status(renderer_, kContentRect.x + kContentRect.w - kCardPadX,
                    center_y - renderer_.font_height(TEXT_NOTE) / 2, item.status,
                    status_color, item.tone);
        renderer_.clear_clip();
        if (i + 1 < count) {
            renderer_.fill_rounded(SDL_Rect{kContentRect.x + kCardPadX, row_y + kRow - 1,
                                       kContentRect.w - kCardPadX * 2, 1}, colors.hairline, 0);
        }
    }
}

} // namespace quickrop
