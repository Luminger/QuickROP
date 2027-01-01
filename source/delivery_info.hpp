#pragma once

#include "firmware_signer.hpp"
#include "update_package.hpp"

#include <string>

#include <switch.h>

namespace quickrop::delivery {

bool signed_infos(const update::Package& package, const SigningMaterial& signer,
                  NsSystemDeliveryInfo& system, NsApplicationDeliveryInfo& application,
                  std::string& error);

} // namespace quickrop::delivery
