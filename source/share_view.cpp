#include "step_views.hpp"

namespace quickrop {

void ShareView::draw(const ShareModel& model) {
    stage_.draw_steps(model.steps, model.caution);
    if (!model.unavailable_reason.empty()) {
        stage_.draw_unavailable(model.unavailable_reason);
        return;
    }
    stage_.draw_phases(model.phases);
}

} // namespace quickrop
