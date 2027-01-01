#pragma once

#include "rop_reports.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <span>
#include <string>

namespace quickrop::rop {

using ReportProgress = std::function<void(const Report& report)>;

bool collect_reports(int socket_fd, uint32_t expected_network_ip,
                     const std::array<uint8_t, 16>& run_id,
                     std::span<const CallStep> plan, const std::atomic<bool>& cancel,
                     const ReportProgress& progress, std::string& error);

}
