#pragma once

#include "checklist.hpp"
#include "ldn_mitm.hpp"
#include "peer_summary.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <switch.h>

namespace quickrop::backend {

using LogCallback = std::function<void(const std::string& message, bool error)>;
using TraceCallback = std::function<void(const std::string& message)>;
using WireCallback = std::function<void(bool sending, uint64_t offset,
                                        std::span<const uint8_t> bytes)>;

enum class ShareEvent {
    GroupFound,
    VersionChecked,
    LobbyJoined,
    TransferStarted,
    AwaitingConfirmation,
    Complete,
};

using ShareCallback = std::function<void(ShareEvent)>;

// sent and total are bytes; elapsed is since the transfer started.
using ProgressCallback = std::function<void(uint64_t sent, uint64_t total,
                                            uint64_t elapsed_ms)>;

// The number of RunGate phases completed, 0 to 5.
using PhaseCallback = std::function<void(int completed_phases)>;
using PayloadProgressCallback = std::function<void(size_t done_bytes, size_t total_bytes)>;

struct LdnPeer {
    std::string mac;
    std::string bssid;
    std::string ip;
    std::string display_name;
    std::string minecraft_version;
    MinecraftSupport minecraft_support = MinecraftSupport::Unknown;
    GroupKind kind = GroupKind::Game;
    u8 platform = 0;
    s8 link_level = 0;
    LdnNetworkInfo network{};
};

bool scan_ldn_peers(const std::atomic<bool>& cancel,
                    const std::function<void(const std::vector<LdnPeer>&)>& on_update,
                    std::string& error, const LdnNotice& notice);

bool verified_exploit_host(const LdnPeer& peer, const std::string& selected_mac);

bool share_update(const PrereqResult& prereqs, const delivery::SigningMaterial& signer,
                  const std::string& version, const std::optional<LdnPeer>& target,
                  const LogCallback& log,
                  const std::atomic<bool>& cancel, const ShareCallback& on_event,
                  const ProgressCallback& on_progress);

bool run_exploit(const PrereqResult& prereqs, const std::optional<LdnPeer>& target,
                 const std::string& payload_destination, const LogCallback& log,
                 const TraceCallback& trace, const WireCallback& wire,
                 const std::atomic<bool>& cancel, const PhaseCallback& on_phase,
                 const PayloadProgressCallback& on_payload_progress);

} // namespace quickrop::backend
