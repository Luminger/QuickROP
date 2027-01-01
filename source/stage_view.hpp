#pragma once

#include "activity_view.hpp"
#include "app_layout.hpp"
#include "stage_text.hpp"
#include "ui.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace quickrop {

class StageView {
public:
    StageView(ui::Renderer& renderer, ActivityView& activity)
        : renderer_(renderer), activity_view_(activity) {}

    void draw_steps(const std::vector<StepLine>& steps, const std::string& caution,
                    std::string_view heading = "Steps", const SDL_Rect& rect = kStepsCardRect);
    // Two either/or methods in one card, split by an "OR" divider.
    void draw_or_methods(std::string_view heading, const std::string& label_a,
                         const std::string& text_a, const std::string& label_b,
                         const std::string& text_b);
    void draw_phases(const std::vector<PhaseLine>& phases);
    void draw_unavailable(const std::string& reason);
    // Return a titled card's content rectangle for screens that draw their own rows.
    SDL_Rect panel(const SDL_Rect& rect, std::string_view heading) { return card(rect, heading); }

private:
    SDL_Rect card(const SDL_Rect& rect, std::string_view heading);
    int draw_marked_text(int x, int y, int width, const std::string& text, bool draw,
                         bool muted = false);

    ui::Renderer& renderer_;
    ActivityView& activity_view_;
};

} // namespace quickrop
