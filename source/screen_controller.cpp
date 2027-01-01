#include "screen_controller.hpp"
#include "app_layout.hpp"

#include <cstdlib>

namespace quickrop {

ScreenIntent ScreenController::intent(const std::string& id) const {
    if (id == "next") return {ScreenAction::Advance, {}};
    if (id == "start") return {ScreenAction::Start, {}};
    if (id == "retry") return {ScreenAction::Retry, {}};
    if (id == "stop") return {ScreenAction::Stop, {}};
    if (id == "back") return {ScreenAction::Back, {}};
    if (id == "skip") return {ScreenAction::Skip, {}};
    if (id == "close") return {ScreenAction::Close, {}};
    return {};
}

std::vector<Button> StageScreenController::buttons(const ScreenContext& context) const {
    const Screen id = screen();
    const auto kind = stage_kind(id);
    if (!kind) return {};
    const StageState state = context.business.stage_state(*kind);
    const StageButtons policy = stage_buttons(
        id, state, context.business.running(),
        context.business.eligibility(*kind) == StageBlock::None,
        context.business.exploit_succeeded());
    const StageControls& controls = policy.controls;
    const StageAdvance& advance = policy.advance;
    std::vector<Button> result{
        {"back", "Back", kBackButtonRect, false, controls.back_enabled}};
    // Every stage auto-starts. An empty center id would draw an unfocusable button.
    if (!controls.center_id.empty()) {
        result.push_back({std::string(controls.center_id), std::string(controls.center_label),
                          kCenterButtonRect, !advance.primary, controls.center_enabled});
    }
    result.push_back({std::string(advance.id), std::string(advance.label),
                      kAdvanceButtonRect, advance.primary, controls.advance_enabled});
    return result;
}

const ScreenController& controller_for(Screen screen) {
    switch (screen) {
        case Screen::Home: return home_controller();
        case Screen::SelectZip: return zip_controller();
        case Screen::SelectTarget: return target_controller();
        case Screen::Share11812: return share_11812_controller();
        case Screen::Exploit: return exploit_controller();
        case Screen::Share12662: return share_12662_controller();
        case Screen::Done: return done_controller();
    }
    std::abort();
}

} // namespace quickrop
