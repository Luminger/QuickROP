#include "delivery_info.hpp"
#include "lcs_policy.hpp"
#include "scope_exit.hpp"

#include <cstddef>
#include <cstdio>
#include <cstring>

namespace quickrop::delivery {
namespace {

static_assert(sizeof(NsSystemDeliveryInfo) == 256);
static_assert(sizeof(NsApplicationDeliveryInfo) == 256);
static_assert(offsetof(NsSystemDeliveryInfo, data.system_update_id) == 0x20);
static_assert(offsetof(NsApplicationDeliveryInfo, data.application_id) == 0x08);
static_assert(offsetof(NsApplicationDeliveryInfo, data.application_version) == 0x10);
static_assert(offsetof(NsApplicationDeliveryInfo, data.required_system_version) == 0x18);
static_assert(offsetof(NsApplicationDeliveryInfo, data.attributes) == 0x1c);

std::string result_hex(Result rc) {
    char buffer[24]{};
    std::snprintf(buffer, sizeof(buffer), "0x%08X", rc);
    return buffer;
}

} // namespace

bool signed_infos(const update::Package& package, const SigningMaterial& signer,
                  NsSystemDeliveryInfo& system, NsApplicationDeliveryInfo& application,
                  std::string& error) {
    error.clear();
    if (!signer.ready) {
        error = "Running firmware signing keys are unavailable.";
        return false;
    }
    if (!((package.version == "1.18.12" &&
           package.application_version == 0x00360000 &&
           package.required_system == 0x34210000) ||
          (package.version == "1.26.62" &&
           package.application_version == 0x00a40000 &&
           package.required_system == 0x5c010000))) {
        error = "Update metadata does not match a verified Minecraft release.";
        return false;
    }

    std::memcpy(&system, signer.system_source.data(), sizeof(system));
    system.data.system_update_version = kAdvertisedSystemVersion;
    hmacSha256CalculateMac(system.hmac, signer.system_key.data(), signer.system_key.size(),
                           &system, kDeliveryDataSize);

    application = {};
    application.data.application_delivery_protocol_version =
        system.data.application_delivery_protocol_version;
    application.data.application_id = 0x0100D71004694000ULL;
    application.data.application_version = package.application_version;
    application.data.required_system_version = package.required_system;
    application.data.attributes = 0x50000002;
    hmacSha256CalculateMac(application.hmac, signer.application_key.data(),
                           signer.application_key.size(), &application, kDeliveryDataSize);

    const Result rc = nsInitialize();
    if (R_FAILED(rc)) {
        error = "Cannot open the NS delivery service (" + result_hex(rc) + ").";
        return false;
    }
    ScopeExit ns_scope{[] { nsExit(); }};
    s32 comparison = 0;
    const Result sys_rc = nsCompareSystemDeliveryInfo(&system, &system, &comparison);
    if (R_FAILED(sys_rc)) {
        error = "System delivery signature rejected by this firmware (" +
                result_hex(sys_rc) + ").";
        return false;
    }
    const Result app_rc = nsCompareApplicationDeliveryInfo(&application, 1, &application,
                                                            1, &comparison);
    if (R_FAILED(app_rc)) {
        error = "Minecraft delivery signature rejected by this firmware (" +
                result_hex(app_rc) + ").";
        return false;
    }
    return true;
}

} // namespace quickrop::delivery
