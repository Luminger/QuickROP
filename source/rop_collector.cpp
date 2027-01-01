#include "rop_collector.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <vector>

namespace quickrop::rop {

bool collect_reports(int socket_fd, uint32_t expected_network_ip,
                     const std::array<uint8_t, 16>& run_id,
                     std::span<const CallStep> plan, const std::atomic<bool>& cancel,
                     const ReportProgress& progress, std::string& error) {
    error.clear();
    if (socket_fd < 0 || plan.empty() || plan.size() > kMaxReportCount) {
        error = "Native report count or listener is invalid.";
        return false;
    }
    using Clock = std::chrono::steady_clock;
    const auto deadline = Clock::now() + std::chrono::seconds(30);
    auto idle_deadline = deadline;
    bool first_report = false;
    std::vector<std::array<uint8_t, 40>> packets(plan.size());
    std::vector<bool> received(plan.size(), false);
    size_t remaining = plan.size();
    size_t next_emit = 0;
    while (remaining > 0 && !cancel.load()) {
        const auto limit = first_report ? std::min(deadline, idle_deadline) : deadline;
        if (Clock::now() >= limit) {
            error = "Missing " + std::to_string(remaining) + " native save-write reports.";
            return false;
        }
        pollfd ready{socket_fd, POLLIN, 0};
        const int signaled = poll(&ready, 1, 250);
        if (signaled < 0 && errno == EINTR) continue;
        if (signaled < 0 || (signaled > 0 && (ready.revents & POLLNVAL))) {
            error = "Cannot read native save-write reports.";
            return false;
        }
        if (signaled == 0) continue;
        std::array<uint8_t, 512> bytes{};
        sockaddr_in peer{};
        socklen_t address_length = sizeof(peer);
        const ssize_t length = recvfrom(socket_fd, bytes.data(), bytes.size(), 0,
                                        reinterpret_cast<struct sockaddr*>(&peer), &address_length);
        if (length < 0 && (errno == EAGAIN || errno == EINTR)) continue;
        if (length < 0) {
            error = "Native report socket failed to receive a packet.";
            return false;
        }
        if (address_length < sizeof(peer) || peer.sin_family != AF_INET ||
            peer.sin_addr.s_addr != expected_network_ip) continue;
        Report report{};
        if (!decode_report({bytes.data(), static_cast<size_t>(length)}, report, error)) return false;
        if (report.run_id != run_id || report.sequence > plan.size()) continue;
        const size_t slot = report.sequence - 1;
        if (received[slot]) {
            if (!std::equal(packets[slot].begin(), packets[slot].end(), bytes.begin())) {
                error = "Conflicting native reports carry the same sequence.";
                return false;
            }
            continue;
        }
        std::copy_n(bytes.begin(), packets[slot].size(), packets[slot].begin());
        received[slot] = true;
        --remaining;
        first_report = true;
        idle_deadline = Clock::now() + std::chrono::seconds(5);
        while (next_emit < plan.size() && received[next_emit]) {
            Report ordered{};
            if (!decode_report(packets[next_emit], ordered, error) ||
                !validate_report(ordered, plan[next_emit], run_id,
                                 static_cast<uint32_t>(next_emit + 1), error)) return false;
            if (progress) progress(ordered);
            ++next_emit;
        }
    }
    if (cancel.load()) {
        error = "Native report collection stopped.";
        return false;
    }
    return next_emit == plan.size();
}

}
