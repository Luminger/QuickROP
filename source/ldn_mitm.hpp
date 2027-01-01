#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <utility>

namespace quickrop {

using LdnNotice = std::function<void(const std::string&, bool)>;

enum class NativeLdnRoute { System, Game };

inline constexpr std::string_view kLdnMitmMustDisable =
    "ldn_mitm must not be present; disable it and reboot";

bool read_ldn_mitm_registration(bool& registered, std::string& error);

constexpr bool native_ldn_mitm_blocks(NativeLdnRoute route, bool mitm_active) {
    return route == NativeLdnRoute::Game && mitm_active;
}

class NativeLdnSession {
public:
    explicit NativeLdnSession(LdnNotice notice,
                              NativeLdnRoute route = NativeLdnRoute::System)
        : notice_(std::move(notice)), route_(route) {}
    ~NativeLdnSession();
    NativeLdnSession(const NativeLdnSession&) = delete;
    NativeLdnSession& operator=(const NativeLdnSession&) = delete;

    bool initialize(std::string& error);
    void close();

private:
    LdnNotice notice_;
    NativeLdnRoute route_;
    bool initialized_ = false;
};

} // namespace quickrop
