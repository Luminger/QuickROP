#include "screen_controller.hpp"
#include "app_layout.hpp"
#include "screen_flow.hpp"

#include <algorithm>

namespace quickrop {
namespace {

class TargetScreen final : public ScreenController {
public:
    Screen screen() const override { return Screen::SelectTarget; }
    std::string_view title() const override { return "Choose target"; }
    std::string_view note() const override {
        return "Select the target console from nearby groups.";
    }
    std::vector<Button> buttons(const ScreenContext& context) const override {
        std::vector<Button> buttons;
        const auto& peers = context.business.peers();
        const size_t top = context.ui.target_top();
        for (size_t i = 0; i < peers.size(); ++i) {
            const bool visible = i >= top && i < top + kSelectionRows;
            const SDL_Rect row = visible ? target_row_rect(i - top) : SDL_Rect{0, 0, 0, 0};
            buttons.push_back({"peer:" + peers[i].mac, "", row, false, true});
        }
        buttons.push_back({"back", "Back", kBackButtonRect, false, true});
        const auto& selected = context.business.target();
        const bool present = selected && std::any_of(peers.begin(), peers.end(),
            [&](const auto& peer) { return peer.mac == selected->mac; });
        buttons.push_back({"next", "Next", kAdvanceButtonRect, true, present});
        return buttons;
    }
    ScreenIntent intent(const std::string& id) const override {
        if (id.starts_with("peer:")) return {ScreenAction::SelectTarget, id.substr(5)};
        return ScreenController::intent(id);
    }
    ScreenModel model(const ScreenContext& context) const override {
        TargetModel model;
        model.error = context.business.target_error();
        model.first_visible = context.ui.target_top();
        model.scanning = context.business.target_scanning();
        const auto buttons = this->buttons(context);
        const int focus = context.ui.focus();
        const std::string focused = focus >= 0 && focus < static_cast<int>(buttons.size()) ?
            buttons[focus].id : "";
        for (const auto& peer : context.business.peers()) {
            const bool update = peer.kind == backend::GroupKind::Update;
            const std::string name = peer.display_name.empty() ?
                (update ? "Version-match host" : "Minecraft game host") : peer.display_name;
            const std::string version = peer.minecraft_version.empty() ?
                "Minecraft version unavailable" : "Minecraft " + peer.minecraft_version;
            model.rows.push_back({name, update ? "Update group" : "Game group", version,
                context.business.target() && context.business.target()->mac == peer.mac,
                focused == "peer:" + peer.mac});
        }
        return model;
    }
};

}

const ScreenController& target_controller() {
    static TargetScreen screen;
    return screen;
}

} // namespace quickrop
