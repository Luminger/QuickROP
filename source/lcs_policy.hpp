#pragma once

#include <cstdint>

namespace quickrop::delivery {

inline constexpr std::uint32_t kAdvertisedSystemVersion = 0;

enum class LcsAction {
    Ignore,
    Join,
    Reject,
    Start,
    RefuseSystemUpdate,
    PrepareApplication,
    SendApplication,
    Complete,
};

constexpr LcsAction lcs_action(std::uint8_t kind) {
    switch (kind) {
        case 7: return LcsAction::Join;
        case 8:
        case 11: return LcsAction::Reject;
        case 10: return LcsAction::Start;
        case 12:
        case 14:
        case 16: return LcsAction::RefuseSystemUpdate;
        case 18: return LcsAction::PrepareApplication;
        case 20: return LcsAction::SendApplication;
        case 28: return LcsAction::Complete;
        default: return LcsAction::Ignore;
    }
}

} // namespace quickrop::delivery
