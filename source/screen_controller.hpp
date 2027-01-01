#pragma once

#include "app_screen.hpp"
#include "business.hpp"
#include "screen_render.hpp"
#include "stage_copy.hpp"
#include "stage_presentation.hpp"
#include "ui_controller.hpp"

#include <SDL.h>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace quickrop {

struct Button {
    std::string id;
    std::string label;
    SDL_Rect rect{};
    bool primary = false;
    bool enabled = true;
};

enum class ScreenAction {
    None,
    SelectZip,
    SelectTarget,
    ChangeFolder,
    Advance,
    Start,
    Retry,
    Stop,
    Back,
    Skip,
    Close,
};

struct ScreenIntent {
    ScreenAction action = ScreenAction::None;
    std::string value;
};

constexpr std::optional<StageKind> stage_kind(Screen screen) {
    switch (screen) {
        case Screen::Share11812: return StageKind::Share11812;
        case Screen::Exploit: return StageKind::Exploit11812;
        case Screen::Share12662: return StageKind::Share12662;
        case Screen::Home:
        case Screen::SelectZip:
        case Screen::SelectTarget:
        case Screen::Done: return std::nullopt;
    }
    return std::nullopt;
}

static_assert(stage_index(StageKind::Share11812) == stage_index(Screen::Share11812));
static_assert(stage_index(StageKind::Exploit11812) == stage_index(Screen::Exploit));
static_assert(stage_index(StageKind::Share12662) == stage_index(Screen::Share12662));

struct ScreenContext {
    const BusinessSnapshot& business;
    const UiController& ui;
    const std::string& payload_dir;
};

class ScreenController {
public:
    virtual ~ScreenController() = default;
    virtual Screen screen() const = 0;
    virtual std::string_view title() const = 0;
    virtual std::string_view note() const = 0;
    virtual std::vector<Button> buttons(const ScreenContext& context) const = 0;
    virtual ScreenIntent intent(const std::string& id) const;
    virtual ScreenModel model(const ScreenContext& context) const = 0;
};

class StageScreenController : public ScreenController {
public:
    explicit StageScreenController(Screen id) : screen_(id) {}
    Screen screen() const override { return screen_; }
    std::vector<Button> buttons(const ScreenContext& context) const override;

private:
    Screen screen_;
};

inline std::string stage_block_message(const BusinessSnapshot& business, StageKind kind) {
    const auto& target = business.target();
    return stage_block_message(business.eligibility(kind),
                               target ? target->minecraft_version : "");
}

const ScreenController& controller_for(Screen screen);

const ScreenController& home_controller();
const ScreenController& zip_controller();
const ScreenController& target_controller();
const ScreenController& share_11812_controller();
const ScreenController& exploit_controller();
const ScreenController& share_12662_controller();
const ScreenController& done_controller();

} // namespace quickrop
