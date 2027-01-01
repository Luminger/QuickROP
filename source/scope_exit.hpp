#pragma once

#include <type_traits>
#include <utility>

namespace quickrop {

template <typename Cleanup>
class ScopeExit {
public:
    explicit ScopeExit(Cleanup cleanup) : cleanup_(std::move(cleanup)) {}
    ~ScopeExit() { if (active_) cleanup_(); }
    ScopeExit(const ScopeExit&) = delete;
    ScopeExit& operator=(const ScopeExit&) = delete;
    ScopeExit(ScopeExit&& other) noexcept(std::is_nothrow_move_constructible_v<Cleanup>)
        : cleanup_(std::move(other.cleanup_)), active_(std::exchange(other.active_, false)) {}
    ScopeExit& operator=(ScopeExit&&) = delete;

    void release() noexcept { active_ = false; }

private:
    Cleanup cleanup_;
    bool active_ = true;
};

template <typename Cleanup>
ScopeExit(Cleanup) -> ScopeExit<Cleanup>;

} // namespace quickrop
