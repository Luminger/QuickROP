#pragma once

#include "state_machine.hpp"

#include <string_view>

namespace quickrop::exploit {

enum class LdnStage {
    Idle,
    Initialized,
    StationOpen,
    Ready,
    HostFound,
    Associated,
    Lost,
    Closed,
};

struct LdnPolicy {
    static constexpr LdnStage initial = LdnStage::Idle;

    static constexpr bool allowed(LdnStage from, LdnStage to) {
        switch (from) {
            case LdnStage::Idle:
                return to == LdnStage::Initialized || to == LdnStage::Closed;
            case LdnStage::Initialized:
                return to == LdnStage::StationOpen || to == LdnStage::Closed;
            case LdnStage::StationOpen:
                return to == LdnStage::Ready || to == LdnStage::Closed;
            case LdnStage::Ready:
                return to == LdnStage::HostFound || to == LdnStage::Closed;
            case LdnStage::HostFound:
                return to == LdnStage::Associated || to == LdnStage::Lost ||
                       to == LdnStage::Closed;
            case LdnStage::Associated:
                return to == LdnStage::Lost || to == LdnStage::Closed;
            case LdnStage::Lost:
                return to == LdnStage::Closed;
            case LdnStage::Closed:
                return false;
        }
        return false;
    }

    static constexpr std::string_view name(LdnStage stage) {
        switch (stage) {
            case LdnStage::Idle: return "idle";
            case LdnStage::Initialized: return "initialized";
            case LdnStage::StationOpen: return "station_open";
            case LdnStage::Ready: return "ready";
            case LdnStage::HostFound: return "host_found";
            case LdnStage::Associated: return "associated";
            case LdnStage::Lost: return "lost";
            case LdnStage::Closed: return "closed";
        }
        return "unknown";
    }
};

using LdnMachine = StateMachine<LdnStage, LdnPolicy>;

}
