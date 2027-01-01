#pragma once

#include <array>
#include <cstddef>
#include <string>
#include <string_view>

namespace quickrop {

// A transition-validated machine over an enum `State`. `Policy` supplies the
// initial state, an `allowed(from, to)` predicate, and a `name(state)` label.
// Rejected transitions leave the state unchanged and report the attempt, so a
// caller can treat an illegal edge as a programming error rather than a drift.
template <typename State, typename Policy>
class StateMachine {
public:
    StateMachine() : state_(Policy::initial) {}

    State state() const { return state_; }
    bool is(State state) const { return state_ == state; }

    bool advance(State next, std::string& error) {
        if (!Policy::allowed(state_, next)) {
            error = std::string("illegal transition ") + std::string(Policy::name(state_)) +
                    " -> " + std::string(Policy::name(next));
            return false;
        }
        state_ = next;
        return true;
    }

private:
    State state_;
};

}
