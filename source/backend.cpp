#include "backend.hpp"
#include "delivery_info.hpp"
#include "lcs_policy.hpp"
#include "ldn_mitm.hpp"
#include "nim_read_ahead.hpp"
#include "nim_sender.hpp"
#include "owned_fd.hpp"
#include "scope_exit.hpp"
#include "update_package.hpp"

#include <algorithm>
#include <arpa/inet.h>
#include <bit>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <iterator>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <utility>

#include <switch.h>

namespace quickrop::backend {
namespace {

static_assert(std::endian::native == std::endian::little);

std::string result_hex(Result rc) {
    char buffer[24]{};
    std::snprintf(buffer, sizeof(buffer), "0x%08X", rc);
    return buffer;
}

std::string format_mac(const LdnMacAddress& mac) {
    char buffer[24]{};
    std::snprintf(buffer, sizeof(buffer), "%02X:%02X:%02X:%02X:%02X:%02X", mac.addr[0],
                  mac.addr[1], mac.addr[2], mac.addr[3], mac.addr[4], mac.addr[5]);
    return buffer;
}

std::string format_ip(const LdnIpv4Address& addr) {
    if (addr.addr == 0) return {};
    const u32 network = htonl(addr.addr);
    char buffer[24]{};
    std::snprintf(buffer, sizeof(buffer), "%u.%u.%u.%u", network & 0xff, (network >> 8) & 0xff,
                  (network >> 16) & 0xff, (network >> 24) & 0xff);
    return buffer;
}

constexpr bool minecraft_group(const LdnNetworkInfo& network) {
    constexpr s64 kMinecraftId = 0x0100D71004694000LL;
    constexpr s64 kVersionMatchId = 0x0100000000001000LL;
    const s64 id = network.network_id.intent_id.local_communication_id;
    if (id == kMinecraftId) return true;
    if (id != kVersionMatchId || network.network_id.intent_id.scene_id != 1 ||
        network.advertise_data_size < 0xE8 || network.advertise_data[4] != 1) return false;
    u64 title = 0;
    for (size_t i = 0xE0; i < 0xE8; ++i) {
        title = (title << 8) | network.advertise_data[i];
    }
    return title == static_cast<u64>(kMinecraftId);
}

static_assert([] {
    LdnNetworkInfo network{};
    network.network_id.intent_id.local_communication_id = 0x0100D71004694000LL;
    if (!minecraft_group(network)) return false;
    network.network_id.intent_id.local_communication_id = 0x0100000000001000LL;
    network.network_id.intent_id.scene_id = 1;
    network.advertise_data_size = 0x100;
    network.advertise_data[4] = 1;
    constexpr u64 id = 0x0100D71004694000ULL;
    for (size_t i = 0; i < 8; ++i) {
        network.advertise_data[0xE0 + i] = static_cast<u8>(id >> (56 - i * 8));
    }
    if (!minecraft_group(network)) return false;
    network.advertise_data[0xE0] = 0;
    if (minecraft_group(network)) return false;
    network.network_id.intent_id.local_communication_id = 0x0100000000002000LL;
    return !minecraft_group(network);
}());

bool sleep_cancelable(const std::atomic<bool>& cancel, u64 milliseconds) {
    const u64 step = 50;
    for (u64 elapsed = 0; elapsed < milliseconds; elapsed += step) {
        if (cancel.load()) return true;
        svcSleepThread(static_cast<s64>(step) * 1'000'000LL);
    }
    return cancel.load();
}

void cleanup_ldn() {
    LdnState state{};
    if (R_SUCCEEDED(ldnGetState(&state))) {
        if (state == LdnState_StationConnected) ldnDisconnect();
        if (state == LdnState_Station || state == LdnState_StationConnected) ldnCloseStation();
    }
}

bool wait_station_ready(const std::atomic<bool>& cancel) {
    for (int attempt = 0; attempt < 200 && !cancel.load(); ++attempt) {
        LdnState state{};
        if (R_SUCCEEDED(ldnGetState(&state))) {
            if (state == LdnState_Station || state == LdnState_StationConnected) return true;
            if (state == LdnState_Error) return false;
        }
        svcSleepThread(50'000'000LL);
    }
    return false;
}

std::vector<LdnPeer> parse_scan_results(const LdnNetworkInfo* networks, s32 total) {
    std::vector<LdnPeer> peers;
    const s32 count = std::clamp<s32>(total, 0, 0x18);
    for (s32 i = 0; i < count; ++i) {
        const LdnNetworkInfo& network = networks[i];
        if (!minecraft_group(network) || network.node_count == 0 ||
            network.node_count_max < 1 || network.node_count_max > 8 ||
            network.node_count > static_cast<u8>(network.node_count_max) ||
            !network.nodes[0].is_connected || network.nodes[0].platform > 1) {
            continue;
        }
        const LdnNodeInfo& host = network.nodes[0];
        bool mac_zero = true;
        for (u8 byte : host.mac_addr.addr) {
            if (byte != 0) {
                mac_zero = false;
                break;
            }
        }
        if (mac_zero) continue;
        LdnPeer peer;
        peer.mac = format_mac(host.mac_addr);
        peer.bssid = format_mac(network.common.bssid);
        peer.ip = format_ip(host.ip_addr);
        peer.platform = host.platform;
        peer.kind = network.network_id.intent_id.local_communication_id ==
            0x0100000000001000LL ? GroupKind::Update : GroupKind::Game;
        const size_t advertise_size = std::min<size_t>(network.advertise_data_size,
                                                      sizeof(network.advertise_data));
        const AdvertisedGroup group = parse_advertised_group(
            peer.kind, {network.advertise_data, advertise_size});
        peer.display_name = group.name;
        peer.minecraft_version = group.minecraft_version;
        peer.minecraft_support = group.minecraft_support;
        peer.link_level = network.common.link_level;
        peer.network = network;
        peers.push_back(std::move(peer));
    }
    std::stable_sort(peers.begin(), peers.end(), [](const LdnPeer& a, const LdnPeer& b) {
        if (a.mac != b.mac) return a.mac < b.mac;
        const bool a_version = a.network.network_id.intent_id.scene_id == 1 &&
                               a.network.network_id.intent_id.local_communication_id ==
                                   0x0100000000001000LL;
        const bool b_version = b.network.network_id.intent_id.scene_id == 1 &&
                               b.network.network_id.intent_id.local_communication_id ==
                                   0x0100000000001000LL;
        if (a_version != b_version) return a_version;
        return a.link_level > b.link_level;
    });
    peers.erase(std::unique(peers.begin(), peers.end(), [](const LdnPeer& a, const LdnPeer& b) {
        return a.mac == b.mac;
    }), peers.end());
    return peers;
}

bool find_version_match_group(const std::string& mac, const std::atomic<bool>& cancel,
                              LdnNetworkInfo& selected, std::string& error) {
    constexpr s64 kLcsId = 0x0100000000001000LL;
    const u64 deadline = armTicksToNs(armGetSystemTick()) + 120'000'000'000ULL;
    int failures = 0;
    while (!cancel.load() && armTicksToNs(armGetSystemTick()) < deadline) {
        LdnScanFilter filter{};
        LdnNetworkInfo networks[0x18]{};
        s32 total = 0;
        const Result rc = ldnScan(0, &filter, networks, 0x18, &total);
        if (R_FAILED(rc)) {
            if (++failures >= 5) {
                error = "LDN version-match scan failed (" + result_hex(rc) + ").";
                return false;
            }
        } else {
            failures = 0;
            for (const auto& peer : parse_scan_results(networks, total)) {
                if (peer.mac == mac &&
                    peer.network.network_id.intent_id.local_communication_id == kLcsId &&
                    peer.network.network_id.intent_id.scene_id == 1) {
                    selected = peer.network;
                    return true;
                }
            }
        }
        if (sleep_cancelable(cancel, 800)) break;
    }
    if (!cancel.load()) error = "Selected console did not open a Minecraft version-match group.";
    return false;
}

bool join_version_match_group(const LdnNetworkInfo& selected,
                              const std::atomic<bool>& cancel, std::string& error) {
    constexpr u8 kPassphrase[] = {
        0x2d, 0x30, 0x88, 0x5a, 0x65, 0x8a, 0xb4, 0xe4,
        0xd8, 0x50, 0x92, 0xed, 0x52, 0x5a, 0x99, 0x4c,
    };
    LdnSecurityConfig security{};
    security.security_mode = LdnSecurityMode_Product;
    security.passphrase_size = sizeof(kPassphrase);
    std::copy(std::begin(kPassphrase), std::end(kPassphrase), security.passphrase);
    LdnUserConfig user{};
    std::strncpy(user.user_name, "QuickROP", sizeof(user.user_name) - 1);
    if (cancel.load()) return false;
    Result rc = ldnConnect(&security, &user, 1, 0, &selected);
    if (R_FAILED(rc)) {
        error = "LDN could not join selected version-match group (" + result_hex(rc) + ").";
        return false;
    }
    for (int attempt = 0; attempt < 200 && !cancel.load(); ++attempt) {
        LdnState state{};
        rc = ldnGetState(&state);
        if (R_SUCCEEDED(rc) && state == LdnState_StationConnected) return true;
        if (R_FAILED(rc) || state == LdnState_Error) break;
        svcSleepThread(50'000'000LL);
    }
    if (!cancel.load()) error = "LDN disconnected before version-match association completed.";
    return false;
}

bool selected_group_connected(const std::string& mac) {
    LdnState state{};
    if (R_FAILED(ldnGetState(&state)) || state != LdnState_StationConnected) return false;
    LdnNetworkInfo current{};
    if (R_FAILED(ldnGetNetworkInfo(&current)) || current.node_count == 0) return false;
    return minecraft_group(current) && format_mac(current.nodes[0].mac_addr) == mac;
}

OwnedFd connect_control_socket(const LdnNetworkInfo& group,
                               const std::atomic<bool>& cancel) {
    if (group.node_count == 0 || group.nodes[0].ip_addr.addr == 0) return OwnedFd{};
    OwnedFd connection{socket(AF_INET, SOCK_STREAM, IPPROTO_TCP)};
    if (!connection) return OwnedFd{};
    const int flags = fcntl(connection.get(), F_GETFL);
    if (flags < 0 || fcntl(connection.get(), F_SETFL, flags | O_NONBLOCK) < 0) {
        return OwnedFd{};
    }
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(55555);
    address.sin_addr.s_addr = htonl(group.nodes[0].ip_addr.addr);
    const int rc = connect(connection.get(), reinterpret_cast<sockaddr*>(&address),
                           sizeof(address));
    if (rc < 0 && errno != EINPROGRESS) return OwnedFd{};
    pollfd ready{connection.get(), POLLOUT, 0};
    const int signaled = rc == 0 ? 1 : poll(&ready, 1, 5000);
    int error = 0;
    socklen_t error_size = sizeof(error);
    if (cancel.load() || signaled <= 0 ||
        getsockopt(connection.get(), SOL_SOCKET, SO_ERROR, &error, &error_size) < 0 ||
        error != 0) return OwnedFd{};
    return connection;
}

bool transfer_control_bytes(int fd, u8* data, size_t length, bool sending,
                            const std::string& mac, const std::atomic<bool>& cancel,
                            u64 deadline) {
    size_t done = 0;
    while (done < length && !cancel.load() && armTicksToNs(armGetSystemTick()) < deadline) {
        if (!selected_group_connected(mac)) return false;
        pollfd ready{fd, static_cast<short>(sending ? POLLOUT : POLLIN), 0};
        const int signaled = poll(&ready, 1, 250);
        if (signaled < 0 && errno != EINTR) return false;
        if (signaled <= 0) continue;
#ifdef MSG_NOSIGNAL
        constexpr int send_flags = MSG_NOSIGNAL;
#else
        constexpr int send_flags = 0;
#endif
        const ssize_t count = sending ? send(fd, data + done, length - done, send_flags)
                                      : recv(fd, data + done, length - done, 0);
        if (count > 0) {
            done += static_cast<size_t>(count);
        } else if (count == 0 || (errno != EAGAIN && errno != EINTR)) {
            return false;
        }
    }
    return done == length;
}

bool send_lcs_frame(int fd, u8 kind, std::vector<u8>& body, const std::string& mac,
                    const std::atomic<bool>& cancel) {
    if (body.size() > 65536) return false;
    const u32 length = static_cast<u32>(body.size());
    u8 header[8]{0x10, kind, 0, 0, static_cast<u8>(length >> 24),
                 static_cast<u8>(length >> 16), static_cast<u8>(length >> 8),
                 static_cast<u8>(length)};
    const u64 deadline = armTicksToNs(armGetSystemTick()) + 10'000'000'000ULL;
    return transfer_control_bytes(fd, header, sizeof(header), true, mac, cancel, deadline) &&
           (body.empty() || transfer_control_bytes(fd, body.data(), body.size(), true, mac,
                                                   cancel, deadline));
}

bool send_lcs_state(int fd, const update::Package& package,
                    const NsSystemDeliveryInfo& system,
                    const NsApplicationDeliveryInfo& application, u8 step, u8 kind,
                    const std::string& mac, const std::atomic<bool>& cancel) {
    static_assert(sizeof(NsSystemDeliveryInfo) == 256);
    static_assert(sizeof(NsApplicationDeliveryInfo) == 256);
    constexpr char kNickname[] = "QuickROP Updater";
    std::vector<u8> body(3 + 129 + 4 + 256 + 8 + 128 + 256);
    body[0] = 0x13;
    body[1] = 1;
    body[2] = step;
    std::memcpy(body.data() + 3, kNickname, sizeof(kNickname) - 1);
    std::memcpy(body.data() + 3 + 129 + 4, &system, sizeof(system));
    u8* detail = body.data() + 3 + 129 + 4 + 256;
    detail[0] = 1;
    constexpr u64 kMinecraftId = 0x0100D71004694000ULL;
    std::memcpy(detail + 8, &kMinecraftId, sizeof(kMinecraftId));
    std::memcpy(detail + 24, &package.total_size, sizeof(package.total_size));
    std::memcpy(detail + 32, package.version.data(),
                std::min<size_t>(package.version.size(), 16));
    std::memcpy(detail + 8 + 128, &application, sizeof(application));
    return send_lcs_frame(fd, kind, body, mac, cancel);
}

bool wait_nim_done(nim::Sender& sender, const std::string& mac, u64 total,
                   const LogCallback& log, const ProgressCallback& on_progress,
                   const std::atomic<bool>& cancel) {
    const u64 start = armTicksToNs(armGetSystemTick());
    const u64 deadline = start + nim::kTransferTimeoutNs;
    const auto report = [&] {
        if (!on_progress) return;
        const u64 elapsed_ms = (armTicksToNs(armGetSystemTick()) - start) / 1'000'000ULL;
        on_progress(sender.bytes_sent(), total, elapsed_ms);
    };
    while (!cancel.load() && armTicksToNs(armGetSystemTick()) < deadline) {
        const std::string sender_error = sender.error();
        if (!sender_error.empty()) {
            log(sender_error, true);
            return false;
        }
        report();
        if (sender.finished()) {
            report();
            return sender.bytes_sent() > 0;
        }
        if (!selected_group_connected(mac)) {
            log("Selected version-match group disconnected during transfer.", true);
            return false;
        }
        if (sleep_cancelable(cancel, 250)) break;
    }
    if (!cancel.load()) log("NIM transfer did not complete before timeout.", true);
    return false;
}

enum class LcsOutcome { Continue, Complete, Failed };

struct LcsSession {
    int fd;
    const update::Package& package;
    const NsSystemDeliveryInfo& system;
    const NsApplicationDeliveryInfo& application;
    nim::Sender& sender;
    const std::string& mac;
    const LogCallback& log;
    const ShareCallback& on_event;
    const ProgressCallback& on_progress;
    const std::atomic<bool>& cancel;
    bool joined = false;
    bool announced = false;
    u8 step = 0;
};

LcsOutcome respond_to_sender_request(const std::vector<u8>& incoming, LcsSession& session) {
    if (!session.joined || incoming.size() < 24 || incoming[0] != 1) {
        session.log("Version-match host did not select QuickROP as update sender.", true);
        return LcsOutcome::Failed;
    }
    std::vector<u8> reply(24);
    reply[0] = 2;
    reply[1] = 1;
    std::memcpy(reply.data() + 8, session.package.meta_key.data(),
                session.package.meta_key.size());
    if (!send_lcs_frame(session.fd, 21, reply, session.mac, session.cancel)) {
        return LcsOutcome::Failed;
    }
    session.on_event(ShareEvent::TransferStarted);
    session.log("Selected as update sender; streaming the pinned NSP over NIM.", false);
    if (!wait_nim_done(session.sender, session.mac, session.package.total_size, session.log,
                       session.on_progress, session.cancel)) {
        return LcsOutcome::Failed;
    }
    session.on_event(ShareEvent::AwaitingConfirmation);
    session.announced = true;
    ++session.step;
    return send_lcs_state(session.fd, session.package, session.system, session.application,
                          session.step, 0x18, session.mac, session.cancel)
               ? LcsOutcome::Continue : LcsOutcome::Failed;
}

LcsOutcome respond_to_lcs(u8 kind, const std::vector<u8>& incoming, LcsSession& session) {
    switch (delivery::lcs_action(kind)) {
        case delivery::LcsAction::Join:
            session.joined = true;
            session.on_event(ShareEvent::LobbyJoined);
            session.log("Joined the selected version-match lobby. Press Start Session on the target.",
                        false);
            return LcsOutcome::Continue;
        case delivery::LcsAction::Reject:
            session.log("Version-match host rejected the join or requested a handover.", true);
            return LcsOutcome::Failed;
        case delivery::LcsAction::Start:
            if (!session.joined ||
                !send_lcs_state(session.fd, session.package, session.system,
                                session.application, session.step, 0x18, session.mac,
                                session.cancel)) {
                return LcsOutcome::Failed;
            }
            session.log("Version matching started on the target.", false);
            return LcsOutcome::Continue;
        case delivery::LcsAction::RefuseSystemUpdate:
            session.log("Version-match host requested a system update; refusing firmware transfer.",
                        true);
            return LcsOutcome::Failed;
        case delivery::LcsAction::PrepareApplication: {
            std::vector<u8> reply(8);
            reply[0] = 2;
            return send_lcs_frame(session.fd, kind + 1, reply, session.mac, session.cancel)
                       ? LcsOutcome::Continue : LcsOutcome::Failed;
        }
        case delivery::LcsAction::SendApplication:
            return respond_to_sender_request(incoming, session);
        case delivery::LcsAction::Complete:
            if (session.announced && session.sender.finished() && session.sender.bytes_sent() > 0) {
                session.log("Version-match host reported completion. Verify the installed version on the target.",
                            false);
                session.on_event(ShareEvent::Complete);
                return LcsOutcome::Complete;
            }
            session.log("Version-match host reported completion without a finished NIM send.",
                        true);
            return LcsOutcome::Failed;
        case delivery::LcsAction::Ignore:
            return LcsOutcome::Continue;
    }
    return LcsOutcome::Failed;
}

bool wait_lcs_completion(int fd, const update::Package& package,
                         const NsSystemDeliveryInfo& system,
                         const NsApplicationDeliveryInfo& application, nim::Sender& sender,
                         const std::string& mac, const LogCallback& log,
                         const ShareCallback& on_event, const ProgressCallback& on_progress,
                         const std::atomic<bool>& cancel) {
    LcsSession session{fd, package, system, application, sender, mac, log,
                       on_event, on_progress, cancel};
    u64 deadline = armTicksToNs(armGetSystemTick()) + 15'000'000'000ULL;
    for (int frames = 0; frames < 1024 && !cancel.load() &&
                         armTicksToNs(armGetSystemTick()) < deadline; ++frames) {
        u8 header[8]{};
        if (!transfer_control_bytes(fd, header, sizeof(header), false, mac, cancel,
                                     deadline)) break;
        const u32 size = (u32(header[4]) << 24) | (u32(header[5]) << 16) |
                         (u32(header[6]) << 8) | u32(header[7]);
        if (header[0] != 0x10 || header[2] != 0 || header[3] != 0 || size > 65536) break;
        std::vector<u8> body(size);
        if (size && !transfer_control_bytes(fd, body.data(), size, false, mac, cancel,
                                             deadline)) break;
        const LcsOutcome outcome = respond_to_lcs(header[1], body, session);
        if (outcome == LcsOutcome::Complete) return true;
        if (outcome == LcsOutcome::Failed) return false;
        if (session.joined) deadline = armTicksToNs(armGetSystemTick()) + 600'000'000'000ULL;
    }
    if (!cancel.load()) log("Version-match lobby ended before the update completed.", true);
    return false;
}

bool send_to_version_match_group(const std::string& mac, const update::Package& package,
                                 const NsSystemDeliveryInfo& system,
                                 const NsApplicationDeliveryInfo& application,
                                 const LogCallback& log, const ShareCallback& on_event,
                                 const ProgressCallback& on_progress,
                                 const std::atomic<bool>& cancel) {
    const Result socket_rc = socketInitializeDefault();
    if (R_FAILED(socket_rc)) {
        log("Could not initialize LDN sockets (" + result_hex(socket_rc) + ").", true);
        return false;
    }
    ScopeExit sockets{[] { socketExit(); }};
    LdnIpv4Address local{};
    LdnSubnetMask mask{};
    LdnNetworkInfo current{};
    if (!selected_group_connected(mac) ||
        R_FAILED(ldnGetIpv4Address(&local, &mask)) || local.addr == 0 ||
        R_FAILED(ldnGetNetworkInfo(&current)) || current.node_count == 0 ||
        current.nodes[0].ip_addr.addr == 0) {
        log("LDN association has no usable local or host IPv4 address.", true);
        return false;
    }
    nim::Sender sender(package, cancel, log);
    std::string error;
    if (!sender.start(local, current.nodes[0].ip_addr, error)) {
        log(error, true);
        return false;
    }
    OwnedFd connection = connect_control_socket(current, cancel);
    if (!connection) {
        if (!cancel.load()) log("Cannot connect to selected LCS host on port 55555.", true);
        return false;
    }
    if (!send_lcs_state(connection.get(), package, system, application, 0, 5, mac, cancel)) {
        if (!cancel.load()) log("Could not send LCS lobby join request.", true);
        return false;
    }
    return wait_lcs_completion(connection.get(), package, system, application, sender, mac,
                               log, on_event, on_progress, cancel);
}

} // namespace

bool scan_ldn_peers(const std::atomic<bool>& cancel,
                    const std::function<void(const std::vector<LdnPeer>&)>& on_update,
                    std::string& error, const LdnNotice& notice) {
    error.clear();
    NativeLdnSession native{notice};
    if (!native.initialize(error)) return false;
    ScopeExit station{[&] { cleanup_ldn(); native.close(); }};
    Result rc = ldnOpenStation();
    if (R_FAILED(rc)) {
        error = "Could not open LDN station (" + result_hex(rc) + ").";
        return false;
    }

    if (!wait_station_ready(cancel)) {
        if (!cancel.load()) error = "LDN did not start scanning.";
        return cancel.load();
    }

    int failures = 0;
    Result last_failure = 0;
    while (!cancel.load()) {
        LdnScanFilter filter{};
        LdnNetworkInfo networks[0x18]{};
        s32 total = 0;
        rc = ldnScan(0, &filter, networks, 0x18, &total);
        if (R_SUCCEEDED(rc)) {
            failures = 0;
            if (on_update) on_update(parse_scan_results(networks, total));
        } else {
            last_failure = rc;
            if (++failures >= 5) {
                error = "LDN scan failed (" + result_hex(last_failure) + ").";
                break;
            }
        }
        // The radio scan itself dominates the cadence; keep the gap between scans short
        // so a new group shows up as fast as the hardware allows.
        if (sleep_cancelable(cancel, 250)) break;
    }

    return error.empty();
}

constexpr bool advertises_exploit_image(const LdnNetworkInfo& network) {
    constexpr s64 kMinecraftId = 0x0100D71004694000LL;
    constexpr char kVersion[] = "1.18.12";
    if (network.network_id.intent_id.local_communication_id != kMinecraftId ||
        network.advertise_data_size < 0xA0 + sizeof(kVersion)) return false;
    for (size_t i = 0; i < sizeof(kVersion); ++i) {
        if (network.advertise_data[0xA0 + i] != static_cast<u8>(kVersion[i])) return false;
    }
    return true;
}

static_assert([] {
    LdnNetworkInfo network{};
    network.network_id.intent_id.local_communication_id = 0x0100D71004694000LL;
    network.advertise_data_size = 0xF0;
    constexpr char version[] = "1.18.12";
    for (size_t i = 0; i < sizeof(version); ++i) {
        network.advertise_data[0xA0 + i] = static_cast<u8>(version[i]);
    }
    if (!advertises_exploit_image(network)) return false;
    network.advertise_data[0xA0 + 5] = '3';
    if (advertises_exploit_image(network)) return false;
    network.network_id.intent_id.local_communication_id = 0x0100000000001000LL;
    return !advertises_exploit_image(network);
}());

bool verified_exploit_host(const LdnPeer& peer, const std::string& selected_mac) {
    return peer.mac == selected_mac && advertises_exploit_image(peer.network);
}

bool share_update(const PrereqResult& prereqs, const delivery::SigningMaterial& signer,
                  const std::string& version, const std::optional<LdnPeer>& target,
                  const LogCallback& log,
                  const std::atomic<bool>& cancel, const ShareCallback& on_event,
                  const ProgressCallback& on_progress) {
    if (!target) {
        log("No target selected.", true);
        return false;
    }
    const std::string& nsp =
        version == "1.18.12" ? prereqs.update_11812_path : prereqs.update_12662_path;
    if (nsp.empty()) {
        log("No official signed " + version + " update NSP was found.", true);
        return false;
    }
    const FileIdentity& verified_identity = version == "1.18.12"
        ? prereqs.update_11812_identity : prereqs.update_12662_identity;
    log("Loading the verified Minecraft " + version + " NSP...", false);
    update::Package package;
    std::string error;
    if (!update::open_package(nsp, version, verified_identity, package, error)) {
        if (!cancel.load()) log(error, true);
        return false;
    }
    NsSystemDeliveryInfo system{};
    NsApplicationDeliveryInfo application{};
    if (!delivery::signed_infos(package, signer, system, application, error)) {
        log(error, true);
        return false;
    }
    log("Looking for the selected console's Minecraft version-match group...", false);
    NativeLdnSession native{log};
    if (!native.initialize(error)) {
        log(error, true);
        return false;
    }
    ScopeExit station{[&] { cleanup_ldn(); native.close(); }};

    const Result open_rc = ldnOpenStation();
    if (R_FAILED(open_rc)) {
        log("Could not open LDN station (" + result_hex(open_rc) + ").", true);
        return false;
    }
    if (!wait_station_ready(cancel)) {
        if (!cancel.load()) log("LDN station did not become ready.", true);
        return false;
    }
    LdnNetworkInfo group{};
    error.clear();
    if (!find_version_match_group(target->mac, cancel, group, error)) {
        if (!cancel.load()) log(error, true);
        return false;
    }
    on_event(ShareEvent::GroupFound);
    const size_t advertise_size = std::min<size_t>(group.advertise_data_size,
                                                   sizeof(group.advertise_data));
    const AdvertisedGroup observed = parse_advertised_group(
        GroupKind::Update, {group.advertise_data, advertise_size});
    const UpdateVersion desired = version == "1.18.12" ? UpdateVersion::Minecraft11812 :
                                                          UpdateVersion::Minecraft12662;
    if (!below_update(observed.minecraft_support, desired)) {
        const std::string found = observed.minecraft_version.empty() ? "unavailable" :
                                  observed.minecraft_version;
        log("Selected update group advertises Minecraft " + found +
            "; target is not confirmed below " + version + ". No transfer started.", true);
        return false;
    }
    log("Selected update group advertises Minecraft " + observed.minecraft_version +
        "; confirmed below " + version + ".", false);
    on_event(ShareEvent::VersionChecked);
    if (!join_version_match_group(group, cancel, error)) {
        if (!cancel.load()) log(error, true);
        return false;
    }
    log("Connected to the selected console's local wireless group.", false);
    return send_to_version_match_group(target->mac, package, system, application,
                                       log, on_event, on_progress, cancel);
}

} // namespace quickrop::backend
