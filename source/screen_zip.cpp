#include "screen_controller.hpp"
#include "app_layout.hpp"
#include "pack_plan.hpp"
#include "screen_flow.hpp"
#include "sd_path.hpp"

#include <utility>

namespace quickrop {
namespace {

class ZipScreen final : public ScreenController {
public:
    Screen screen() const override { return Screen::SelectZip; }
    std::string_view title() const override { return "Choose a payload ZIP"; }
    std::string_view note() const override {
        return "Select the Resource Pack to write to the target's Minecraft save.";
    }
    std::vector<Button> buttons(const ScreenContext& context) const override {
        std::vector<Button> buttons;
        const PrereqResult& prerequisites = context.business.prerequisites();
        const size_t top = context.ui.zip_top();
        for (size_t i = 0; i < prerequisites.payload_zip_paths.size(); ++i) {
            const bool visible = i >= top && i < top + kZipRows;
            const SDL_Rect row = visible ? zip_row_rect(i - top) : SDL_Rect{0, 0, 0, 0};
            buttons.push_back({"zip:" + prerequisites.payload_zip_paths[i], "", row,
                               false, true});
        }
        buttons.push_back({"folder", "Change folder", kZipChangeRect, false, true});
        buttons.push_back({"back", "Back", kBackButtonRect, false, true});
        buttons.push_back({"next", "Next", kAdvanceButtonRect, true,
                           !prerequisites.payload_zip_path.empty()});
        return buttons;
    }
    ScreenIntent intent(const std::string& id) const override {
        if (id.starts_with("zip:")) return {ScreenAction::SelectZip, id.substr(4)};
        if (id == "folder") return {ScreenAction::ChangeFolder, {}};
        return ScreenController::intent(id);
    }
    ScreenModel model(const ScreenContext& context) const override {
        ZipModel model;
        model.first_visible = context.ui.zip_top();
        model.destination = pack::payload_destination(context.payload_dir) + "/";
        const PrereqResult& prerequisites = context.business.prerequisites();
        const auto buttons = this->buttons(context);
        const int focus = context.ui.focus();
        const std::string focused = focus >= 0 && focus < static_cast<int>(buttons.size()) ?
            buttons[focus].id : "";
        model.change_focused = focused == "folder";
        for (size_t i = 0; i < prerequisites.payload_zip_paths.size(); ++i) {
            const std::string& path = prerequisites.payload_zip_paths[i];
            const bool has_info = i < prerequisites.payload_zip_infos.size();
            const size_t slash = path.find_last_of('/');
            const std::string filename = path.substr(slash == std::string::npos ? 0 : slash + 1);
            const bool named = has_info && !prerequisites.payload_zip_infos[i].name.empty();
            std::string title = named ? prerequisites.payload_zip_infos[i].name : filename;
            if (has_info && !prerequisites.payload_zip_infos[i].version.empty()) {
                title += " - v" + prerequisites.payload_zip_infos[i].version;
            }
            model.rows.push_back({std::move(title), sd_display(path), named,
                                  prerequisites.payload_zip_path == path,
                                  focused == "zip:" + path});
        }
        return model;
    }
};

}

const ScreenController& zip_controller() {
    static ZipScreen screen;
    return screen;
}

} // namespace quickrop
