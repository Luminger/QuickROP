#pragma once

#include "step_views.hpp"

#include <variant>

namespace quickrop {

using ScreenModel = std::variant<ChecklistModel, ZipModel, TargetModel, ShareModel,
                                 ExploitModel, DoneModel>;

void draw_screen_model(ui::Renderer& renderer, ActivityView& activity,
                       const ScreenModel& model);

} // namespace quickrop
