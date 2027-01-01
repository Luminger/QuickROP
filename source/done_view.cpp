#include "step_views.hpp"
#include "app_layout.hpp"

namespace quickrop {

void DoneView::draw(const DoneModel& model) {
    const ui::Palette& colors = renderer_.colors();
    // The card already carries each stage's outcome, so the title needs no status.
    const SDL_Rect left = stage_.panel(kStepsCardRect, "Execution summary");
    const DoneResult results[3] = {model.share_11812, model.save_write, model.share_12662};
    const char* titles[3] = {"Share Minecraft 1.18.12", "Run QuickROP exploit",
                             "Share Minecraft 1.26.62"};
    const int row = (left.h) / 3;
    for (int i = 0; i < 3; ++i) {
        const int row_y = left.y + i * row;
        const int icon_y = row_y + 18;
        if (results[i].ok || results[i].bad) {
            renderer_.image(results[i].ok ? "romfs:/icons/status_ok.png" :
                                            "romfs:/icons/status_error.png",
                            left.x + 13, icon_y, 26);
        } else {
            renderer_.stroke_rounded(SDL_Rect{left.x, icon_y - 13, 26, 26},
                                     colors.muted, 13, 2);
            renderer_.fill_rounded(SDL_Rect{left.x + 7, icon_y - 1, 12, 2}, colors.muted, 1);
        }
        const ui::Color title_color = results[i].ok ? colors.text : colors.muted;
        renderer_.text(left.x + 40, row_y, titles[i], TEXT_LEAD, title_color, ui::Align::Left, true);
        renderer_.text_wrapped(left.x + 40, row_y + 30, left.w - 40, results[i].detail, TEXT_NOTE,
                          colors.muted, 4);
        if (i < 2) {
            renderer_.fill_rounded(SDL_Rect{left.x, row_y + row - 8, left.w, 1}, colors.hairline, 0);
        }
    }

    if (model.save_write.ok) {
        std::vector<StepLine> steps{
            {"Restart Minecraft."},
            {"Press {Play} and check whether the pack loads."},
            {"If it is missing, review the execution log."},
        };
        stage_.draw_steps(steps, "", "How to trigger BedROP", kProgressCardRect);
        return;
    }
    std::vector<StepLine> steps{
        {"Check the target's Minecraft version before retrying."},
        {"No Resource Pack write was verified."},
        {"Review the execution log or select another target."},
    };
    stage_.draw_steps(steps, "", "Next steps", kProgressCardRect);
}

} // namespace quickrop
