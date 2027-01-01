#include "screen_controller.hpp"
#include "app_layout.hpp"

namespace quickrop {
namespace {

class HomeScreen final : public ScreenController {
public:
    Screen screen() const override { return Screen::Home; }
    std::string_view title() const override { return "Checklist"; }
    std::string_view note() const override {
        return "Fix any failed item before continuing.";
    }
    std::vector<Button> buttons(const ScreenContext& context) const override {
        return {{"start", "Let's go!", kCenterButtonRect, true,
                 context.business.prerequisites().all_ok()}};
    }
    ScreenModel model(const ScreenContext& context) const override {
        ChecklistModel model;
        for (const PrereqItem& item : context.business.prerequisites().items) {
            const ChecklistTone tone = item.status_is_error ? ChecklistTone::Error :
                item.pending ? ChecklistTone::Pending :
                item.ok ? ChecklistTone::Success : ChecklistTone::Muted;
            const CheckIcon icon = item.status_is_error ? CheckIcon::Error :
                item.pending ? CheckIcon::Pending :
                item.ok ? CheckIcon::Ok : CheckIcon::Error;
            model.rows.push_back({item.title, item.description, item.status, icon, tone});
        }
        return model;
    }
};

}

const ScreenController& home_controller() {
    static HomeScreen screen;
    return screen;
}

} // namespace quickrop
