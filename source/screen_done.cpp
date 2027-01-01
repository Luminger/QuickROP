#include "screen_controller.hpp"
#include "app_layout.hpp"

namespace quickrop {
namespace {

DoneResult skipped_stage(StageKind stage,
                         const std::optional<backend::PeerSummary>& target) {
    if (!target) return {"Not run.", false, false};
    using backend::MinecraftSupport;
    const MinecraftSupport version = target->minecraft_support;
    if (version == MinecraftSupport::Unknown)
        return {"Skipped: target's Minecraft version is unavailable.", false, false};
    if (version == MinecraftSupport::NewerThan12662)
        return {"Skipped: target advertises Minecraft " + target->minecraft_version +
                ", too new for QuickROP stages.", false, false};
    if (stage == StageKind::Share12662 && version == MinecraftSupport::Exact12662)
        return {"Skipped: target already advertises Minecraft 1.26.62.", false, false};
    if (stage == StageKind::Share11812 && version == MinecraftSupport::Exact11812)
        return {"Skipped: target already advertises Minecraft 1.18.12.", false, false};
    if (stage != StageKind::Share12662 &&
        (version == MinecraftSupport::Between || version == MinecraftSupport::Exact12662))
        return {"Skipped: target advertises Minecraft " + target->minecraft_version +
                ", beyond 1.18.12.", false, false};
    return {"Not run.", false, false};
}

DoneResult describe_share(ShareStageState state, StageKind kind,
                          const std::optional<backend::PeerSummary>& target) {
    switch (state) {
        case ShareStageState::Complete:
            return DoneResult{"Host reported update transfer complete.", true, false};
        case ShareStageState::Stopped:
            return DoneResult{"Stopped before it finished.", false, true};
        case ShareStageState::Failed:
            return DoneResult{"Failed before it finished.", false, true};
        default:
            return skipped_stage(kind, target);
    }
}

DoneResult describe_exploit(const ExploitStageSnapshot& snapshot,
                            const std::optional<backend::PeerSummary>& target) {
    switch (snapshot.state) {
        case ExploitStageState::Complete:
            return snapshot.succeeded ?
                DoneResult{"Native save write and Commit reported.", true, false} :
                DoneResult{"Finished without a verified save write.", false, true};
        case ExploitStageState::Stopped:
            return DoneResult{"Stopped before it finished.", false, true};
        case ExploitStageState::Failed:
            return DoneResult{"Failed before it finished.", false, true};
        default:
            return skipped_stage(StageKind::Exploit11812, target);
    }
}

DoneModel done_model(const ScreenContext& context) {
    const auto& target = context.business.target();
    return DoneModel{
        describe_share(context.business.share_stage(StageKind::Share11812).state,
                       StageKind::Share11812, target),
        describe_exploit(context.business.exploit_stage(), target),
        describe_share(context.business.share_stage(StageKind::Share12662).state,
                       StageKind::Share12662, target),
    };
}

class DoneScreen final : public ScreenController {
public:
    Screen screen() const override { return Screen::Done; }
    std::string_view title() const override { return "Summary"; }
    std::string_view note() const override {
        return "Review what QuickROP observed before continuing in Minecraft.";
    }
    std::vector<Button> buttons(const ScreenContext&) const override {
        return {{"back", "Back", kBackButtonRect, false, true},
                {"close", "Close", kAdvanceButtonRect, true, true}};
    }
    ScreenModel model(const ScreenContext& context) const override {
        return done_model(context);
    }
};

}

const ScreenController& done_controller() {
    static DoneScreen screen;
    return screen;
}

} // namespace quickrop
