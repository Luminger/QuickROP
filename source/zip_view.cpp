#include "step_views.hpp"
#include "app_layout.hpp"
#include "screen_flow.hpp"
#include "view_primitives.hpp"

#include <algorithm>

namespace quickrop {

using view_detail::radio_row;

void ZipView::draw(const ZipModel& model) {
    const ui::Palette& colors = renderer_.colors();

    // Destination bar: where the pack lands, with a clear button to change it.
    renderer_.fill_rounded(kZipBarRect, colors.surface, 12);
    renderer_.stroke_rounded(kZipBarRect, colors.border, 12, 2);
    renderer_.text(kZipBarRect.x + 24, kZipBarRect.y + 10, "Destination folder", TEXT_SMALL,
              colors.muted);
    SDL_Rect dest_clip{kZipBarRect.x + 24, kZipBarRect.y + 30,
                       kZipChangeRect.x - (kZipBarRect.x + 24) - 20, 24};
    renderer_.clip(dest_clip);
    renderer_.text(kZipBarRect.x + 24, kZipBarRect.y + 30, model.destination, TEXT_NOTE, colors.text,
              ui::Align::Left, false, true);
    renderer_.clear_clip();
    // Match the secondary action buttons; the focus ring carries the focus state.
    const bool change_focused = model.change_focused;
    renderer_.fill_rounded(kZipChangeRect, colors.surface, 10);
    renderer_.stroke_rounded(kZipChangeRect, colors.border, 10, 2);
    if (change_focused) {
        const SDL_Rect ring{kZipChangeRect.x - 5, kZipChangeRect.y - 5, kZipChangeRect.w + 10,
                            kZipChangeRect.h + 10};
        renderer_.stroke_rounded(ring, colors.focus, 14, 3);
    }
    renderer_.text(kZipChangeRect.x + kZipChangeRect.w / 2,
              kZipChangeRect.y + (kZipChangeRect.h - renderer_.font_height(TEXT_NOTE, true)) / 2 - 1,
              "Change folder", TEXT_NOTE, colors.text, ui::Align::Center, true);

    // Pack list, with a heading so it reads as a pair with the destination bar.
    renderer_.fill_rounded(kZipListRect, colors.surface, 12);
    renderer_.stroke_rounded(kZipListRect, colors.border, 12, 2);
    renderer_.text(kZipListRect.x + 28, kZipListRect.y + 20, "Available payloads", TEXT_NOTE,
              colors.muted);
    const size_t end = std::min(model.rows.size(), model.first_visible + kZipRows);
    for (size_t i = model.first_visible; i < end; ++i) {
        const ZipRow& item = model.rows[i];
        const SDL_Rect row = zip_row_rect(i - model.first_visible);
        radio_row(renderer_, row, item.selected, item.focused, true);
        const SDL_Rect clip{row.x + 56, row.y, row.w - 70, row.h};
        renderer_.clip(clip);
        renderer_.text(row.x + 56, row.y + 9, item.title, TEXT_LEAD, colors.text, ui::Align::Left,
                       item.named, !item.named);
        renderer_.text(row.x + 56, row.y + 37, item.path, TEXT_SMALL, colors.text,
                       ui::Align::Left, false, true);
        renderer_.clear_clip();
    }
    if (model.rows.size() > kZipRows) {
        const SDL_Rect track{kZipListRect.x + kZipListRect.w - 20,
                             kZipListRect.y + kZipListHeadingHeight, 4,
                             kZipRowHeight * static_cast<int>(kZipRows)};
        renderer_.fill_rounded(track, colors.track, 2);
        const int thumb_h = std::max(40, static_cast<int>(track.h * kZipRows /
                                                          model.rows.size()));
        const size_t scrollable = model.rows.size() - kZipRows;
        const int off = scrollable == 0 ? 0 : static_cast<int>(
            (track.h - thumb_h) * model.first_visible / scrollable);
        renderer_.fill_rounded(SDL_Rect{track.x, track.y + off, track.w, thumb_h}, colors.thumb, 2);
    }
}

} // namespace quickrop
