#include "step_views.hpp"
#include "app_layout.hpp"
#include "screen_flow.hpp"
#include "view_primitives.hpp"

#include <algorithm>

namespace quickrop {

using view_detail::radio_row;
void TargetView::draw(const TargetModel& model) {
    const ui::Palette& colors = renderer_.colors();
    const bool error = !model.error.empty();
    const bool listed = !model.rows.empty();

    // The left card gives two ways to advertise a target group.
    stage_.draw_or_methods(
        "Make a target appear",
        "Host a Minecraft world",
        "Open Minecraft, press Y, choose {Local Network}, then open a world.",
        "Share an update group",
        "Press +, choose {Software Update}, {Match Version with Local Users}, then "
        "{Next}, then {Create Group}.");

    // The scan indicator stays in the heading, even when groups are already listed.
    const SDL_Rect body = stage_.panel(kProgressCardRect, "Nearby groups");
    if (model.scanning) {
        constexpr std::string_view status = "Searching...";
        const int label_y = kProgressCardRect.y + 24 +
            (renderer_.font_height(TEXT_NOTE) - renderer_.font_height(TEXT_SMALL)) / 2;
        const int right = body.x + body.w;
        renderer_.text(right, label_y, status, TEXT_SMALL, colors.accent_text, ui::Align::Right);
        activity_view_.spinner(right - renderer_.text_width(std::string(status), TEXT_SMALL) - 16,
                               label_y + renderer_.font_height(TEXT_SMALL) / 2, 20);
    }
    if (!listed) {
        const int cx = body.x + body.w / 2;
        const int cy = body.y + body.h / 2;
        if (error) {
            renderer_.text(cx, cy - 20, model.error, TEXT_NOTE, colors.error, ui::Align::Center, true);
            renderer_.text(cx, cy + 14, "Leave and return to retry.", TEXT_SMALL, colors.muted,
                      ui::Align::Center);
        } else if (!model.scanning) {
            renderer_.text(cx, cy, "No Minecraft group found.", TEXT_NOTE, colors.muted,
                           ui::Align::Center);
        }
        return;
    }

    const size_t end = std::min(model.rows.size(), model.first_visible + kSelectionRows);
    for (size_t i = model.first_visible; i < end; ++i) {
        const TargetRow& peer = model.rows[i];
        const SDL_Rect row = target_row_rect(i - model.first_visible);
        radio_row(renderer_, row, peer.selected, peer.focused, true);
        const int kind_width = renderer_.text_width(peer.kind, TEXT_SMALL);
        renderer_.clip(SDL_Rect{row.x + 52, row.y, row.w - 76 - kind_width, row.h});
        renderer_.text(row.x + 52, row.y + 10, peer.title, TEXT_BODY,
                       colors.text, ui::Align::Left, true);
        renderer_.clear_clip();
        renderer_.text(row.x + row.w - 12, row.y + 12, peer.kind, TEXT_SMALL,
                       colors.muted, ui::Align::Right);
        renderer_.clip(SDL_Rect{row.x + 52, row.y, row.w - 60, row.h});
        renderer_.text(row.x + 52, row.y + 38, peer.detail, TEXT_SMALL, colors.muted);
        renderer_.clear_clip();
    }
    if (model.rows.size() > kSelectionRows) {
        const SDL_Rect track{kTargetListInner.x + kTargetListInner.w - 4, kTargetListInner.y,
                             4, kTargetRowHeight * static_cast<int>(kSelectionRows)};
        renderer_.fill_rounded(track, colors.track, 2);
        const int thumb_h = std::max(40, static_cast<int>(
            track.h * kSelectionRows / model.rows.size()));
        const size_t scrollable = model.rows.size() - kSelectionRows;
        const int off = scrollable == 0 ? 0 : static_cast<int>(
            (track.h - thumb_h) * model.first_visible / scrollable);
        renderer_.fill_rounded(SDL_Rect{track.x, track.y + off, track.w, thumb_h}, colors.thumb, 2);
    }
}

} // namespace quickrop
