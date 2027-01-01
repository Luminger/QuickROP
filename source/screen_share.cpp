#include "screen_controller.hpp"

namespace quickrop {
namespace {

class ShareScreen final : public StageScreenController {
public:
    explicit ShareScreen(Screen screen) : StageScreenController(screen) {}
    std::string_view title() const override {
        return screen() == Screen::Share11812 ? "Share Minecraft 1.18.12" :
                                               "Share Minecraft 1.26.62";
    }
    std::string_view note() const override {
        return screen() == Screen::Share11812 ?
            "Shares the Minecraft 1.18.12 update with the selected target." :
            "Shares the Minecraft 1.26.62 update with the selected target.";
    }
    ScreenModel model(const ScreenContext& context) const override {
        const bool version_unknown = context.business.target() &&
            context.business.target()->minecraft_support == backend::MinecraftSupport::Unknown;
        const ShareStageSnapshot snapshot = context.business.share_stage(*stage_kind(screen()));
        const StagePresentation presentation = share_presentation(
            snapshot, *stage_kind(screen()), version_unknown);
        const ShareModel model{stage_block_message(context.business, *stage_kind(screen())),
                               share_steps(), presentation.caution, presentation.phases};
        return model;
    }
};

} // namespace

const ScreenController& share_11812_controller() {
    static ShareScreen screen(Screen::Share11812);
    return screen;
}

const ScreenController& share_12662_controller() {
    static ShareScreen screen(Screen::Share12662);
    return screen;
}

} // namespace quickrop
