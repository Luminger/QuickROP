#include "ldn_mitm.hpp"

#include <cstdio>

#include <switch.h>

namespace quickrop {
namespace {

std::string result_hex(Result result) {
    char text[24]{};
    std::snprintf(text, sizeof(text), "0x%08X", result);
    return text;
}

} // namespace

bool read_ldn_mitm_registration(bool& registered, std::string& error) {
    registered = false;
    if (!hosversionIsAtmosphere()) return true;
    u8 value{};
    const SmServiceName name = smEncodeName("ldn:u");
    const Result result = tipcDispatchInOut(smGetServiceSessionTipc(), 65004, name, value);
    if (R_FAILED(result)) {
        error = "Could not check ldn:u interception (" + result_hex(result) + ").";
        return false;
    }
    registered = (value & 1) != 0;
    return true;
}

NativeLdnSession::~NativeLdnSession() {
    close();
}

bool NativeLdnSession::initialize(std::string& error) {
    if (initialized_) {
        error = "LDN session is already initialized.";
        return false;
    }
    if (route_ == NativeLdnRoute::Game) {
        bool registered = false;
        if (!read_ldn_mitm_registration(registered, error)) return false;
        if (native_ldn_mitm_blocks(route_, registered)) {
            error = kLdnMitmMustDisable;
            return false;
        }
    }
    const bool game = route_ == NativeLdnRoute::Game;
    const char* name = game ? "ldn:u" : "ldn:s";
    if (notice_) notice_("Opening Nintendo's native " + std::string(name) + " service.", false);
    const Result result = ldnInitialize(game ? LdnServiceType_User : LdnServiceType_System);
    if (R_FAILED(result)) {
        error = "Could not initialize native " + std::string(name) + " (" +
                result_hex(result) + ").";
        return false;
    }
    initialized_ = true;
    return true;
}

void NativeLdnSession::close() {
    if (initialized_) {
        ldnExit();
        initialized_ = false;
    }
}

} // namespace quickrop
