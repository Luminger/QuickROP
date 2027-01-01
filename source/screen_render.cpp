#include "screen_render.hpp"

#include <type_traits>
#include <variant>

namespace quickrop {

void draw_screen_model(ui::Renderer& renderer, ActivityView& activity,
                       const ScreenModel& model) {
    std::visit([&](const auto& screen) {
        using Model = std::decay_t<decltype(screen)>;
        if constexpr (std::is_same_v<Model, ChecklistModel>) {
            ChecklistView(renderer, activity).draw(screen);
        } else if constexpr (std::is_same_v<Model, ZipModel>) {
            ZipView(renderer).draw(screen);
        } else {
            StageView stage(renderer, activity);
            if constexpr (std::is_same_v<Model, TargetModel>) {
                TargetView(renderer, activity, stage).draw(screen);
            } else if constexpr (std::is_same_v<Model, ShareModel>) {
                ShareView(stage).draw(screen);
            } else if constexpr (std::is_same_v<Model, ExploitModel>) {
                ExploitView(stage).draw(screen);
            } else if constexpr (std::is_same_v<Model, DoneModel>) {
                DoneView(renderer, stage).draw(screen);
            }
        }
    }, model);
}

} // namespace quickrop
