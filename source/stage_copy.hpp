#pragma once

#include "stage_state.hpp"

#include <string>
#include <string_view>

namespace quickrop {

inline std::string stage_block_message(StageBlock block, const std::string& version) {
    constexpr std::string_view reset_message =
        "This stage cannot run on the patchlevel of the selected console. "
        "A factory reset is required as titles cannot be downgraded on Switch.";
    switch (block) {
        case StageBlock::None: return {};
        case StageBlock::NoTarget: return "No target is selected. Go Back and select a console.";
        case StageBlock::Already11812:
            return "Minecraft 1.18.12 is already installed. No update is needed.";
        case StageBlock::Unknown11812:
            return "The installed version is not in this LDN advert. Verify it on the console.";
        case StageBlock::TooNew11812:
            return "Minecraft " + version + " is newer than 1.18.12. " +
                   std::string(reset_message);
        case StageBlock::Needs11812:
            return "QuickROP needs Minecraft 1.18.12. " + std::string(reset_message);
        case StageBlock::Already12662:
            return "Minecraft 1.26.62 is already installed. No update is needed.";
        case StageBlock::Unknown12662:
            return "Minecraft version is unknown. Verify it before sharing an update.";
        case StageBlock::TooNew12662:
            return "Minecraft is newer than 1.26.62. " + std::string(reset_message);
    }
    return "The selected update cannot run.";
}

} // namespace quickrop
